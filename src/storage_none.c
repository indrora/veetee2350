/*
 * storage_none.c — lib/hal/storage.h for a build with no card at all.
 *
 * The "NDB" variants (env:pizero-ndb, env:console-ndb; -DVEETEE_NO_STORAGE)
 * leave the SD driver out: only what is built into the firmware -- its
 * fonts, its colour schemes -- can be used. This file takes the place of
 * storage_sd.cpp there, the way a board's driver file is swapped whole
 * (STYLE.md, "Boards"): the card's users (card.c, screenshot.c,
 * printer_sd.c, capture_sd.c, replay_sd.c) are compiled as ever and
 * simply find that every call fails, exactly as with an empty slot. None
 * of them needs an #ifdef.
 *
 * What an empty slot can't say is "and it never will": storage_present()
 * is that, for the app to leave the card's tools out of its menus
 * instead of offering things that can only fail.
 *
 * Nothing here touches SPI1 or the card's pins, which stay as reset
 * leaves them.
 */
#ifdef VEETEE_NO_STORAGE

#include "storage.h"

static const char no_storage[] = "no card support in this build";

bool
storage_present(void)
{
	return false;
}

bool
storage_mount(void)
{
	return false;
}

void
storage_unmount(void)
{
}

bool
storage_info(struct storage_info *info)
{
	*info = (struct storage_info){0};
	return false;
}

const char *
storage_error(void)
{
	return no_storage;
}

int
storage_open([[maybe_unused]] const char *path,
    [[maybe_unused]] enum storage_mode mode)
{
	return -1;
}

long
storage_read([[maybe_unused]] int handle, [[maybe_unused]] void *buf,
    [[maybe_unused]] size_t len)
{
	return -1;
}

long
storage_write([[maybe_unused]] int handle, [[maybe_unused]] const void *buf,
    [[maybe_unused]] size_t len)
{
	return -1;
}

long
storage_size([[maybe_unused]] int handle)
{
	return -1;
}

bool
storage_seek([[maybe_unused]] int handle, [[maybe_unused]] long pos)
{
	return false;
}

bool
storage_close([[maybe_unused]] int handle)
{
	return false;
}

bool
storage_exists([[maybe_unused]] const char *path)
{
	return false;
}

bool
storage_mkdir([[maybe_unused]] const char *path)
{
	return false;
}

bool
storage_remove([[maybe_unused]] const char *path)
{
	return false;
}

bool
storage_rename([[maybe_unused]] const char *from,
    [[maybe_unused]] const char *to)
{
	return false;
}

bool
storage_list([[maybe_unused]] const char *dir, [[maybe_unused]] size_t peek,
    [[maybe_unused]] storage_entry_fn entry, [[maybe_unused]] void *ctx)
{
	return false;
}

#endif /* VEETEE_NO_STORAGE */
