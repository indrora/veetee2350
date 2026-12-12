/*
 * zmodem.h — ZMODEM file transfer, both directions, as a state machine
 * with no hardware, no file system and no clock of its own.
 *
 * Layering: a pure module, the sibling of lib/ymodem (read its header
 * first: the same shape, the same reasons). The app (src/xfer_sd.c)
 * owns the line and the card and joins them through `struct zmodem_io`.
 *
 * The protocol is Chuck Forsberg's, "The ZMODEM Inter Application File
 * Transfer Protocol" (rev. 1988-10-14), "ZMODEM.DOC" below. What is
 * implemented, and what the host runs against it:
 *
 *   Receive  (host: `sz file...`, lrzsz)   any number of files; CRC-16
 *     and CRC-32 frames, whichever the sender picks; full streaming, or
 *     a window (the sender stops for a ZACK every so many bytes) for a
 *     line with no flow control. An error is answered with ZRPOS at
 *     the last good byte: nothing bad is ever written.
 *   Send     (host: `rz`)                  one file; CRC-32 when the
 *     receiver can, streaming or in the receiver's window, restarting
 *     from wherever a ZRPOS says.
 *
 * Not implemented: resuming a broken transfer (a file always starts at
 * 0 and replaces what was there), ZSINIT's attention string (read and
 * acknowledged, not used), ZCOMMAND (ignored: nobody runs commands on
 * a terminal), compression and encryption (nobody ever did), and
 * subpackets over 1024 bytes (`sz -8`; refused with a reason).
 *
 * Like lib/ymodem it never waits: bytes in through zmodem_feed, time
 * in through zmodem_poll, bytes out through io->send, which may take
 * fewer than offered. Times are milliseconds on a wrapping 32-bit
 * counter.
 */
#ifndef ZMODEM_H
#define ZMODEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ZMODEM_SUBPACKET_MAX	1024	/* data bytes; what lrzsz sends */
#define ZMODEM_NAME_MAX		64	/* as STORAGE_NAME_MAX; longer is cut */
/*
 * The outgoing buffer: a 32-bit binary header (4 + 9 bytes, the 9
 * doubled if all escaped), an empty closing subpacket, one data
 * subpacket with every byte escaped (2 x 1024), its end and CRC (2 +
 * 8) and a hex header (21). Under 2200; rounded up.
 */
#define ZMODEM_TX_MAX		2304

#define ZMODEM_TIMEOUT_MS	10000	/* for the answer to anything */
#define ZMODEM_START_TRIES	6	/* a minute for the host to turn up */
#define ZMODEM_RETRIES		10	/* per stall, receiving */
#define ZMODEM_REPOSITIONS	20	/* ZRPOSes honoured, sending */
#define ZMODEM_FIN_MS		1000	/* for the "OO" after ZFIN */

enum zmodem_status {
	ZMODEM_IDLE,
	ZMODEM_ACTIVE,
	ZMODEM_DONE,
	ZMODEM_FAILED,		/* see .error */
};

/* As struct ymodem_io (lib/ymodem/ymodem.h), plus a seek for sending:
 * a ZRPOS may ask for any earlier byte of the file again. */
struct zmodem_io {
	size_t	(*send)(const uint8_t *bytes, size_t len, void *ctx);
	bool	(*file_begin)(const char *name, long size, void *ctx);
	bool	(*file_write)(const uint8_t *bytes, size_t len, void *ctx);
	bool	(*file_end)(bool complete, void *ctx);
	long	(*file_read)(uint8_t *buf, size_t len, void *ctx);
	/* The next file_read starts at byte `pos`. */
	bool	(*file_seek)(long pos, void *ctx);
	void	*ctx;
};

/*
 * One transfer's state, about 3.5 KiB: a subpacket of data and the
 * outgoing buffer. Static in the caller. The fields under "for the
 * caller" may be read at any time.
 */
struct zmodem {
	/* For the caller. */
	enum zmodem_status status;
	bool		sending;
	char		name[ZMODEM_NAME_MAX + 1];
	long		size;		/* the file's length, -1 unknown */
	long		done;		/* bytes of it across so far */
	unsigned	files;		/* files finished */
	const char	*error;		/* why FAILED; "" otherwise */
	/*
	 * A valid ZMODEM header has arrived: there really is a ZMODEM
	 * program at the other end. (The app starts YMODEM and ZMODEM
	 * together and keeps whichever one this, or its YMODEM
	 * counterpart, says is being spoken to.)
	 */
	bool		engaged;
	/*
	 * Set before starting to do without CRC-32 frames: the receiver
	 * doesn't offer them, the sender doesn't use them. For the
	 * tests, so the 16-bit path is exercised; lrzsz always can.
	 */
	bool		crc16_only;

	/* The module's. */
	struct zmodem_io io;
	uint8_t		state;		/* enum state, zmodem.c */
	uint8_t		scan;		/* enum scan: where in the byte stream */
	uint8_t		retries;
	uint8_t		cancels;	/* CANs in a row */
	bool		escaped;	/* the last byte in was a ZDLE */
	bool		data_crc32;	/* rx: the frame arriving uses CRC-32 */
	bool		use_crc32;	/* tx: the receiver takes CRC-32 */
	bool		escape_all;	/* tx: it wants every control escaped */
	bool		in_frame;	/* tx: a ZDATA frame is open */
	bool		file_open;	/* rx: between file_begin and _end */
	bool		skipped;	/* tx: the receiver refused the file */
	bool		hex_half;	/* a hex header's high digit is held */
	uint8_t		hex_high;
	uint8_t		fin_seen;	/* rx: 'O's eaten after ZFIN */
	uint8_t		last_sent;	/* tx: for the CR-after-'@' escape */
	uint8_t		header[9];	/* type, 4 bytes, CRC (2 or 4) */
	uint8_t		header_got, header_need;
	uint8_t		data_end;	/* the ZCRCx that closed a subpacket */
	uint8_t		crc_bytes[4];
	uint8_t		crc_got;
	size_t		data_len;
	uint32_t	deadline;
	long		offset;		/* rx: bytes written; tx: bytes framed */
	long		read_pos;	/* tx: where file_read stands */
	unsigned	window;		/* bytes per ZACK; 0: stream */
	unsigned	window_left;
	uint8_t		data[ZMODEM_SUBPACKET_MAX];
	uint8_t		tx[ZMODEM_TX_MAX];
	size_t		tx_len, tx_sent;
};

/*
 * Start receiving: sends ZRINIT at once. `window` is how many bytes
 * the sender may send before it must stop for a ZACK; 0 lets it
 * stream, which wants a line that can hold the sender off while the
 * card is busy (USB, RTS/CTS). send, file_begin, file_write and
 * file_end are needed.
 */
void	zmodem_receive_start(struct zmodem *zm, const struct zmodem_io *io,
	    unsigned window, uint32_t now_ms);

/*
 * Start sending one file of `size` bytes as `name`: sends ZRQINIT,
 * which makes a waiting `rz` answer at once. send, file_read and
 * file_seek are needed.
 */
void	zmodem_send_start(struct zmodem *zm, const struct zmodem_io *io,
	    const char *name, long size, uint32_t now_ms);

void	zmodem_feed(struct zmodem *zm, const uint8_t *bytes, size_t len,
	    uint32_t now_ms);
enum zmodem_status zmodem_poll(struct zmodem *zm, uint32_t now_ms);
/* Give up from this end; poll until zmodem_drained(). */
void	zmodem_cancel(struct zmodem *zm, const char *why);
bool	zmodem_drained(const struct zmodem *zm);

/* CRC-16/XMODEM and CRC-32 (the zip one), continuing from `crc`:
 * start with 0 for both. For the tests. */
uint16_t zmodem_crc16(uint16_t crc, const uint8_t *bytes, size_t len);
uint32_t zmodem_crc32(uint32_t crc, const uint8_t *bytes, size_t len);

#endif /* ZMODEM_H */
