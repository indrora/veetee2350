/*
 * xfer_sd.c — YMODEM and ZMODEM transfers to and from the SD card
 * (xfer_sd.h).
 *
 * One transfer at a time, one file open at a time: a storage handle,
 * the two protocols' states (lib/ymodem about 1.1 KiB, lib/zmodem
 * about 3.5 KiB, static) and the line the app lent us. Core 0, main
 * loop only.
 *
 * --- which protocol ------------------------------------------------------
 *
 * Nobody is asked. Both machines are started and both listen until one
 * of them hears its own kind (its `engaged` flag); the other is then
 * dropped where it stands, without a word to the host. This works
 * because the two openings cannot be mistaken for each other:
 *
 *   Receiving, we say 'C' (YMODEM) and a ZRINIT header (ZMODEM). `sb`
 *   waits for a 'C' and ignores the header -- it is lowercase hex with
 *   one CAN in it, and a cancel needs two together. `sz` waits for the
 *   header and ignores the 'C'. What comes back is a YMODEM block 0 or
 *   a ZMODEM header, each with a CRC the other machine can't be fooled
 *   by.
 *
 *   Sending, YMODEM says nothing until asked ('C' from `rb`), and
 *   ZMODEM says ZRQINIT, which makes a waiting `rz` repeat its ZRINIT
 *   at once (and which `rb` counts as one bad block and asks again).
 *
 * Neither machine touches the file until it is engaged, so the one
 * handle is never shared.
 *
 * --- the card ------------------------------------------------------------
 *
 * Writes are not buffered here. YMODEM does not acknowledge a block
 * until file_write returns, so a slow write (a FAT cluster allocation:
 * tens of milliseconds) only delays the ACK. ZMODEM streams, and what
 * arrives during a write waits in the line's own buffers: on USB the
 * host is held off, on a UART with RTS/CTS likewise. A UART with no
 * flow control has only its receive ring, so there the sender is given
 * a window (XFER_WINDOW) and stops for our ZACK that often; if the ring
 * overflows anyway the CRC says so and ZRPOS gets the bytes again.
 * storage_close flushes at the end of each file.
 */
#include <stdio.h>
#include <string.h>

#include "storage.h"
#include "xfer_sd.h"
#include "ymodem.h"
#include "zmodem.h"

static_assert(YMODEM_NAME_MAX == ZMODEM_NAME_MAX);

/* Most line bytes taken per poll: keeps one turn of the main loop to a
 * couple of blocks, so the keyboard (Esc) and the watchdog get their
 * turn even on a line that never pauses. */
#define POLL_BYTES	2048
/*
 * ZMODEM receive on a line that can't hold the sender off: bytes it
 * may send before waiting for a ZACK. One subpacket, so at most 1 KiB
 * (plus escapes) is ever in flight while the card is busy.
 */
#define XFER_WINDOW	1024

static struct ymodem ymodem;
static struct zmodem zmodem;
static struct xfer_line line;
static int handle = -1;
/* Receiving: the folder the files go in, without a trailing slash
 * ("" for the root), so "dir/name" is always right. */
static char receive_dir[STORAGE_NAME_MAX + 1];
static bool active;
static bool sending;
/* Which machines are still in it. Both, until one is engaged. */
static bool ymodem_in, zmodem_in;
/* After the protocol has ended: the last bytes are still leaving, and
 * the line stays ours until they have. */
static bool finishing;

/*
 * A straight send (xfer_sd_send_raw): no machine at all, only the file
 * and how far through it the line has taken us. `raw` stays set after
 * the end so xfer_sd_describe can still say how it went.
 */
static bool raw;
static struct {
	char	name[YMODEM_NAME_MAX + 1];
	long	size, moved;
	uint8_t	chunk[256];	/* read from the card, not yet all sent */
	size_t	len, off;
	bool	done, failed, cancelled;
} straight;

/* The file callbacks: the same functions serve both protocols (their
 * io structs differ only by ZMODEM's seek). */
static size_t
io_send(const uint8_t *bytes, size_t len, void *ctx)
{
	(void)ctx;
	return line.write(bytes, len);
}

static bool
io_begin(const char *name, long size, void *ctx)
{
	char path[sizeof(receive_dir) + 1 + YMODEM_NAME_MAX];

	(void)size;
	(void)ctx;
	snprintf(path, sizeof(path), "%s/%s", receive_dir, name);
	handle = storage_open(path, STORAGE_CREATE);
	return handle >= 0;
}

static bool
io_write(const uint8_t *bytes, size_t len, void *ctx)
{
	(void)ctx;
	return storage_write(handle, bytes, len) == (long)len;
}

static bool
io_end(bool complete, void *ctx)
{
	bool closed = storage_close(handle);

	(void)complete;	/* a partial file is kept: it may be all there is */
	(void)ctx;
	handle = -1;
	return closed;
}

static long
io_read(uint8_t *buf, size_t len, void *ctx)
{
	(void)ctx;
	return storage_read(handle, buf, len);
}

static bool
io_seek(long pos, void *ctx)
{
	(void)ctx;
	return storage_seek(handle, pos);
}

static const struct ymodem_io ymodem_io = {
	.send = io_send,
	.file_begin = io_begin,
	.file_write = io_write,
	.file_end = io_end,
	.file_read = io_read,
};

static const struct zmodem_io zmodem_io = {
	.send = io_send,
	.file_begin = io_begin,
	.file_write = io_write,
	.file_end = io_end,
	.file_read = io_read,
	.file_seek = io_seek,
};

/*
 * What is already waiting on the line was meant for the terminal (the
 * echo of the `rz` the user just typed, a prompt): not protocol. Throw
 * it away so a stray 'C' or CAN in it can't start or stop anything.
 * Bounded, in case the host never stops talking.
 */
static void
drain_line(void)
{
	uint8_t discard[64];

	for (int i = 0; i < 64 && line.read(discard, sizeof(discard)) > 0; i++)
		;
}

static void
started(bool is_sending)
{
	active = true;
	raw = false;
	sending = is_sending;
	ymodem_in = zmodem_in = true;
	finishing = false;
}

bool
xfer_sd_receive(const struct xfer_line *with, const char *dir,
    uint32_t now_ms, char *error, size_t error_len)
{
	if (!storage_mount()) {
		snprintf(error, error_len, "%s", storage_error());
		return false;
	}
	if (strlen(dir) >= sizeof(receive_dir) || !storage_exists(dir)) {
		snprintf(error, error_len, "no such folder");
		return false;
	}
	snprintf(receive_dir, sizeof(receive_dir), "%s",
	    strcmp(dir, "/") == 0 ? "" : dir);
	line = *with;
	drain_line();
	zmodem_receive_start(&zmodem, &zmodem_io,
	    line.paced ? 0 : XFER_WINDOW, now_ms);
	ymodem_receive_start(&ymodem, &ymodem_io, now_ms);
	started(false);
	return true;
}

bool
xfer_sd_send(const struct xfer_line *with, const char *path,
    uint32_t now_ms, char *error, size_t error_len)
{
	const char *slash = strrchr(path, '/');
	const char *name = slash != nullptr ? slash + 1 : path;
	long size;

	if (!storage_mount() ||
	    (handle = storage_open(path, STORAGE_READ)) < 0) {
		snprintf(error, error_len, "%s", storage_error());
		return false;
	}
	size = storage_size(handle);
	if (size < 0) {
		snprintf(error, error_len, "%s", storage_error());
		(void)storage_close(handle);
		handle = -1;
		return false;
	}
	line = *with;
	drain_line();
	zmodem_send_start(&zmodem, &zmodem_io, name, size, now_ms);
	ymodem_send_start(&ymodem, &ymodem_io, name, size, now_ms);
	started(true);
	return true;
}

bool
xfer_sd_send_raw(const struct xfer_line *with, const char *path,
    char *error, size_t error_len)
{
	const char *slash = strrchr(path, '/');
	long size;

	if (!storage_mount() ||
	    (handle = storage_open(path, STORAGE_READ)) < 0) {
		snprintf(error, error_len, "%s", storage_error());
		return false;
	}
	size = storage_size(handle);
	line = *with;
	started(true);
	ymodem_in = zmodem_in = false;
	raw = true;
	memset(&straight, 0, sizeof(straight));
	snprintf(straight.name, sizeof(straight.name), "%.*s",
	    YMODEM_NAME_MAX, slash != nullptr ? slash + 1 : path);
	straight.size = size;
	return true;
}

/*
 * One turn of a straight send: as much of the file as the line will
 * take, up to POLL_BYTES so the main loop gets its turn. line.write
 * takes what fits and no more, which is all the pacing there is.
 */
static enum xfer_state
raw_poll(void)
{
	uint8_t discard[64];
	size_t sent = 0;

	/* Echo, a prompt, a complaint: not ours to show, and left unread
	 * it would all land on the screen at the end. */
	for (int i = 0; i < 8 && line.read(discard, sizeof(discard)) > 0; i++)
		;
	while (!straight.cancelled && sent < POLL_BYTES) {
		if (straight.off == straight.len) {
			long got = storage_read(handle, straight.chunk,
			    sizeof(straight.chunk));

			if (got <= 0) {
				straight.failed = got < 0;
				straight.done = got == 0;
				break;
			}
			straight.len = (size_t)got;
			straight.off = 0;
		}
		size_t took = line.write(straight.chunk + straight.off,
		    straight.len - straight.off);

		straight.off += took;
		straight.moved += (long)took;
		sent += took;
		if (straight.off < straight.len)
			break;	/* the line is full: next turn */
	}
	if (!straight.done && !straight.failed && !straight.cancelled)
		return XFER_RUNNING;
	(void)storage_close(handle);
	handle = -1;
	active = false;
	return XFER_FINISHED;
}

bool
xfer_sd_active(void)
{
	return active;
}

void
xfer_sd_cancel(void)
{
	if (!active)
		return;
	if (raw) {
		straight.cancelled = true;	/* nobody to tell */
		return;
	}
	/* One cancel run does for both: eight CANs stop either kind. */
	if (zmodem_in)
		zmodem_cancel(&zmodem, "cancelled");
	if (ymodem_in) {
		if (zmodem_in)
			ymodem_in = false;	/* silently: ZMODEM said it */
		else
			ymodem_cancel(&ymodem, "cancelled");
	}
}

/*
 * Hand line bytes to whoever is still in it, ZMODEM first, and settle
 * the protocol the moment one is engaged. Bytes after that point in
 * the same chunk were already offered to the winner only if it is
 * ZMODEM; if YMODEM wins, it gets the whole chunk, which is right: it
 * is YMODEM's.
 */
static void
feed(const uint8_t *bytes, size_t count, uint32_t now_ms)
{
	if (zmodem_in) {
		zmodem_feed(&zmodem, bytes, count, now_ms);
		if (zmodem.engaged)
			ymodem_in = false;
	}
	if (ymodem_in) {
		ymodem_feed(&ymodem, bytes, count, now_ms);
		if (ymodem.engaged)
			zmodem_in = false;
	}
}

enum xfer_state
xfer_sd_poll(uint32_t now_ms)
{
	uint8_t bytes[256];
	size_t taken = 0;
	bool running = false, drained = true;

	if (!active)
		return XFER_IDLE;
	if (raw)
		return raw_poll();
	while (!finishing && taken < POLL_BYTES) {
		size_t count = line.read(bytes, sizeof(bytes));

		if (count == 0)
			break;
		feed(bytes, count, now_ms);
		taken += count;
	}
	if (zmodem_in) {
		running |= zmodem_poll(&zmodem, now_ms) == ZMODEM_ACTIVE;
		drained &= zmodem_drained(&zmodem);
	}
	if (ymodem_in) {
		running |= ymodem_poll(&ymodem, now_ms) == YMODEM_ACTIVE;
		drained &= ymodem_drained(&ymodem);
	}
	if (running)
		return XFER_RUNNING;
	finishing = true;
	if (!drained)
		return XFER_RUNNING;	/* the last ACK, or the CANs */
	/* The file we were sending; a received one closed in io_end. */
	if (handle >= 0) {
		(void)storage_close(handle);
		handle = -1;
	}
	active = false;
	return XFER_FINISHED;
}

/* 999 -> "999", 12345 -> "12k", 3456789 -> "3.4M". */
static void
format_size(long bytes, char *out, size_t len)
{
	if (bytes < 1000)
		snprintf(out, len, "%ld", bytes);
	else if (bytes < 1'000'000)
		snprintf(out, len, "%ldk", bytes / 1000);
	else
		snprintf(out, len, "%ld.%ldM", bytes / 1'000'000,
		    bytes % 1'000'000 / 100'000);
}

void
xfer_sd_describe(char *out, size_t len)
{
	const char *verb = sending ? "Send" : "Receive";
	/* The protocol in use, or with both still in, ZMODEM's view:
	 * neither has anything to show yet. */
	bool z = zmodem_in;
	bool failed = z ? zmodem.status == ZMODEM_FAILED :
	    ymodem.status == YMODEM_FAILED;
	bool done = z ? zmodem.status == ZMODEM_DONE :
	    ymodem.status == YMODEM_DONE;
	const char *name = z ? zmodem.name : ymodem.name;
	const char *error = z ? zmodem.error : ymodem.error;
	long size = z ? zmodem.size : ymodem.size;
	long moved = z ? zmodem.done : ymodem.done;
	unsigned files = z ? zmodem.files : ymodem.files;
	bool undecided = zmodem_in && ymodem_in;
	char moved_text[12], size_text[12];

	if (raw) {
		format_size(straight.moved, moved_text, sizeof(moved_text));
		format_size(straight.size, size_text, sizeof(size_text));
		if (straight.cancelled || straight.failed)
			snprintf(out, len, "Send failed: %s at %s/%s",
			    straight.cancelled ? "cancelled" : "card error",
			    moved_text, size_text);
		else if (straight.done)
			snprintf(out, len, "Sent %.32s straight", straight.name);
		else
			snprintf(out, len, "Send %.24s %s/%s  raw",
			    straight.name, moved_text, size_text);
		return;
	}
	if (failed && undecided && !zmodem.engaged) {
		/* Nobody answered either of us. */
		snprintf(out, len, "%s failed: the host %s (run %s)", verb,
		    sending ? "never asked" : "sent nothing",
		    sending ? "rz or rb" : "sz or sb");
	} else if (failed) {
		snprintf(out, len, "%s failed: %s", verb, error);
	} else if (done) {
		if (sending)
			snprintf(out, len, "Sent %.32s", name);
		else if (files == 1)
			snprintf(out, len, "Received %.32s", name);
		else
			snprintf(out, len, "Received %u files", files);
	} else if (undecided || (!sending && name[0] == '\0')) {
		snprintf(out, len, "%s: waiting for the host (%s)  Esc: cancel",
		    verb, sending ? "rz or rb" : "sz or sb");
	} else {
		format_size(moved, moved_text, sizeof(moved_text));
		if (size >= 0) {
			format_size(size, size_text, sizeof(size_text));
			snprintf(out, len, "%s %.24s %s/%s  %s", verb, name,
			    moved_text, size_text, z ? "Z" : "Y");
		} else {
			snprintf(out, len, "%s %.24s %s  %s", verb, name,
			    moved_text, z ? "Z" : "Y");
		}
	}
}
