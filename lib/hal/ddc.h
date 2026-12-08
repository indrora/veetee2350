/*
 * ddc.h — reading the monitor's EDID ROM over the DVI/HDMI socket's DDC
 * lines.
 *
 * DDC is I2C at 100 kHz with the ROM at address 0x50: write a byte
 * offset, read bytes back. The pins and the I2C block are the board's
 * (machine.ddc); a board without them wired answers false to
 * everything. What the bytes mean is lib/edid's business, not ours.
 *
 * Only blocks 0 and 1 (the base block and one extension) can be read:
 * further blocks need the "segment pointer" at address 0x30 first, which
 * no monitor this firmware can drive has needed. ddc_read_block refuses
 * them.
 *
 * Blocking, about 12 ms a block, bounded by time-outs (a monitor that is
 * off, unplugged or holding the bus low costs ~70 ms and returns false).
 * Call it from the main loop on core 0, never from an interrupt.
 *
 * Layering: hal.
 */
#ifndef HAL_DDC_H
#define HAL_DDC_H

#include <stdbool.h>
#include <stdint.h>

#define DDC_BLOCK_SIZE	128

/* Read block `index` (0 or 1) of the EDID. False: nothing believable. */
bool	ddc_read_block(unsigned index, uint8_t out[DDC_BLOCK_SIZE]);

#endif /* HAL_DDC_H */
