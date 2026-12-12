/*
 * storage.h — the microSD card, as a small C file API.
 *
 * Wiring (Waveshare RP2350-PiZero TF slot, used in SPI mode on SPI1):
 *
 *   GP30  SDIO_CLK / SPI SCK      GP40  SDIO_D0 / SPI MISO (RX)
 *   GP31  SDIO_CMD / SPI MOSI     GP43  SDIO_D3 / SPI CS (plain GPIO)
 *
 * (GP41/42, DAT1/DAT2, are idle in SPI mode.) SPI rather than 4-bit SDIO
 * keeps the card off the PIO blocks (pio0 is the DVI output; the others
 * are wanted for a USB host port) and independent of the per-mode
 * sysclk. There is no card-detect switch -- DAT3 doubles as CS -- so "no
 * card" is simply a failed mount.
 *
 * Implemented in src/storage_sd.cpp on arduino-pico's bundled SD library
 * (SdFat 2.x: FAT12/16/32 and exFAT), which is C++. Everything here is
 * blocking and runs on core 0 in the main loop; the renderer's interrupt
 * keeps the picture going meanwhile. Never call from an interrupt.
 *
 * Paths are absolute ("/fonts/x.psf"). Handles are small integers; a
 * few files can be open at once.
 */
#ifndef HAL_STORAGE_H
#define HAL_STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STORAGE_MAX_OPEN	3
#define STORAGE_NAME_MAX	64	/* longest file name we pass around */

enum storage_mode {
	STORAGE_READ,		/* existing file, from the start */
	STORAGE_CREATE,		/* create or truncate, write */
	STORAGE_APPEND,		/* create or append, write */
};

struct storage_info {
	bool		mounted;
	uint8_t		fat_type;	/* 12, 16, 32, or 64 for exFAT */
	uint64_t	bytes;		/* volume size */
};

/*
 * Whether this build has a card driver at all. False only in the "NDB"
 * variants (-DVEETEE_NO_STORAGE, src/storage_none.c), where every call
 * below fails as it would with an empty slot. For menus: a tool that
 * can never work shouldn't be offered. Constant for the life of the
 * firmware.
 */
bool	storage_present(void);

/*
 * Mount the card if it isn't already (cheap when it is). Returns false
 * with no card, an unreadable card, or no FAT/exFAT volume; see
 * storage_error(). After a card is pulled, calls fail and the next
 * storage_mount() probes again.
 */
bool	storage_mount(void);
void	storage_unmount(void);
bool	storage_info(struct storage_info *info);
/* Human-readable reason for the last failure ("no card", ...). */
const char *storage_error(void);

/* Open `path`; returns a handle >= 0, or -1 (see storage_error()). */
int	storage_open(const char *path, enum storage_mode mode);
/* Bytes moved, 0 at end of file, -1 on error. */
long	storage_read(int handle, void *buf, size_t len);
long	storage_write(int handle, const void *buf, size_t len);
long	storage_size(int handle);
/* The next read starts at byte `pos` (files open for reading). */
bool	storage_seek(int handle, long pos);
/* Flushes; false if the data may not have reached the card. */
bool	storage_close(int handle);

bool	storage_exists(const char *path);
bool	storage_mkdir(const char *path);	/* true if it exists after */
/*
 * Delete a file, or a folder that is empty. There is no undo and no
 * recursion: a folder with anything in it is refused. So is everything
 * while any file is open (a capture, the printer's file, a transfer):
 * the driver doesn't know which path a handle is on, and taking a file
 * out from under its writer corrupts the card. False with
 * storage_error() saying which.
 */
bool	storage_remove(const char *path);
/*
 * Rename a file or folder; both are whole paths, so a different folder
 * in `to` moves it (the folder must exist; nothing is created on the
 * way, and nothing already called `to` is replaced). Refused, like
 * storage_remove, while any file is open.
 */
bool	storage_rename(const char *from, const char *to);

/*
 * Call `entry` for each file and directory in `dir` (not recursive, in
 * directory order). `entry` returns false to stop early. Returns false
 * if `dir` can't be read.
 *
 * With `peek` > 0, each file's first `peek` bytes (fewer if it's
 * shorter) are passed as `head`/`head_len`, read through the directory
 * iterator's own open file. That matters: opening files by name one by
 * one searches the directory from the top each time, which for a few
 * hundred files on SPI took longer than the 8 s watchdog.
 */
#define STORAGE_PEEK_MAX	64

typedef bool (*storage_entry_fn)(const char *name, uint32_t size,
    bool is_dir, const uint8_t *head, size_t head_len, void *ctx);
bool	storage_list(const char *dir, size_t peek, storage_entry_fn entry,
	    void *ctx);

#endif /* HAL_STORAGE_H */
