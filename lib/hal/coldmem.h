/*
 * coldmem.h -- the board's PSRAM, if it has any: the cold store.
 *
 * The RP2350 Pi Console has an 8 MB APS6404L on the flash's QSPI bus
 * (chip select XIP_CS1n); the Waveshare board has the footprint and no
 * chip. Mapped, it is ordinary memory at 0x11000000, but slow memory:
 * every access not in the XIP cache is a QSPI transfer, and while a
 * flash erase or program is running (flashcfg.c, ~45 ms) it cannot be
 * reached at all. Hence the rule (STYLE.md, section 6): NOTHING THE
 * SCANLINE PATH READS MAY LIVE HERE, nor anything an interrupt touches.
 * It is for what is big and not on screen: scrollback, Sixel pages,
 * fonts being previewed. What is to be drawn is copied to SRAM first.
 *
 * Its clock is sysclk divided, like the flash's, so it must be retimed
 * whenever sysclk changes (coldmem_retime; the video drivers call it
 * beside board_flash_timing). Between the clock change and that call
 * nothing may touch it. A flash write needs no retime: the SDK saves
 * and restores the CS1 setup around its own (proven on hw2, devlog 041).
 *
 * Implemented in src/coldmem_psram.cpp on arduino-pico's own PSRAM
 * support (detection, sizing, a TLSF heap): C++, so it lives there, as
 * storage.h's card does. Core 0, thread code only.
 */
#ifndef HAL_COLDMEM_H
#define HAL_COLDMEM_H

#include <stddef.h>
#include <stdint.h>

/* Bytes of PSRAM found at boot; 0: none (and every call below is a
 * harmless no). */
size_t	coldmem_size(void);
/* Bytes of it not allocated. */
size_t	coldmem_free(void);

/* As malloc and free, from the cold store. nullptr: none, or full. */
void	*coldmem_alloc(size_t bytes);
void	 coldmem_release(void *block);

/* Sysclk has just changed: set the PSRAM's clock divider for it. */
void	 coldmem_retime(void);

/*
 * Write a pattern over `bytes` of freshly allocated cold memory, read
 * it back, and free it. Returns the number of 32-bit words that came
 * back wrong (0: good), or SIZE_MAX if that much couldn't be had.
 * `micros`, if not null, gets how long it took. A bench check: about
 * a second for 4 MiB.
 */
size_t	coldmem_test(size_t bytes, uint32_t *micros);

#endif /* HAL_COLDMEM_H */
