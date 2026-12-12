/*
 * zmodem.c — the ZMODEM state machine (zmodem.h has the interface and
 * the scope). Section numbers are ZMODEM.DOC's.
 *
 * --- the wire -----------------------------------------------------------
 *
 * Everything is a HEADER, sometimes followed by DATA SUBPACKETS.
 *
 * A header is a frame type and four bytes: either a file position
 * (least significant byte first: ZRPOS, ZDATA, ZEOF, ZACK) or flags
 * (ZF3 first, so ZF0 is the LAST byte: ZRINIT, ZFILE). Three spellings
 * (section 7.3):
 *
 *   hex      * * ZDLE B  tt pppppppp cccc  CR LF [XON]
 *            every byte as two lowercase hex digits, CRC-16. Anything
 *            can read it; used for headers with no data after them.
 *   bin16    * ZDLE A  type p0 p1 p2 p3 crc crc          (ZDLE-escaped)
 *   bin32    * ZDLE C  type p0 p1 p2 p3 crc crc crc crc  (ZDLE-escaped)
 *
 * The CRC-16 is the XMODEM one, high byte first; the CRC-32 is the
 * zip/Ethernet one, low byte first. Both cover the type and the four
 * bytes.
 *
 * A data subpacket is ZDLE-escaped bytes ended by ZDLE and one of
 * (section 7.4):
 *
 *   ZCRCE 'h'   last of the frame; a header comes next
 *   ZCRCG 'i'   more follow, no reply wanted (streaming)
 *   ZCRCQ 'j'   more follow, and send a ZACK meanwhile
 *   ZCRCW 'k'   last of the frame, and the sender waits for a ZACK
 *
 * then the CRC (of the same kind as the header that opened the frame)
 * over the data and that end byte.
 *
 * ZDLE is CAN (0x18), on purpose: five in a row abort a session from
 * the keyboard. ZDLE x sends x ^ 0x40; the bytes that must be escaped
 * are ZDLE itself, DLE, XON and XOFF in both halves of the code, and a
 * CR after an '@' (so no modem on the way sees "@ CR"). XON and XOFF
 * that arrive unescaped were put there by something in between and are
 * dropped.
 *
 * --- a session, we receive (section 8) --------------------------------
 *
 *   sz                                      VeeTee
 *   ZRQINIT                         ->
 *                                   <-      ZRINIT   (what we can do)
 *   ZFILE + "name NUL size ..." ZCRCW ->
 *                                   <-      ZRPOS 0  (start here)
 *   ZDATA 0 + subpackets ...        ->
 *        (a bad one)                <-      ZRPOS n  (again from n)
 *   ZDATA n + subpackets ... ZCRCE  ->
 *   ZEOF size                       ->
 *                                   <-      ZRINIT   (next?)
 *   ZFIN                            ->
 *                                   <-      ZFIN
 *   "OO"                            ->      (over and out; swallowed)
 *
 * Sending is the mirror image, with `rz` in our place.
 */
#include <stdio.h>
#include <string.h>

#include "zmodem.h"

enum {
	ZPAD = '*',
	ZDLE = 0x18,		/* also CAN */
	ZBIN = 'A',		/* header spellings, after ZPAD ZDLE */
	ZHEX = 'B',
	ZBIN32 = 'C',
	XON = 0x11,
	XOFF = 0x13,
	ZCRCE = 'h',
	ZCRCG = 'i',
	ZCRCQ = 'j',
	ZCRCW = 'k',
	ZRUB0 = 'l',		/* ZDLE l is 0x7f, ZDLE m is 0xff */
	ZRUB1 = 'm',
};

/* Frame types, section 11. */
enum {
	ZRQINIT = 0,	/* sender: are you there? */
	ZRINIT = 1,	/* receiver: yes, and this is what I can do */
	ZSINIT = 2,	/* sender's options, with data */
	ZACK = 3,
	ZFILE = 4,	/* a file's name and size follow */
	ZSKIP = 5,	/* receiver: not that file */
	ZNAK = 6,	/* the last header was garbled */
	ZABORT = 7,
	ZFIN = 8,	/* end of session */
	ZRPOS = 9,	/* receiver: send from this position */
	ZDATA = 10,	/* data from this position follows */
	ZEOF = 11,	/* the file ended at this position */
	ZFERR = 12,	/* a file error at the other end */
	ZCRC = 13,
	ZCHALLENGE = 14,
	ZCOMPL = 15,
	ZCAN = 16,	/* the other end saw five CANs */
	ZFREECNT = 17,	/* sender: how much room have you? */
	ZCOMMAND = 18,
	ZSTDERR = 19,
};

/* ZRINIT's ZF0: what a receiver can do (section 11.2). */
enum {
	CANFDX = 0x01,	/* send and receive at once */
	CANOVIO = 0x02,	/* receive while writing to disk */
	CANFC32 = 0x20,	/* 32-bit frame checks */
	ESCCTL = 0x40,	/* wants every control character escaped */
};

#define ZCBIN		1	/* ZFILE's ZF0: binary, as it is */
#define CANCEL_RUN	8	/* CANs we send; five are needed */
#define CANCELS_ABORT	5

enum state {
	RX_INIT,	/* sent ZRINIT: want ZFILE, ZSINIT or ZFIN */
	RX_SINIT,	/* reading ZSINIT's subpacket */
	RX_FILE_INFO,	/* reading ZFILE's subpacket */
	RX_WAIT_DATA,	/* sent ZRPOS (or between frames): want ZDATA, ZEOF */
	RX_DATA,	/* reading data subpackets */
	RX_FIN,		/* sent ZFIN: eating "OO" */
	TX_INIT,	/* sent ZRQINIT: want ZRINIT */
	TX_FILE,	/* sent ZFILE: want ZRPOS (or ZSKIP) */
	TX_DATA,	/* streaming subpackets */
	TX_WAIT_ACK,	/* sent ZCRCW at the window's end: want ZACK */
	TX_EOF,		/* sent ZEOF: want ZRINIT (or ZRPOS) */
	TX_FIN,		/* sent ZFIN: want ZFIN */
};

/* Where the reader is in the byte stream. */
enum scan {
	SCAN_HUNT,	/* looking for ZPAD */
	SCAN_PAD,	/* had ZPAD: want ZDLE */
	SCAN_KIND,	/* had ZPAD ZDLE: want A, B or C */
	SCAN_BIN,	/* collecting a binary header */
	SCAN_HEX,	/* collecting a hex header */
	SCAN_DATA,	/* collecting a subpacket's data */
	SCAN_DATA_CRC,	/* collecting its CRC */
};

/* What one byte off the line turned out to be, once unescaped. */
enum unescaped {
	ESC_NOTHING,	/* consumed; no byte yet */
	ESC_BYTE,
	ESC_END,	/* ZDLE ZCRCx: the subpacket's end, in *out */
	ESC_ERROR,	/* ZDLE and something that can't follow it */
};

/* --- checks ----------------------------------------------------------- */

/* Both bit at a time: see ymodem_crc16 for why a table buys nothing. */
uint16_t
zmodem_crc16(uint16_t crc, const uint8_t *bytes, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		crc ^= (uint16_t)(bytes[i] << 8);
		for (int bit = 0; bit < 8; bit++)
			crc = (crc & 0x8000) != 0 ?
			    (uint16_t)((crc << 1) ^ 0x1021) :
			    (uint16_t)(crc << 1);
	}
	return crc;
}

/* Reflected, polynomial 0xedb88320, inverted in and out: zlib's
 * crc32(), so a running value can be handed back in. */
uint32_t
zmodem_crc32(uint32_t crc, const uint8_t *bytes, size_t len)
{
	crc = ~crc;
	for (size_t i = 0; i < len; i++) {
		crc ^= bytes[i];
		for (int bit = 0; bit < 8; bit++)
			crc = (crc & 1) != 0 ? (crc >> 1) ^ 0xedb8'8320u :
			    crc >> 1;
	}
	return ~crc;
}

/* --- time and output -------------------------------------------------- */

static void
arm(struct zmodem *zm, uint32_t now_ms, uint32_t after_ms)
{
	zm->deadline = now_ms + after_ms;
}

static uint32_t
patience(const struct zmodem *zm)
{
	return zm->state == RX_FIN ? ZMODEM_FIN_MS : ZMODEM_TIMEOUT_MS;
}

/* Append to the outgoing buffer. It is sized for the worst case
 * (ZMODEM_TX_MAX); a byte that still doesn't fit is dropped and the
 * CRC at the other end says so. */
static void
put(struct zmodem *zm, uint8_t byte)
{
	if (zm->tx_len < sizeof(zm->tx))
		zm->tx[zm->tx_len++] = byte;
	zm->last_sent = byte;
}

/* A byte of a binary header or of data, escaped if it must be
 * (section 7.2). */
static void
put_escaped(struct zmodem *zm, uint8_t byte)
{
	uint8_t low = byte & 0x7f;
	bool escape = byte == ZDLE || low == 0x10 || low == XON ||
	    low == XOFF || (low == '\r' && (zm->last_sent & 0x7f) == '@') ||
	    (zm->escape_all && (byte & 0x60) == 0);

	if (escape) {
		put(zm, ZDLE);
		byte ^= 0x40;
	}
	put(zm, byte);
}

static void
put_hex(struct zmodem *zm, uint8_t byte)
{
	static const char digits[] = "0123456789abcdef";

	put(zm, (uint8_t)digits[byte >> 4]);
	put(zm, (uint8_t)digits[byte & 15]);
}

/* A hex header of `type` with the four bytes `body`. */
static void
send_hex(struct zmodem *zm, uint8_t type, const uint8_t body[4])
{
	uint8_t packed[5] = {type, body[0], body[1], body[2], body[3]};
	uint16_t crc = zmodem_crc16(0, packed, sizeof(packed));

	put(zm, ZPAD);
	put(zm, ZPAD);
	put(zm, ZDLE);
	put(zm, ZHEX);
	for (size_t i = 0; i < sizeof(packed); i++)
		put_hex(zm, packed[i]);
	put_hex(zm, (uint8_t)(crc >> 8));
	put_hex(zm, (uint8_t)crc);
	/* CR, and LF with its top bit set, as lrzsz sends them; then an
	 * XON in case line noise stopped the other end's output, except
	 * after the two headers that may be the last thing said. */
	put(zm, '\r');
	put(zm, '\n' | 0x80);
	if (type != ZFIN && type != ZACK)
		put(zm, XON);
}

static void
send_hex_pos(struct zmodem *zm, uint8_t type, long pos)
{
	uint32_t value = (uint32_t)pos;
	uint8_t body[4] = {(uint8_t)value, (uint8_t)(value >> 8),
	    (uint8_t)(value >> 16), (uint8_t)(value >> 24)};

	send_hex(zm, type, body);
}

/* A binary header, 32-bit if the receiver takes them. */
static void
send_bin(struct zmodem *zm, uint8_t type, const uint8_t body[4])
{
	uint8_t packed[5] = {type, body[0], body[1], body[2], body[3]};

	put(zm, ZPAD);
	put(zm, ZDLE);
	put(zm, zm->use_crc32 ? ZBIN32 : ZBIN);
	for (size_t i = 0; i < sizeof(packed); i++)
		put_escaped(zm, packed[i]);
	if (zm->use_crc32) {
		uint32_t crc = zmodem_crc32(0, packed, sizeof(packed));

		for (int i = 0; i < 4; i++)
			put_escaped(zm, (uint8_t)(crc >> (8 * i)));
	} else {
		uint16_t crc = zmodem_crc16(0, packed, sizeof(packed));

		put_escaped(zm, (uint8_t)(crc >> 8));
		put_escaped(zm, (uint8_t)crc);
	}
}

/* A data subpacket ending in `end` (ZCRCE and friends). */
static void
send_data(struct zmodem *zm, const uint8_t *data, size_t len, uint8_t end)
{
	for (size_t i = 0; i < len; i++)
		put_escaped(zm, data[i]);
	put(zm, ZDLE);
	put(zm, end);
	if (zm->use_crc32) {
		uint32_t crc = zmodem_crc32(zmodem_crc32(0, data, len), &end,
		    1);

		for (int i = 0; i < 4; i++)
			put_escaped(zm, (uint8_t)(crc >> (8 * i)));
	} else {
		uint16_t crc = zmodem_crc16(zmodem_crc16(0, data, len), &end,
		    1);

		put_escaped(zm, (uint8_t)(crc >> 8));
		put_escaped(zm, (uint8_t)crc);
	}
}

/* Offer io.send what is waiting; true when nothing is left. */
static bool
flush(struct zmodem *zm)
{
	while (zm->tx_sent < zm->tx_len) {
		size_t taken = zm->io.send(zm->tx + zm->tx_sent,
		    zm->tx_len - zm->tx_sent, zm->io.ctx);

		if (taken == 0)
			return false;
		zm->tx_sent += taken;
	}
	zm->tx_len = zm->tx_sent = 0;
	return true;
}

bool
zmodem_drained(const struct zmodem *zm)
{
	return zm->tx_sent >= zm->tx_len;
}

/*
 * Stop, for the reason `why`; `tell_host` sends the cancel run (not
 * when it was the host that cancelled). Whatever was on its way out
 * is abandoned for it.
 */
static void
fail(struct zmodem *zm, const char *why, bool tell_host)
{
	if (zm->status != ZMODEM_ACTIVE)
		return;
	zm->status = ZMODEM_FAILED;
	zm->error = why;
	zm->tx_len = zm->tx_sent = 0;
	if (tell_host) {
		for (int i = 0; i < CANCEL_RUN; i++)
			put(zm, ZDLE);
		for (int i = 0; i < CANCEL_RUN; i++)
			put(zm, 0x08);
	}
	if (zm->file_open) {
		zm->file_open = false;
		(void)zm->io.file_end(false, zm->io.ctx);
	}
}

void
zmodem_cancel(struct zmodem *zm, const char *why)
{
	fail(zm, why, true);
}

static void
begin(struct zmodem *zm, const struct zmodem_io *io, bool sending)
{
	bool crc16_only = zm->crc16_only;

	/* All but the two big buffers, which are written before read. */
	memset(zm, 0, offsetof(struct zmodem, data));
	zm->tx_len = zm->tx_sent = 0;
	zm->crc16_only = crc16_only;
	zm->status = ZMODEM_ACTIVE;
	zm->sending = sending;
	zm->size = -1;
	zm->error = "";
	zm->io = *io;
	zm->scan = SCAN_HUNT;
}

static long
header_pos(const struct zmodem *zm)
{
	return (long)((uint32_t)zm->header[1] | (uint32_t)zm->header[2] << 8 |
	    (uint32_t)zm->header[3] << 16 | (uint32_t)zm->header[4] << 24);
}

/* Expect a subpacket next (after ZFILE, ZDATA, ZSINIT, or ZCRCG/Q). */
static void
scan_data(struct zmodem *zm)
{
	zm->scan = SCAN_DATA;
	zm->data_len = 0;
	zm->escaped = false;
}

/* --- receiving -------------------------------------------------------- */

static void
rx_send_init(struct zmodem *zm)
{
	/* The window in ZP0/ZP1; ZF0, the last byte, says what we can. */
	uint8_t body[4] = {(uint8_t)zm->window, (uint8_t)(zm->window >> 8), 0,
	    CANFDX};

	if (zm->window == 0)
		body[3] |= CANOVIO;
	if (!zm->crc16_only)
		body[3] |= CANFC32;
	send_hex(zm, ZRINIT, body);
}

void
zmodem_receive_start(struct zmodem *zm, const struct zmodem_io *io,
    unsigned window, uint32_t now_ms)
{
	begin(zm, io, false);
	/* The field is 16 bits; and under a subpacket would deadlock. */
	zm->window = window > 0xffff ? 0xffff : window;
	zm->state = RX_INIT;
	rx_send_init(zm);
	arm(zm, now_ms, patience(zm));
	(void)flush(zm);
}

/*
 * Something in the data was wrong, or nothing came: ask for it again
 * from the last byte we have. What is still arriving of the old frame
 * is skipped by the hunt for the next header (a ZDATA at our offset).
 */
static void
rx_reposition(struct zmodem *zm, uint32_t now_ms)
{
	if (++zm->retries > ZMODEM_RETRIES) {
		fail(zm, "too many errors", true);
		return;
	}
	send_hex_pos(zm, ZRPOS, zm->offset);
	zm->state = RX_WAIT_DATA;
	zm->scan = SCAN_HUNT;
	arm(zm, now_ms, patience(zm));
}

/* A header or subpacket failed its check, or broke off. */
static void
rx_garbled(struct zmodem *zm, uint32_t now_ms)
{
	zm->scan = SCAN_HUNT;
	if (zm->state == RX_DATA || zm->state == RX_WAIT_DATA ||
	    zm->file_open) {
		rx_reposition(zm, now_ms);
	} else if (zm->state == RX_FILE_INFO || zm->state == RX_SINIT) {
		static const uint8_t none[4] = {0};

		send_hex(zm, ZNAK, none);	/* say it again */
		zm->state = RX_INIT;
		arm(zm, now_ms, patience(zm));
	}
	/* Otherwise: noise between frames. The timeout asks again. */
}

/* ZFILE's subpacket: "name NUL size mtime mode ... NUL". */
static void
rx_file_info(struct zmodem *zm, uint32_t now_ms)
{
	const char *text = (const char *)zm->data;
	const char *end = memchr(text, '\0', zm->data_len);
	const char *base = text;
	long size = -1;

	if (zm->file_open) {
		/* The repeat (rx_header, ZFILE). Not an error: no count. */
		send_hex_pos(zm, ZRPOS, zm->offset);
		zm->state = RX_WAIT_DATA;
		arm(zm, now_ms, patience(zm));
		return;
	}
	if (end == nullptr || end == text) {
		rx_garbled(zm, now_ms);
		return;
	}
	/* The last component only, as lib/ymodem and for its reason. */
	for (const char *at = text; at < end; at++)
		if (*at == '/' || *at == '\\')
			base = at + 1;
	if (*base == '\0')
		base = "noname";
	snprintf(zm->name, sizeof(zm->name), "%.*s", ZMODEM_NAME_MAX, base);

	const char *digit = end + 1;
	const char *limit = text + zm->data_len;
	if (digit < limit && *digit >= '0' && *digit <= '9') {
		size = 0;
		while (digit < limit && *digit >= '0' && *digit <= '9' &&
		    size < 214'748'364L)
			size = size * 10 + (*digit++ - '0');
	}
	/* An estimate, says the DOC: shown, never used to cut the file. */
	zm->size = size;
	zm->done = 0;
	zm->offset = 0;
	if (!zm->io.file_begin(zm->name, size, zm->io.ctx)) {
		fail(zm, "can't create the file", true);
		return;
	}
	zm->file_open = true;
	zm->retries = 0;
	send_hex_pos(zm, ZRPOS, 0);
	zm->state = RX_WAIT_DATA;
	zm->scan = SCAN_HUNT;
	arm(zm, now_ms, patience(zm));
}

/* A subpacket arrived whole and its CRC was right. */
static void
rx_subpacket(struct zmodem *zm, uint32_t now_ms)
{
	zm->scan = SCAN_HUNT;
	switch (zm->state) {
	case RX_SINIT:
		/* Its attention string: we have no use for one. */
		send_hex_pos(zm, ZACK, 1);
		zm->state = RX_INIT;
		arm(zm, now_ms, patience(zm));
		return;
	case RX_FILE_INFO:
		rx_file_info(zm, now_ms);
		return;
	case RX_DATA:
		break;
	default:
		return;
	}
	if (zm->data_len > 0 &&
	    !zm->io.file_write(zm->data, zm->data_len, zm->io.ctx)) {
		fail(zm, "can't write the file", true);
		return;
	}
	zm->offset += (long)zm->data_len;
	zm->done = zm->offset;
	zm->retries = 0;
	arm(zm, now_ms, patience(zm));
	switch (zm->data_end) {
	case ZCRCQ:
		send_hex_pos(zm, ZACK, zm->offset);
		[[fallthrough]];
	case ZCRCG:
		scan_data(zm);		/* the next one follows at once */
		break;
	case ZCRCW:
		send_hex_pos(zm, ZACK, zm->offset);
		[[fallthrough]];
	default:			/* ZCRCE */
		zm->state = RX_WAIT_DATA;
		break;
	}
}

/* A header arrived whole and its CRC was right. */
static void
rx_header(struct zmodem *zm, uint8_t type, uint32_t now_ms)
{
	static const uint8_t none[4] = {0};

	switch (type) {
	case ZRQINIT:
		if (zm->state == RX_INIT) {
			rx_send_init(zm);
			arm(zm, now_ms, patience(zm));
		}
		break;
	case ZSINIT:
		zm->state = RX_SINIT;
		scan_data(zm);
		arm(zm, now_ms, patience(zm));
		break;
	case ZFILE:
		/*
		 * While a file is open this is the same ZFILE again (lrzsz
		 * sends one for every ZRINIT it sees, and there are two at
		 * the start): no sender begins a file before the ZEOF of
		 * the last. Its subpacket is read and rx_file_info only
		 * repeats where we are.
		 */
		zm->state = RX_FILE_INFO;
		scan_data(zm);
		arm(zm, now_ms, patience(zm));
		break;
	case ZDATA:
		if (!zm->file_open)
			break;
		if (header_pos(zm) != zm->offset) {
			/* Not where we are: say where that is. */
			rx_reposition(zm, now_ms);
			break;
		}
		zm->state = RX_DATA;
		scan_data(zm);
		arm(zm, now_ms, patience(zm));
		break;
	case ZEOF:
		/* One for another position is left over from before a
		 * ZRPOS: the real one will come (section 8.2). */
		if (!zm->file_open || header_pos(zm) != zm->offset)
			break;
		zm->file_open = false;
		if (!zm->io.file_end(true, zm->io.ctx)) {
			fail(zm, "can't close the file", true);
			break;
		}
		zm->files++;
		zm->retries = 0;
		zm->state = RX_INIT;
		rx_send_init(zm);
		arm(zm, now_ms, patience(zm));
		break;
	case ZFIN:
		send_hex(zm, ZFIN, none);
		zm->state = RX_FIN;
		zm->fin_seen = 0;
		arm(zm, now_ms, patience(zm));
		break;
	case ZNAK:
		/* Our last header was garbled: the timeout's answer, now. */
		zm->deadline = now_ms;
		break;
	case ZFREECNT:
		send_hex_pos(zm, ZACK, 0);	/* 0: no limit to speak of */
		break;
	case ZABORT:
	case ZCAN:
	case ZFERR:
		fail(zm, "the host gave up", false);
		break;
	default:
		break;	/* ZCOMMAND and the rest: not for a terminal */
	}
}

static void
rx_timeout(struct zmodem *zm, uint32_t now_ms)
{
	switch (zm->state) {
	case RX_FIN:
		zm->status = ZMODEM_DONE;	/* no "OO": never mind */
		return;
	case RX_INIT:
		if (++zm->retries > ZMODEM_START_TRIES) {
			fail(zm, zm->files == 0 && !zm->engaged ?
			    "the host sent nothing (run sz)" :
			    "the host stopped sending", true);
			return;
		}
		rx_send_init(zm);
		arm(zm, now_ms, patience(zm));
		return;
	default:
		rx_garbled(zm, now_ms);
		return;
	}
}

/* --- sending ---------------------------------------------------------- */

static void
tx_send_request(struct zmodem *zm)
{
	static const uint8_t none[4] = {0};

	send_hex(zm, ZRQINIT, none);
}

/* ZFILE and its subpacket: the name, NUL, the size, NUL. */
static void
tx_send_file(struct zmodem *zm)
{
	static const uint8_t binary[4] = {0, 0, 0, ZCBIN};
	char info[ZMODEM_NAME_MAX + 1 + 12 + 1];
	size_t name_len = strlen(zm->name);
	int digits;

	memcpy(info, zm->name, name_len + 1);
	digits = snprintf(info + name_len + 1, sizeof(info) - name_len - 1,
	    "%ld", zm->size);
	send_bin(zm, ZFILE, binary);
	send_data(zm, (const uint8_t *)info, name_len + 1 + (size_t)digits + 1,
	    ZCRCW);
}

static void
tx_send_fin(struct zmodem *zm, uint32_t now_ms)
{
	static const uint8_t none[4] = {0};

	send_hex(zm, ZFIN, none);
	zm->state = TX_FIN;
	arm(zm, now_ms, patience(zm));
}

/* The session is over, properly; whether the file went is another
 * matter. */
static void
tx_finish(struct zmodem *zm)
{
	if (zm->skipped) {
		zm->status = ZMODEM_FAILED;
		zm->error = "the host refused the file (it exists there?)";
	} else {
		zm->status = ZMODEM_DONE;
	}
}

/*
 * The outgoing buffer is empty and there is file left: frame the next
 * subpacket. Streaming (ZCRCG) until the receiver's window is used up,
 * where a ZCRCW makes us wait for its ZACK; the file's last subpacket
 * closes the frame (ZCRCE) and the ZEOF follows on the next call.
 */
static void
tx_produce(struct zmodem *zm, uint32_t now_ms)
{
	size_t got = 0, want = sizeof(zm->data);
	/* What the receiver's window still has room for this frame. */
	unsigned room = zm->in_frame ? zm->window_left : zm->window;
	uint8_t end = ZCRCG;

	if (zm->window != 0 && room < want)
		want = room;
	while (got < want) {
		long count = zm->io.file_read(zm->data + got, want - got,
		    zm->io.ctx);

		if (count < 0) {
			fail(zm, "can't read the file", true);
			return;
		}
		if (count == 0)
			break;
		got += (size_t)count;
	}
	zm->read_pos += (long)got;
	if (got == 0) {
		if (zm->in_frame)
			send_data(zm, zm->data, 0, ZCRCE);
		zm->in_frame = false;
		send_hex_pos(zm, ZEOF, zm->offset);
		zm->state = TX_EOF;
		arm(zm, now_ms, patience(zm));
		return;
	}
	if (!zm->in_frame) {
		uint32_t pos = (uint32_t)zm->offset;
		uint8_t body[4] = {(uint8_t)pos, (uint8_t)(pos >> 8),
		    (uint8_t)(pos >> 16), (uint8_t)(pos >> 24)};

		send_bin(zm, ZDATA, body);
		zm->in_frame = true;
	}
	zm->offset += (long)got;
	zm->done = zm->offset;
	if (zm->window != 0 && got >= room) {
		end = ZCRCW;
		zm->in_frame = false;
		zm->state = TX_WAIT_ACK;
		arm(zm, now_ms, patience(zm));
	} else {
		zm->window_left = room - (unsigned)got;
		if (zm->size >= 0 && zm->offset >= zm->size) {
			end = ZCRCE;
			zm->in_frame = false;
		}
	}
	send_data(zm, zm->data, got, end);
}

void
zmodem_send_start(struct zmodem *zm, const struct zmodem_io *io,
    const char *name, long size, uint32_t now_ms)
{
	begin(zm, io, true);
	snprintf(zm->name, sizeof(zm->name), "%.*s", ZMODEM_NAME_MAX, name);
	zm->size = size;
	zm->state = TX_INIT;
	tx_send_request(zm);
	arm(zm, now_ms, patience(zm));
	(void)flush(zm);
}

/* The receiver wants the file from `pos` (the start, or after an
 * error). Whatever we had framed past that is thrown away. */
static void
tx_reposition(struct zmodem *zm, long pos)
{
	if (++zm->retries > ZMODEM_REPOSITIONS) {
		fail(zm, "too many errors", true);
		return;
	}
	if (pos < 0 || (zm->size >= 0 && pos > zm->size)) {
		fail(zm, "the host asked for a byte that isn't there", true);
		return;
	}
	if (pos != zm->read_pos) {
		if (!zm->io.file_seek(pos, zm->io.ctx)) {
			fail(zm, "can't read the file", true);
			return;
		}
		zm->read_pos = pos;
	}
	zm->offset = pos;
	zm->done = pos;
	zm->tx_len = zm->tx_sent = 0;
	zm->in_frame = false;
	zm->state = TX_DATA;
}

static void
tx_header(struct zmodem *zm, uint8_t type, uint32_t now_ms)
{
	switch (type) {
	case ZRINIT:
		if (zm->state == TX_INIT) {
			/*
			 * Only the first. A receiver says ZRINIT when it
			 * starts and again to our ZRQINIT, so a second one
			 * is on its way while our ZFILE is; answering it
			 * with another ZFILE starts the file twice. If the
			 * ZFILE really was lost, the timeout resends it.
			 */
			uint8_t can = zm->header[4];	/* ZF0 */

			zm->use_crc32 = (can & CANFC32) != 0 &&
			    !zm->crc16_only;
			zm->escape_all = (can & ESCCTL) != 0;
			zm->window = (unsigned)zm->header[1] |
			    (unsigned)zm->header[2] << 8;
			tx_send_file(zm);
			zm->state = TX_FILE;
			arm(zm, now_ms, patience(zm));
		} else if (zm->state == TX_EOF) {
			/* The file is in: that is what this ZRINIT says. */
			zm->files++;
			tx_send_fin(zm, now_ms);
		}
		break;
	case ZRPOS:
		if (zm->state == TX_FILE || zm->state == TX_DATA ||
		    zm->state == TX_WAIT_ACK || zm->state == TX_EOF)
			tx_reposition(zm, header_pos(zm));
		break;
	case ZACK:
		if (zm->state == TX_WAIT_ACK && header_pos(zm) == zm->offset) {
			zm->retries = 0;
			zm->state = TX_DATA;
		}
		break;
	case ZSKIP:
		if (zm->state == TX_FILE) {
			zm->skipped = true;
			tx_send_fin(zm, now_ms);
		}
		break;
	case ZFIN:
		if (zm->state == TX_FIN) {
			put(zm, 'O');	/* "over and out", section 8.3 */
			put(zm, 'O');
			tx_finish(zm);
		}
		break;
	case ZNAK:
		zm->deadline = now_ms;	/* as if it had timed out */
		break;
	case ZCHALLENGE:
		/* Echo the number back: proves we aren't a recording. */
		send_hex(zm, ZACK, zm->header + 1);
		break;
	case ZABORT:
	case ZCAN:
	case ZFERR:
		fail(zm, "the host gave up", false);
		break;
	default:
		break;
	}
}

static void
tx_timeout(struct zmodem *zm, uint32_t now_ms)
{
	switch (zm->state) {
	case TX_INIT:
		if (++zm->retries > ZMODEM_START_TRIES) {
			fail(zm, "the host never answered (run rz)", true);
			return;
		}
		tx_send_request(zm);
		break;
	case TX_FILE:
		if (++zm->retries > ZMODEM_RETRIES) {
			fail(zm, "the host stopped answering", true);
			return;
		}
		tx_send_file(zm);
		break;
	case TX_WAIT_ACK:
		/* The ZACK was lost, or the data was: carry on with a new
		 * frame, and a ZRPOS will say if it was the data. */
		if (++zm->retries > ZMODEM_RETRIES) {
			fail(zm, "the host stopped answering", true);
			return;
		}
		zm->state = TX_DATA;
		return;
	case TX_EOF:
		if (++zm->retries > ZMODEM_RETRIES) {
			fail(zm, "the host stopped answering", true);
			return;
		}
		send_hex_pos(zm, ZEOF, zm->offset);
		break;
	case TX_FIN:
		/* The file was acknowledged; only the goodbye is missing. */
		tx_finish(zm);
		return;
	default:
		return;		/* TX_DATA: we are the ones talking */
	}
	arm(zm, now_ms, patience(zm));
}

/* --- the byte stream, both ways ---------------------------------------- */

/* Undo ZDLE escaping, a byte at a time (section 7.2). */
static enum unescaped
unescape(struct zmodem *zm, uint8_t byte, uint8_t *out)
{
	if (!zm->escaped) {
		if (byte == ZDLE) {
			zm->escaped = true;
			return ESC_NOTHING;
		}
		/* Flow control someone else put in: not data. */
		if ((byte & 0x7f) == XON || (byte & 0x7f) == XOFF)
			return ESC_NOTHING;
		*out = byte;
		return ESC_BYTE;
	}
	if (byte == ZDLE)
		return ESC_NOTHING;	/* a run of CANs; zmodem_feed counts */
	zm->escaped = false;
	if (byte >= ZCRCE && byte <= ZCRCW) {
		*out = byte;
		return ESC_END;
	}
	if (byte == ZRUB0 || byte == ZRUB1) {
		*out = byte == ZRUB0 ? 0x7f : 0xff;
		return ESC_BYTE;
	}
	if ((byte & 0x60) == 0x40) {
		*out = byte ^ 0x40;
		return ESC_BYTE;
	}
	return ESC_ERROR;
}

static void
garbled(struct zmodem *zm, uint32_t now_ms)
{
	zm->scan = SCAN_HUNT;
	if (!zm->sending)
		rx_garbled(zm, now_ms);
	/* Sending: the receiver repeats what matters. */
}

/* A header's bytes are all in zm->header: check and act. */
static void
header_complete(struct zmodem *zm, bool crc32, uint32_t now_ms)
{
	bool good;

	zm->scan = SCAN_HUNT;
	if (crc32) {
		uint32_t sent = (uint32_t)zm->header[5] |
		    (uint32_t)zm->header[6] << 8 |
		    (uint32_t)zm->header[7] << 16 |
		    (uint32_t)zm->header[8] << 24;

		good = zmodem_crc32(0, zm->header, 5) == sent;
	} else {
		uint16_t sent = (uint16_t)(zm->header[5] << 8 | zm->header[6]);

		good = zmodem_crc16(0, zm->header, 5) == sent;
	}
	if (!good) {
		garbled(zm, now_ms);
		return;
	}
	zm->engaged = true;
	/* The subpackets after this header are checked the way it was. */
	zm->data_crc32 = crc32;
	if (zm->sending)
		tx_header(zm, zm->header[0], now_ms);
	else
		rx_header(zm, zm->header[0], now_ms);
}

static void
data_complete(struct zmodem *zm, uint32_t now_ms)
{
	bool good;

	if (zm->data_crc32) {
		uint32_t sent = (uint32_t)zm->crc_bytes[0] |
		    (uint32_t)zm->crc_bytes[1] << 8 |
		    (uint32_t)zm->crc_bytes[2] << 16 |
		    (uint32_t)zm->crc_bytes[3] << 24;

		good = zmodem_crc32(zmodem_crc32(0, zm->data, zm->data_len),
		    &zm->data_end, 1) == sent;
	} else {
		uint16_t sent = (uint16_t)(zm->crc_bytes[0] << 8 |
		    zm->crc_bytes[1]);

		good = zmodem_crc16(zmodem_crc16(0, zm->data, zm->data_len),
		    &zm->data_end, 1) == sent;
	}
	if (!good)
		garbled(zm, now_ms);
	else if (!zm->sending)
		rx_subpacket(zm, now_ms);
	else
		zm->scan = SCAN_HUNT;	/* nobody sends a sender data */
}

static int
hex_value(uint8_t byte)
{
	if (byte >= '0' && byte <= '9')
		return byte - '0';
	if (byte >= 'a' && byte <= 'f')
		return byte - 'a' + 10;
	if (byte >= 'A' && byte <= 'F')
		return byte - 'A' + 10;
	return -1;
}

static void
scan_byte(struct zmodem *zm, uint8_t byte, uint32_t now_ms)
{
	uint8_t value = 0;

	switch (zm->scan) {
	case SCAN_HUNT:
		if (byte == ZPAD) {
			zm->scan = SCAN_PAD;
		} else if (zm->state == RX_FIN && byte == 'O') {
			if (++zm->fin_seen >= 2)
				zm->status = ZMODEM_DONE;
		}
		break;
	case SCAN_PAD:
		if (byte == ZDLE)
			zm->scan = SCAN_KIND;
		else if (byte != ZPAD)
			zm->scan = SCAN_HUNT;
		break;
	case SCAN_KIND:
		zm->header_got = 0;
		zm->escaped = false;
		zm->hex_half = false;
		if (byte == ZBIN) {
			zm->header_need = 7;
			zm->scan = SCAN_BIN;
		} else if (byte == ZBIN32) {
			zm->header_need = 9;
			zm->scan = SCAN_BIN;
		} else if (byte == ZHEX) {
			zm->header_need = 7;
			zm->scan = SCAN_HEX;
		} else {
			zm->scan = SCAN_HUNT;
		}
		break;
	case SCAN_BIN:
		switch (unescape(zm, byte, &value)) {
		case ESC_NOTHING:
			break;
		case ESC_BYTE:
			zm->header[zm->header_got++] = value;
			if (zm->header_got == zm->header_need)
				header_complete(zm, zm->header_need == 9,
				    now_ms);
			break;
		default:
			garbled(zm, now_ms);
			break;
		}
		break;
	case SCAN_HEX: {
		int digit = hex_value(byte & 0x7f);

		if (digit < 0) {
			garbled(zm, now_ms);
			break;
		}
		if (!zm->hex_half) {
			zm->hex_high = (uint8_t)digit;
			zm->hex_half = true;
			break;
		}
		zm->hex_half = false;
		zm->header[zm->header_got++] =
		    (uint8_t)(zm->hex_high << 4 | digit);
		if (zm->header_got == zm->header_need)
			header_complete(zm, false, now_ms);
		/* The CR LF XON after it is nothing to the hunt. */
		break;
	}
	case SCAN_DATA:
		switch (unescape(zm, byte, &value)) {
		case ESC_NOTHING:
			break;
		case ESC_BYTE:
			if (zm->data_len == sizeof(zm->data)) {
				/* `sz -8`: bigger than we hold. Asking
				 * again would get the same; say so. */
				fail(zm, "subpackets too big (sz -8?)", true);
				break;
			}
			zm->data[zm->data_len++] = value;
			break;
		case ESC_END:
			zm->data_end = value;
			zm->crc_got = 0;
			zm->scan = SCAN_DATA_CRC;
			break;
		default:
			garbled(zm, now_ms);
			break;
		}
		break;
	case SCAN_DATA_CRC:
		switch (unescape(zm, byte, &value)) {
		case ESC_NOTHING:
			break;
		case ESC_BYTE:
			zm->crc_bytes[zm->crc_got++] = value;
			if (zm->crc_got == (zm->data_crc32 ? 4 : 2))
				data_complete(zm, now_ms);
			break;
		default:
			garbled(zm, now_ms);
			break;
		}
		break;
	}
}

void
zmodem_feed(struct zmodem *zm, const uint8_t *bytes, size_t len,
    uint32_t now_ms)
{
	for (size_t i = 0; i < len && zm->status == ZMODEM_ACTIVE; i++) {
		/* Five CANs running: someone is leaning on Ctrl+X, or
		 * the other program has given up (section 7.2). */
		if (bytes[i] != ZDLE) {
			zm->cancels = 0;
		} else if (++zm->cancels >= CANCELS_ABORT) {
			fail(zm, "cancelled by the host", false);
			break;
		}
		scan_byte(zm, bytes[i], now_ms);
	}
	(void)zmodem_poll(zm, now_ms);
}

enum zmodem_status
zmodem_poll(struct zmodem *zm, uint32_t now_ms)
{
	if (zm->status == ZMODEM_IDLE)
		return zm->status;
	/* As in ymodem_poll: an answer isn't late until the question
	 * has finished leaving, so the clock starts when it has. */
	bool was_pending = zm->tx_sent < zm->tx_len;
	bool drained = flush(zm);

	if (zm->status != ZMODEM_ACTIVE || !drained)
		return zm->status;
	if (was_pending && zm->state != TX_DATA)
		arm(zm, now_ms, patience(zm));
	if (zm->state == TX_DATA) {
		tx_produce(zm, now_ms);
		(void)flush(zm);
	} else if ((int32_t)(now_ms - zm->deadline) >= 0) {
		if (zm->sending)
			tx_timeout(zm, now_ms);
		else
			rx_timeout(zm, now_ms);
		(void)flush(zm);
	}
	return zm->status;
}
