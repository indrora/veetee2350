/*
 * xfer_sd.h — file transfers between the host and the SD card
 * (app-private): Tools > Send file, Receive file.
 *
 * The protocols are lib/zmodem's and lib/ymodem's, and the host picks:
 * it runs lrzsz's `sz file...` or `sb file...` for us to receive, `rz`
 * or `rb` for us to send, and whichever of the two answers is the one
 * used (xfer_sd.c, "which protocol"). No setting. This is the glue:
 * the card's files on one side (lib/hal/storage.h), the communication
 * line on the other, through the two functions the app hands in --
 * the line is the app's (USB or a UART, src/app.c), not ours.
 *
 * Received files go to the folder the caller names (the user's pick;
 * /download to begin with) under the name the host gives, replacing a
 * file already called that. A transfer that dies leaves
 * what had arrived.
 *
 * While a transfer is active the line is its own: the app must not
 * feed the terminal from it, and must call xfer_sd_poll every turn of
 * the main loop. Blocking only for the card (a block's read or write),
 * like everything else that uses it.
 */
#ifndef XFER_SD_H
#define XFER_SD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define XFER_DOWNLOAD_DIR	"/download"	/* where Receive first offers */

/*
 * The line, as the app sees it. `write` returns how many bytes it
 * took; the rest are offered again later. `paced`: the line itself
 * holds the host off when we are slow to read (USB, or a UART with
 * RTS/CTS), so ZMODEM may stream; without it the sender is made to
 * stop for an acknowledgement every 1 KiB.
 */
struct xfer_line {
	size_t	(*read)(uint8_t *buf, size_t cap);
	size_t	(*write)(const uint8_t *buf, size_t len);
	bool	paced;
};

enum xfer_state {
	XFER_IDLE,	/* nothing happening */
	XFER_RUNNING,
	XFER_FINISHED,	/* just ended: xfer_sd_describe says how, once */
};

/*
 * Start receiving whatever the host sends, into the folder `dir`
 * ("/download", or "/" for the root), which must exist. False, with a
 * reason in `error`, if the card or the folder can't be had.
 */
bool	xfer_sd_receive(const struct xfer_line *line, const char *dir,
	    uint32_t now_ms, char *error, size_t error_len);

/* Start sending the card's file `path`. False with a reason if it
 * can't be opened. */
bool	xfer_sd_send(const struct xfer_line *line, const char *path,
	    uint32_t now_ms, char *error, size_t error_len);

/*
 * Start sending `path` straight: its bytes down the line as they are,
 * no protocol, no file name, nothing asked of the host (`cat > file`
 * with the tty made raw, or a device that just takes bytes). Nothing
 * checks that they arrive; what the host sends back meanwhile is thrown
 * away. Ends when the last byte has been handed to the line.
 */
bool	xfer_sd_send_raw(const struct xfer_line *line, const char *path,
	    char *error, size_t error_len);

bool	xfer_sd_active(void);

/*
 * Main loop: move bytes. Returns XFER_FINISHED exactly once, on the
 * turn the transfer ends (either way) and the line is the terminal's
 * again; XFER_IDLE after that.
 */
enum xfer_state xfer_sd_poll(uint32_t now_ms);

/* The user gives up (Esc): the host is told, the file is closed. The
 * end still comes through xfer_sd_poll. */
void	xfer_sd_cancel(void);

/*
 * For the status line. Running: "Receive foo.bin 12k/40k  Z" (Z or Y:
 * the protocol), "Send: waiting for the host (rz or rb)". After
 * XFER_FINISHED: the outcome, "Received 2 files", "Send failed:
 * cancelled".
 */
void	xfer_sd_describe(char *out, size_t len);

#endif /* XFER_SD_H */
