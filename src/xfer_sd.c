/*
 * xfer_sd.c — YMODEM transfers to and from the SD card (xfer_sd.h).
 *
 * One transfer at a time, one file open at a time: a storage handle,
 * the lib/ymodem state (about 1.1 KiB, static) and the line the app
 * lent us. Core 0, main loop only.
 *
 * Why the card writes are not buffered here: a YMODEM block is not
 * acknowledged until file_write returns, and the sender sends nothing
 * until it is. So a slow write (a FAT cluster allocation: tens of
 * milliseconds) simply delays the ACK; there is nothing to overrun.
 * storage_close flushes at the end of each file.
 */
#include <stdio.h>
#include <string.h>

#include "storage.h"
#include "xfer_sd.h"
#include "ymodem.h"

/* Most line bytes taken per poll: keeps one turn of the main loop to a
 * block or so, so the keyboard (Esc) and the watchdog get their turn
 * even on a line that never pauses. */
#define POLL_BYTES	2048

static struct ymodem ymodem;
static struct xfer_line line;
static int handle = -1;
static bool active;
/* After the protocol has ended: the last control bytes are still
 * leaving, and the line stays ours until they have. */
static bool finishing;

static size_t
io_send(const uint8_t *bytes, size_t len, void *ctx)
{
	(void)ctx;
	return line.write(bytes, len);
}

static bool
io_begin(const char *name, long size, void *ctx)
{
	char path[sizeof(XFER_DOWNLOAD_DIR) + 1 + YMODEM_NAME_MAX];

	(void)size;
	(void)ctx;
	snprintf(path, sizeof(path), "%s/%s", XFER_DOWNLOAD_DIR, name);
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

static const struct ymodem_io io = {
	.send = io_send,
	.file_begin = io_begin,
	.file_write = io_write,
	.file_end = io_end,
	.file_read = io_read,
};

/*
 * What is already waiting on the line was meant for the terminal (the
 * echo of the `rb` the user just typed, a prompt): not protocol. Throw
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

bool
xfer_sd_receive(const struct xfer_line *with, uint32_t now_ms, char *error,
    size_t error_len)
{
	if (!storage_mount() || !storage_mkdir(XFER_DOWNLOAD_DIR)) {
		snprintf(error, error_len, "%s", storage_mount() ?
		    "can't create " XFER_DOWNLOAD_DIR : storage_error());
		return false;
	}
	line = *with;
	drain_line();
	ymodem_receive_start(&ymodem, &io, now_ms);
	active = true;
	finishing = false;
	return true;
}

bool
xfer_sd_send(const struct xfer_line *with, const char *path,
    uint32_t now_ms, char *error, size_t error_len)
{
	const char *name = strrchr(path, '/');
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
	ymodem_send_start(&ymodem, &io, name != nullptr ? name + 1 : path,
	    size, now_ms);
	active = true;
	finishing = false;
	return true;
}

bool
xfer_sd_active(void)
{
	return active;
}

void
xfer_sd_cancel(void)
{
	if (active)
		ymodem_cancel(&ymodem, "cancelled");
}

enum xfer_state
xfer_sd_poll(uint32_t now_ms)
{
	uint8_t bytes[256];
	size_t taken = 0;

	if (!active)
		return XFER_IDLE;
	while (!finishing && taken < POLL_BYTES) {
		size_t count = line.read(bytes, sizeof(bytes));

		if (count == 0)
			break;
		ymodem_feed(&ymodem, bytes, count, now_ms);
		taken += count;
		if (ymodem.status != YMODEM_ACTIVE)
			break;
	}
	if (ymodem_poll(&ymodem, now_ms) == YMODEM_ACTIVE)
		return XFER_RUNNING;
	finishing = true;
	if (!ymodem_drained(&ymodem))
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
	const char *verb = ymodem.sending ? "Send" : "Receive";
	char done[12], size[12];

	if (ymodem.status == YMODEM_FAILED) {
		snprintf(out, len, "%s failed: %s", verb, ymodem.error);
	} else if (ymodem.status == YMODEM_DONE) {
		if (ymodem.sending)
			snprintf(out, len, "Sent %.32s", ymodem.name);
		else if (ymodem.files == 1)
			snprintf(out, len, "Received %.32s", ymodem.name);
		else
			snprintf(out, len, "Received %u files", ymodem.files);
	} else if (ymodem.name[0] == '\0' ||
	    (ymodem.sending && ymodem.done == 0)) {
		snprintf(out, len, "%s: waiting for the host (%s)  Esc: cancel",
		    verb, ymodem.sending ? "rb" : "sb file");
	} else {
		format_size(ymodem.done, done, sizeof(done));
		if (ymodem.size >= 0) {
			format_size(ymodem.size, size, sizeof(size));
			snprintf(out, len, "%s %.24s %s/%s", verb, ymodem.name,
			    done, size);
		} else {
			snprintf(out, len, "%s %.24s %s", verb, ymodem.name,
			    done);
		}
	}
}
