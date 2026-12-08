/*
 * coldmem_psram.cpp -- lib/hal/coldmem.h on arduino-pico's PSRAM support.
 *
 * The core does the hard part before main: with RP2350_PSRAM_CS defined
 * (the board's variant), cores/rp2040/psram.cpp reads the chip's ID,
 * sizes it, sets up QMI's second chip select and keeps a heap in it
 * behind pmalloc(). This file is the C face of that, and the one place
 * that knows the macro: a board without PSRAM has no such macro, the
 * core has no such functions, and every call here says "none".
 * (An #ifdef on the core's own macro, not on a board: STYLE.md's "never
 * an #ifdef for a board" is about ours.)
 */
#include <Arduino.h>

extern "C" {
#include "coldmem.h"
}

#ifdef RP2350_PSRAM_CS
#include "psram.h"
#endif

extern "C" size_t
coldmem_size(void)
{
	return (size_t)rp2040.getPSRAMSize();
}

extern "C" size_t
coldmem_free(void)
{
	return (size_t)(rp2040.getTotalPSRAMHeap() - rp2040.getUsedPSRAMHeap());
}

extern "C" void *
coldmem_alloc(size_t bytes)
{
	return pmalloc(bytes);		/* nullptr without PSRAM */
}

extern "C" void
coldmem_release(void *block)
{
	free(block);			/* the core's free knows whose it is */
}

extern "C" void
coldmem_retime(void)
{
#ifdef RP2350_PSRAM_CS
	if (rp2040.getPSRAMSize() == 0)
		return;
	psram_reinit_timing();
	/*
	 * As the core does after its own retime (main.cpp): the datasheet
	 * wants an access before the new timing counts. Read-modify-write
	 * twice, so whatever is there is left as it was.
	 */
	extern uint8_t __psram_start__;
	volatile uint8_t *first = &__psram_start__;
	*first ^= 0xff;
	*first ^= 0xff;
	__asm volatile ("" ::: "memory");
#endif
}

/*
 * The pattern: each word holds its own index, scrambled (so a stuck
 * address line or data line shows, and so does reading back the wrong
 * word), xor a seed that differs from run to run (so memory that simply
 * kept the last run's pattern doesn't pass).
 */
static inline uint32_t
pattern(uint32_t index, uint32_t seed)
{
	return (index * 2654435761u) ^ seed;
}

extern "C" size_t
coldmem_test(size_t bytes, uint32_t *micros)
{
	static uint32_t runs;
	uint32_t seed = 0xc01dc0deu + 0x9e3779b9u * ++runs;
	size_t words = bytes / sizeof(uint32_t);
	uint32_t start = micros != nullptr ? time_us_32() : 0;
	volatile uint32_t *block = (volatile uint32_t *)pmalloc(bytes);
	size_t bad = 0;

	if (block == nullptr)
		return SIZE_MAX;
	for (size_t i = 0; i < words; i++)
		block[i] = pattern((uint32_t)i, seed);
	for (size_t i = 0; i < words; i++)
		bad += block[i] != pattern((uint32_t)i, seed);
	free((void *)block);
	if (micros != nullptr)
		*micros = time_us_32() - start;
	return bad;
}
