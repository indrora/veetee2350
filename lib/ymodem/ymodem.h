/*
 * ymodem.h — YMODEM batch file transfer, both directions, as a state
 * machine with no hardware, no file system and no clock of its own.
 *
 * Layering: a pure module like lib/ttyrec and lib/qoi (host-testable, no
 * allocation, no pico-sdk). The app (src/xfer_sd.c) owns the line and
 * the SD card and joins the three with the callbacks in `struct
 * ymodem_io`.
 *
 * The protocol is Chuck Forsberg's, "XMODEM/YMODEM Protocol Reference"
 * (rev. 1988-10-14), referred to below as "YMODEM.DOC". What is
 * implemented, and what the host runs against it:
 *
 *   Receive  (host: `sb file...`, lrzsz)   chapter 5 "YMODEM Batch File
 *     Transmission": CRC-16 only ('C' handshake), 128-byte (SOH) and
 *     1024-byte (STX) blocks mixed freely, any number of files, each
 *     cut to the length its header gives.
 *   Send     (host: `rb`)                  one file per batch, 1024-byte
 *     blocks with a short last one, then the empty header that ends
 *     the batch.
 *
 * Not implemented, on purpose: bare XMODEM (no name, no length, a file
 * padded to the block: the user's call, 2026-12-11), the checksum
 * fallback (every YMODEM receiver asks with 'C'), and YMODEM-g (no
 * acknowledgements, so nothing to gain here: the card is faster than
 * the line).
 *
 * Why poll-driven: the firmware's main loop must keep turning (USB,
 * the watchdog, the keyboard that cancels). Nothing here waits. The
 * caller hands in bytes as they arrive (ymodem_feed) and the time
 * (ymodem_poll); the machine answers through io->send, which may take
 * fewer bytes than offered -- the UART's transmit ring is smaller than
 * a 1 K block (lib/hal/serial.h drops what doesn't fit) -- and the
 * rest goes on a later poll.
 *
 * All times are milliseconds on a free-running 32-bit counter and are
 * compared by signed difference, so wrap-around is harmless.
 */
#ifndef YMODEM_H
#define YMODEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YMODEM_BLOCK_SMALL	128	/* SOH block */
#define YMODEM_BLOCK_LARGE	1024	/* STX block */
/* Start byte, block number, its complement; the data; CRC high, low. */
#define YMODEM_FRAME_MAX	(3 + YMODEM_BLOCK_LARGE + 2)
#define YMODEM_NAME_MAX		64	/* as STORAGE_NAME_MAX; longer is cut */

/*
 * Timing and patience (YMODEM.DOC 7.2 suggests 10 s per block and 10
 * retries; the header wait is ours).
 */
#define YMODEM_START_INTERVAL_MS 3000	/* between 'C's asking for a header */
#define YMODEM_START_TRIES	20	/* 60 s for someone to type `sb` */
#define YMODEM_BLOCK_TIMEOUT_MS	10000	/* a block, or its ACK */
#define YMODEM_BYTE_TIMEOUT_MS	1000	/* silence inside a block */
#define YMODEM_PURGE_MS		500	/* quiet line wanted before a NAK */
#define YMODEM_RETRIES		10	/* per block */
#define YMODEM_HOST_WAIT_MS	60000	/* sending: for `rb` to say 'C' */

enum ymodem_status {
	YMODEM_IDLE,		/* never started */
	YMODEM_ACTIVE,
	YMODEM_DONE,		/* the batch ended properly */
	YMODEM_FAILED,		/* see ymodem_error() */
};

/*
 * The caller's side. `ctx` is passed back to every callback. A file
 * callback that returns false (or -1) aborts the transfer: the other
 * end is sent the cancel sequence and the status becomes FAILED.
 */
struct ymodem_io {
	/*
	 * Bytes for the line. Returns how many were taken (0 is fine);
	 * the rest are offered again on the next ymodem_poll.
	 */
	size_t	(*send)(const uint8_t *bytes, size_t len, void *ctx);

	/*
	 * Receiving. file_begin: a header arrived; `name` is the last
	 * path component only, `size` the length it declares or -1 for
	 * none (the file then keeps the last block's padding).
	 * file_write: the next bytes of it, in order, never past `size`.
	 * file_end: no more of this file; `complete` is false when the
	 * transfer died under it.
	 */
	bool	(*file_begin)(const char *name, long size, void *ctx);
	bool	(*file_write)(const uint8_t *bytes, size_t len, void *ctx);
	bool	(*file_end)(bool complete, void *ctx);

	/*
	 * Sending. Up to `len` bytes, from where the last call stopped;
	 * 0 at the end of the file, -1 if it can't be read.
	 */
	long	(*file_read)(uint8_t *buf, size_t len, void *ctx);

	void	*ctx;
};

/*
 * One transfer's state. About 1.1 KiB, nearly all of it the one frame
 * buffer; static in the caller. The fields under "for the caller" may
 * be read at any time (a progress line); the rest is the module's.
 */
struct ymodem {
	/* For the caller. */
	enum ymodem_status status;
	bool		sending;
	char		name[YMODEM_NAME_MAX + 1];	/* current file */
	long		size;		/* its length, -1 unknown */
	long		done;		/* bytes of it acknowledged */
	unsigned	files;		/* files finished this batch */
	const char	*error;		/* why FAILED; "" otherwise */
	/*
	 * There really is a YMODEM program at the other end: a header
	 * block arrived whole (receiving), or it asked with 'C'
	 * (sending). The app starts YMODEM and ZMODEM together and keeps
	 * whichever is being spoken to (lib/zmodem has the same flag).
	 */
	bool		engaged;

	/* The module's. */
	struct ymodem_io io;
	uint8_t		phase;		/* enum phase, ymodem.c */
	uint8_t		parse;		/* enum parse: where in a frame */
	uint8_t		expected;	/* block number wanted / being sent */
	uint8_t		retries;
	uint8_t		request;	/* rx: what to repeat on a timeout */
	uint8_t		cancels;	/* CANs in a row from the other end */
	bool		file_open;	/* rx: between file_begin and _end */
	uint32_t	deadline;	/* when ymodem_poll next acts */
	uint8_t		block_number, block_check;
	uint16_t	crc_received;
	size_t		block_len;	/* rx: data bytes this frame carries */
	size_t		filled;		/* rx: of them, got; tx: file bytes */
	/*
	 * rx: the data of the frame arriving, from [0]. tx: the whole
	 * frame last sent (kept for a resend), tx_sent of tx_len bytes
	 * of it taken by io.send so far. Receiving never sends a frame,
	 * so one buffer does for both.
	 */
	uint8_t		frame[YMODEM_FRAME_MAX];
	size_t		tx_len, tx_sent;
	/* Single control bytes (ACK, 'C', the cancel run) not yet sent. */
	uint8_t		out[24];
	size_t		out_len, out_sent;
};

/*
 * Start receiving a batch: asks the host for the first header at once.
 * `io` is copied. send, file_begin, file_write and file_end are needed.
 */
void	ymodem_receive_start(struct ymodem *ym, const struct ymodem_io *io,
	    uint32_t now_ms);

/*
 * Start sending one file, announced as `name` (cut to YMODEM_NAME_MAX)
 * and `size` bytes: waits for the host's 'C'. send and file_read are
 * needed. file_read must produce exactly `size` bytes; a receiver cuts
 * or keeps padding by the header's number, not by ours.
 */
void	ymodem_send_start(struct ymodem *ym, const struct ymodem_io *io,
	    const char *name, long size, uint32_t now_ms);

/* Bytes from the line. Ignored unless ACTIVE. */
void	ymodem_feed(struct ymodem *ym, const uint8_t *bytes, size_t len,
	    uint32_t now_ms);

/*
 * Timeouts, retries, and whatever io.send didn't take. Call every turn
 * of the main loop while ACTIVE; returns the status.
 */
enum ymodem_status ymodem_poll(struct ymodem *ym, uint32_t now_ms);

/*
 * Give up from this end (the user pressed Esc): the cancel sequence
 * goes out, an open file is ended incomplete, the status is FAILED.
 * Call ymodem_poll until ymodem_drained() so the CANs really leave.
 */
void	ymodem_cancel(struct ymodem *ym, const char *why);

/* True once nothing is waiting for io.send. */
bool	ymodem_drained(const struct ymodem *ym);

/* CRC-16/XMODEM (poly 0x1021, init 0, no reflection). For the tests. */
uint16_t ymodem_crc16(const uint8_t *bytes, size_t len);

#endif /* YMODEM_H */
