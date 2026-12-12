/*
 * ymodem.c — the YMODEM state machine (ymodem.h has the interface, the
 * scope, and why it never waits).
 *
 * The wire format, YMODEM.DOC chapters 5 and 7:
 *
 *   <SOH|STX> <number> <255 - number> <128|1024 data bytes> <CRC hi> <lo>
 *
 * Block 0 of each file is its header: the path name, NUL, then the
 * length in decimal (and things we neither send nor read: modification
 * time, mode). Data blocks count from 1 and wrap at 256. A file ends
 * with EOT; the batch ends with a header whose name is empty.
 *
 *   SENDER                                  RECEIVER
 *                                           "C"   (send me a header, CRC)
 *   SOH 00 FF "foo.c" NUL "1234" NUL... CRC
 *                                           ACK
 *                                           "C"   (now the data)
 *   STX 01 FE data[1024] CRC
 *                                           ACK
 *   SOH 02 FD data[128] CRC   (CPMEOF padded)
 *                                           ACK
 *   EOT
 *                                           ACK
 *                                           "C"   (next header)
 *   SOH 00 FF NUL[128] CRC    (no more files)
 *                                           ACK
 *
 * Error recovery is the receiver's to drive: a bad or missing block is
 * NAKed (or, until the first data block of a file is in, asked for
 * again with 'C', which is what lrzsz does and expects) and the sender
 * repeats it. A block that arrives twice -- its ACK was lost -- is
 * ACKed again and dropped. Two CANs in a row from either end stop
 * everything.
 */
#include <stdio.h>
#include <string.h>

#include "ymodem.h"

/* The control bytes, YMODEM.DOC 7.1. */
enum {
	SOH = 0x01,	/* a 128-byte block follows */
	STX = 0x02,	/* a 1024-byte block follows */
	EOT = 0x04,	/* end of this file */
	ACK = 0x06,
	BS = 0x08,
	NAK = 0x15,
	CAN = 0x18,
	CPMEOF = 0x1a,	/* pads the last block of a file */
	WANT_CRC = 'C',
};

/* How many CANs we send to stop the other end (lrzsz sends 8; 2 is
 * the minimum that is honoured), and backspaces after them so that a
 * shell which gets them instead doesn't keep them on its line. */
#define CANCEL_RUN	8

enum phase {
	RX_HEADER,	/* receiving: want block 0 */
	RX_DATA,	/* receiving: want the next data block, or EOT */
	TX_WAIT_HOST,	/* sending: want 'C', to send the header */
	TX_HEADER_ACK,
	TX_WAIT_DATA,	/* want the second 'C', to send block 1 */
	TX_DATA_ACK,
	TX_EOT_ACK,
	TX_WAIT_FINAL,	/* want 'C', to send the empty header */
	TX_FINAL_ACK,
};

/* Where the receiver is inside a frame. */
enum parse {
	PARSE_IDLE,	/* between frames: SOH, STX, EOT or CAN */
	PARSE_NUMBER,
	PARSE_CHECK,
	PARSE_DATA,
	PARSE_CRC_HIGH,
	PARSE_CRC_LOW,
	PARSE_PURGE,	/* after an error: until the line goes quiet */
};

/*
 * CRC-16/XMODEM, a bit at a time. 8 shifts a byte is about 8 k shifts
 * for a 1 K block: microseconds at 252 MHz, against the ~9 ms the block
 * takes to arrive even at a megabit. A table would buy nothing.
 */
uint16_t
ymodem_crc16(const uint8_t *bytes, size_t len)
{
	uint16_t crc = 0;

	for (size_t i = 0; i < len; i++) {
		crc ^= (uint16_t)(bytes[i] << 8);
		for (int bit = 0; bit < 8; bit++)
			crc = (crc & 0x8000) != 0 ?
			    (uint16_t)((crc << 1) ^ 0x1021) :
			    (uint16_t)(crc << 1);
	}
	return crc;
}

static void
arm(struct ymodem *ym, uint32_t now_ms, uint32_t after_ms)
{
	ym->deadline = now_ms + after_ms;
}

static bool
expired(const struct ymodem *ym, uint32_t now_ms)
{
	return (int32_t)(now_ms - ym->deadline) >= 0;
}

/* Queue one control byte. The queue can't fill in practice (at most an
 * ACK and a 'C' per frame received); if it somehow did, the byte is
 * lost and the protocol's own timeouts recover. */
static void
queue(struct ymodem *ym, uint8_t byte)
{
	if (ym->out_len < sizeof(ym->out))
		ym->out[ym->out_len++] = byte;
}

/*
 * Offer io.send what is waiting: the frame first, then control bytes
 * (only a cancel ever follows a frame, and fail() drops the frame).
 * Returns true when nothing is left.
 */
static bool
flush(struct ymodem *ym)
{
	while (ym->tx_sent < ym->tx_len) {
		size_t taken = ym->io.send(ym->frame + ym->tx_sent,
		    ym->tx_len - ym->tx_sent, ym->io.ctx);

		if (taken == 0)
			return false;
		ym->tx_sent += taken;
	}
	while (ym->out_sent < ym->out_len) {
		size_t taken = ym->io.send(ym->out + ym->out_sent,
		    ym->out_len - ym->out_sent, ym->io.ctx);

		if (taken == 0)
			return false;
		ym->out_sent += taken;
	}
	ym->out_len = ym->out_sent = 0;
	return true;
}

bool
ymodem_drained(const struct ymodem *ym)
{
	return ym->tx_sent >= ym->tx_len && ym->out_sent >= ym->out_len;
}

/*
 * Stop, for the reason `why`. `tell_host`: send the cancel run (not
 * when the host is the one who cancelled). A frame half sent is
 * abandoned where it stands; the CANs follow it.
 */
static void
fail(struct ymodem *ym, const char *why, bool tell_host)
{
	if (ym->status != YMODEM_ACTIVE)
		return;
	ym->status = YMODEM_FAILED;
	ym->error = why;
	ym->tx_len = ym->tx_sent = 0;
	if (tell_host) {
		for (int i = 0; i < CANCEL_RUN; i++)
			queue(ym, CAN);
		for (int i = 0; i < CANCEL_RUN; i++)
			queue(ym, BS);
	}
	if (ym->file_open) {
		ym->file_open = false;
		(void)ym->io.file_end(false, ym->io.ctx);
	}
}

void
ymodem_cancel(struct ymodem *ym, const char *why)
{
	fail(ym, why, true);
}

static void
begin(struct ymodem *ym, const struct ymodem_io *io, bool sending)
{
	/* Not the frame buffer: 1 KiB of zeros nobody reads. */
	ym->status = YMODEM_ACTIVE;
	ym->sending = sending;
	ym->name[0] = '\0';
	ym->size = -1;
	ym->done = 0;
	ym->files = 0;
	ym->error = "";
	ym->engaged = false;
	ym->io = *io;
	ym->parse = PARSE_IDLE;
	ym->expected = 0;
	ym->retries = 0;
	ym->cancels = 0;
	ym->file_open = false;
	ym->block_len = ym->filled = 0;
	ym->tx_len = ym->tx_sent = 0;
	ym->out_len = ym->out_sent = 0;
}

/* --- receiving -------------------------------------------------------- */

/* The longest we wait for the frame we asked for, by phase. */
static uint32_t
rx_patience(const struct ymodem *ym)
{
	return ym->phase == RX_HEADER ? YMODEM_START_INTERVAL_MS :
	    YMODEM_BLOCK_TIMEOUT_MS;
}

void
ymodem_receive_start(struct ymodem *ym, const struct ymodem_io *io,
    uint32_t now_ms)
{
	begin(ym, io, false);
	ym->phase = RX_HEADER;
	ym->request = WANT_CRC;
	queue(ym, WANT_CRC);
	arm(ym, now_ms, rx_patience(ym));
	(void)flush(ym);
}

/*
 * A frame was damaged, or stopped half way. Don't answer yet: the rest
 * of it may still be arriving and would be taken for the answer to our
 * NAK. Wait for YMODEM_PURGE_MS of silence first (ymodem_poll then
 * repeats the request). YMODEM.DOC 7.2: "the receiver purges the line
 * before sending NAK".
 */
static void
rx_error(struct ymodem *ym, uint32_t now_ms)
{
	unsigned limit = ym->phase == RX_HEADER ? YMODEM_START_TRIES :
	    YMODEM_RETRIES;

	if (++ym->retries > limit) {
		fail(ym, "too many errors", true);
		return;
	}
	ym->parse = PARSE_PURGE;
	arm(ym, now_ms, YMODEM_PURGE_MS);
}

/*
 * Block 0: "name NUL size ..." Only the last component of the name is
 * kept -- the sender's directories mean nothing on the card, and a
 * name like "../x" must not either.
 */
static void
rx_header(struct ymodem *ym, uint32_t now_ms)
{
	const char *text = (const char *)ym->frame;
	const char *end = memchr(text, '\0', ym->block_len);
	const char *base = text;
	long size = -1;

	if (ym->block_number != 0 || end == nullptr) {
		rx_error(ym, now_ms);
		return;
	}
	ym->engaged = true;
	if (text[0] == '\0') {
		/* The empty header: the batch is over. */
		queue(ym, ACK);
		ym->status = YMODEM_DONE;
		return;
	}
	for (const char *at = text; at < end; at++)
		if (*at == '/' || *at == '\\')
			base = at + 1;
	if (*base == '\0')
		base = "noname";
	/* Cut, not refused, when longer than we hold (ymodem.h). */
	snprintf(ym->name, sizeof(ym->name), "%.*s", YMODEM_NAME_MAX, base);

	/* The length, if there is one: digits straight after the NUL. */
	const char *digit = end + 1;
	const char *limit = text + ym->block_len;
	if (digit < limit && *digit >= '0' && *digit <= '9') {
		size = 0;
		/* 2^31 / 10: stop before `long` (32 bits here) overflows. */
		while (digit < limit && *digit >= '0' && *digit <= '9' &&
		    size < 214'748'364L)
			size = size * 10 + (*digit++ - '0');
	}
	ym->size = size;
	ym->done = 0;
	if (!ym->io.file_begin(ym->name, size, ym->io.ctx)) {
		fail(ym, "can't create the file", true);
		return;
	}
	ym->file_open = true;
	ym->phase = RX_DATA;
	ym->expected = 1;
	ym->retries = 0;
	/* Until block 1 is in, 'C' is what asks for it again. */
	ym->request = WANT_CRC;
	queue(ym, ACK);
	queue(ym, WANT_CRC);
	arm(ym, now_ms, rx_patience(ym));
}

static void
rx_data(struct ymodem *ym, uint32_t now_ms)
{
	if (ym->block_number == ym->expected) {
		size_t len = ym->block_len;

		/* The header's length cuts the last block's padding. */
		if (ym->size >= 0 && (long)len > ym->size - ym->done)
			len = (size_t)(ym->size - ym->done);
		if (len > 0 && !ym->io.file_write(ym->frame, len, ym->io.ctx)) {
			fail(ym, "can't write the file", true);
			return;
		}
		ym->done += (long)len;
		ym->expected++;
		ym->retries = 0;
		ym->request = NAK;
		queue(ym, ACK);
	} else if (ym->block_number == (uint8_t)(ym->expected - 1)) {
		/*
		 * Again: our ACK was lost. If it is the header again (we
		 * are still waiting for block 1), the 'C' was lost too.
		 */
		queue(ym, ACK);
		if (ym->expected == 1 && ym->request == WANT_CRC)
			queue(ym, WANT_CRC);
	} else {
		fail(ym, "block out of sequence", true);
		return;
	}
	arm(ym, now_ms, rx_patience(ym));
}

/* A whole frame is in ym->frame: check it and act on it. */
static void
rx_frame(struct ymodem *ym, uint32_t now_ms)
{
	ym->parse = PARSE_IDLE;
	if ((uint8_t)(ym->block_number ^ ym->block_check) != 0xff ||
	    ymodem_crc16(ym->frame, ym->block_len) != ym->crc_received) {
		rx_error(ym, now_ms);
		return;
	}
	if (ym->phase == RX_HEADER)
		rx_header(ym, now_ms);
	else
		rx_data(ym, now_ms);
}

/* EOT between frames: the file is complete (or its ACK was lost). */
static void
rx_end_of_file(struct ymodem *ym, uint32_t now_ms)
{
	queue(ym, ACK);
	if (ym->phase != RX_DATA)
		return;		/* ACKed once already; the 'C' is on a timer */
	ym->file_open = false;
	if (!ym->io.file_end(ym->size < 0 || ym->done >= ym->size,
	    ym->io.ctx)) {
		fail(ym, "can't close the file", true);
		return;
	}
	ym->files++;
	ym->phase = RX_HEADER;
	ym->request = WANT_CRC;
	ym->retries = 0;
	queue(ym, WANT_CRC);
	arm(ym, now_ms, rx_patience(ym));
}

static void
rx_byte(struct ymodem *ym, uint8_t byte, uint32_t now_ms)
{
	switch (ym->parse) {
	case PARSE_PURGE:
		arm(ym, now_ms, YMODEM_PURGE_MS);
		return;
	case PARSE_IDLE:
		if (byte == CAN) {
			if (++ym->cancels >= 2)
				fail(ym, "cancelled by the host", false);
			return;
		}
		ym->cancels = 0;
		if (byte == SOH || byte == STX) {
			ym->block_len = byte == SOH ? YMODEM_BLOCK_SMALL :
			    YMODEM_BLOCK_LARGE;
			ym->parse = PARSE_NUMBER;
			break;
		}
		if (byte == EOT)
			rx_end_of_file(ym, now_ms);
		/* Anything else is the host's shell talking: not ours. */
		return;
	case PARSE_NUMBER:
		ym->block_number = byte;
		ym->parse = PARSE_CHECK;
		break;
	case PARSE_CHECK:
		ym->block_check = byte;
		ym->filled = 0;
		ym->parse = PARSE_DATA;
		break;
	case PARSE_DATA:
		ym->frame[ym->filled++] = byte;
		if (ym->filled == ym->block_len)
			ym->parse = PARSE_CRC_HIGH;
		break;
	case PARSE_CRC_HIGH:
		ym->crc_received = (uint16_t)(byte << 8);
		ym->parse = PARSE_CRC_LOW;
		break;
	case PARSE_CRC_LOW:
		ym->crc_received |= byte;
		rx_frame(ym, now_ms);
		return;
	}
	/* Inside a frame: the next byte is due soon. */
	arm(ym, now_ms, YMODEM_BYTE_TIMEOUT_MS);
}

static void
rx_timeout(struct ymodem *ym, uint32_t now_ms)
{
	if (ym->parse == PARSE_PURGE) {
		/* Quiet at last: ask again (rx_error counted the try). */
		ym->parse = PARSE_IDLE;
	} else if (ym->parse != PARSE_IDLE) {
		rx_error(ym, now_ms);	/* the frame stopped half way */
		return;
	} else {
		unsigned limit = ym->phase == RX_HEADER ?
		    YMODEM_START_TRIES : YMODEM_RETRIES;

		if (++ym->retries > limit) {
			fail(ym, ym->phase == RX_HEADER && ym->files == 0 ?
			    "the host sent nothing (run sb)" :
			    "the host stopped sending", true);
			return;
		}
	}
	queue(ym, ym->request);
	arm(ym, now_ms, rx_patience(ym));
}

/* --- sending ---------------------------------------------------------- */

/* Finish the frame whose data is at frame[3..3+len) and start it out. */
static void
tx_frame(struct ymodem *ym, uint8_t start, uint8_t number, size_t len)
{
	uint16_t crc = ymodem_crc16(ym->frame + 3, len);

	ym->frame[0] = start;
	ym->frame[1] = number;
	ym->frame[2] = (uint8_t)~number;
	ym->frame[3 + len] = (uint8_t)(crc >> 8);
	ym->frame[3 + len + 1] = (uint8_t)crc;
	ym->tx_len = 3 + len + 2;
	ym->tx_sent = 0;
}

/* Block 0: the file's header, or with `last` the empty one. */
static void
tx_header(struct ymodem *ym, bool last)
{
	char *text = (char *)ym->frame + 3;

	memset(text, 0, YMODEM_BLOCK_SMALL);
	if (!last) {
		size_t name_len = strlen(ym->name);

		memcpy(text, ym->name, name_len);
		/* 64 of name + NUL leaves 63 for at most 10 digits. */
		snprintf(text + name_len + 1,
		    YMODEM_BLOCK_SMALL - name_len - 1, "%ld", ym->size);
	}
	tx_frame(ym, SOH, 0, YMODEM_BLOCK_SMALL);
}

/*
 * Read the next block from the file and send it: 1 K, or 128 bytes
 * when that is all that is left, padded with CPMEOF (the receiver cuts
 * it by the header's length). Nothing left: EOT.
 */
static void
tx_next(struct ymodem *ym)
{
	uint8_t *data = ym->frame + 3;
	size_t got = 0;

	while (got < YMODEM_BLOCK_LARGE) {
		long count = ym->io.file_read(data + got,
		    YMODEM_BLOCK_LARGE - got, ym->io.ctx);

		if (count < 0) {
			fail(ym, "can't read the file", true);
			return;
		}
		if (count == 0)
			break;
		got += (size_t)count;
	}
	ym->retries = 0;
	ym->filled = got;
	if (got == 0) {
		ym->frame[0] = EOT;
		ym->tx_len = 1;
		ym->tx_sent = 0;
		ym->phase = TX_EOT_ACK;
		return;
	}
	size_t block = got <= YMODEM_BLOCK_SMALL ? YMODEM_BLOCK_SMALL :
	    YMODEM_BLOCK_LARGE;
	memset(data + got, CPMEOF, block - got);
	tx_frame(ym, block == YMODEM_BLOCK_SMALL ? SOH : STX, ym->expected,
	    block);
	ym->phase = TX_DATA_ACK;
}

/* The frame in the buffer, once more. */
static void
tx_again(struct ymodem *ym)
{
	if (++ym->retries > YMODEM_RETRIES) {
		fail(ym, "too many errors", true);
		return;
	}
	ym->tx_sent = 0;
}

void
ymodem_send_start(struct ymodem *ym, const struct ymodem_io *io,
    const char *name, long size, uint32_t now_ms)
{
	begin(ym, io, true);
	snprintf(ym->name, sizeof(ym->name), "%s", name);
	ym->size = size;
	ym->phase = TX_WAIT_HOST;
	arm(ym, now_ms, YMODEM_HOST_WAIT_MS);
}

static void
tx_byte(struct ymodem *ym, uint8_t byte, uint32_t now_ms)
{
	if (byte == CAN) {
		if (++ym->cancels >= 2)
			fail(ym, "cancelled by the host", false);
		return;
	}
	ym->cancels = 0;
	/*
	 * No answer can be to a frame that hasn't left yet: whatever
	 * arrives meanwhile is stale (a 'C' repeated while we were
	 * reading the card) and acting on it would send the block twice.
	 */
	if (ym->tx_sent < ym->tx_len)
		return;

	switch (ym->phase) {
	case TX_WAIT_HOST:
		if (byte == WANT_CRC) {
			ym->engaged = true;
			tx_header(ym, false);
			ym->phase = TX_HEADER_ACK;
		}
		break;
	case TX_HEADER_ACK:
		if (byte == ACK) {
			/*
			 * The 'C' that follows may be lost; the receiver
			 * repeats it after its own block timeout. Ours
			 * must be the longer, or both give up on the same
			 * tick (the host tests found this one).
			 */
			ym->phase = TX_WAIT_DATA;
			arm(ym, now_ms, YMODEM_HOST_WAIT_MS);
		} else if (byte == NAK || byte == WANT_CRC) {
			tx_again(ym);
		}
		break;
	case TX_WAIT_DATA:
		if (byte == WANT_CRC) {
			ym->expected = 1;
			ym->done = 0;
			tx_next(ym);
		}
		break;
	case TX_DATA_ACK:
		if (byte == ACK) {
			ym->done += (long)ym->filled;
			ym->expected++;
			tx_next(ym);
		} else if (byte == NAK ||
		    (byte == WANT_CRC && ym->done == 0)) {
			/* 'C' asks again only for the first block. */
			tx_again(ym);
		}
		break;
	case TX_EOT_ACK:
		if (byte == ACK) {
			ym->files++;
			ym->phase = TX_WAIT_FINAL;
			arm(ym, now_ms, YMODEM_BLOCK_TIMEOUT_MS);
		} else if (byte == NAK) {
			/* Some receivers NAK the first EOT to be sure. */
			tx_again(ym);
		}
		break;
	case TX_WAIT_FINAL:
		if (byte == WANT_CRC) {
			tx_header(ym, true);
			ym->phase = TX_FINAL_ACK;
		}
		break;
	case TX_FINAL_ACK:
		if (byte == ACK)
			ym->status = YMODEM_DONE;
		else if (byte == NAK || byte == WANT_CRC)
			tx_again(ym);
		break;
	default:
		break;
	}
}

static void
tx_timeout(struct ymodem *ym, uint32_t now_ms)
{
	switch (ym->phase) {
	case TX_WAIT_HOST:
		fail(ym, "the host never asked (run rb)", true);
		return;
	case TX_WAIT_DATA:
		fail(ym, "the host stopped answering", true);
		return;
	case TX_WAIT_FINAL:
	case TX_FINAL_ACK:
		/*
		 * The file is across and acknowledged; only the batch's
		 * goodbye is missing. That is a success.
		 */
		ym->tx_len = ym->tx_sent = 0;
		ym->status = YMODEM_DONE;
		return;
	default:
		tx_again(ym);	/* the ACK never came: send it again */
		arm(ym, now_ms, YMODEM_BLOCK_TIMEOUT_MS);
		return;
	}
}

/* --- both ------------------------------------------------------------- */

void
ymodem_feed(struct ymodem *ym, const uint8_t *bytes, size_t len,
    uint32_t now_ms)
{
	for (size_t i = 0; i < len && ym->status == YMODEM_ACTIVE; i++) {
		if (ym->sending)
			tx_byte(ym, bytes[i], now_ms);
		else
			rx_byte(ym, bytes[i], now_ms);
	}
	(void)ymodem_poll(ym, now_ms);
}

enum ymodem_status
ymodem_poll(struct ymodem *ym, uint32_t now_ms)
{
	if (ym->status == YMODEM_IDLE)
		return ym->status;
	/*
	 * A frame still leaving (a slow UART takes a second per 1 K at
	 * 9600 baud, half a minute at 300): its answer isn't late until
	 * the last byte has gone, so the clock starts then.
	 */
	bool was_sending = ym->tx_sent < ym->tx_len;
	bool drained = flush(ym);

	if (ym->status != YMODEM_ACTIVE)
		return ym->status;
	if (was_sending) {
		if (ym->tx_sent >= ym->tx_len)
			arm(ym, now_ms, YMODEM_BLOCK_TIMEOUT_MS);
		return ym->status;
	}
	if (drained && expired(ym, now_ms)) {
		if (ym->sending)
			tx_timeout(ym, now_ms);
		else
			rx_timeout(ym, now_ms);
		(void)flush(ym);
	}
	return ym->status;
}
