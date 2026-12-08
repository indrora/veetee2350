/*
 * video.h — DVI scanout HAL (640x480p60, RGB565 scanlines).
 *
 * Layering: lowest level (STYLE.md §4). The renderer above us never sees
 * TMDS, PIO or DMA; it only fills one 640-pixel RGB565 line at a time.
 *
 * Model: video_init() hands core 1 over to TMDS encoding. The registered
 * scanline callback runs ON CORE 0, inside a top-priority interrupt, and
 * renders lines into a short ring a few lines ahead of the beam. It must
 * live in RAM (__not_in_flash_func), must not block, and must not take
 * locks that core 0 thread code can hold. Data it reads from thread code
 * on the same core can change between lines (but not mid-line).
 */
#ifndef HAL_VIDEO_H
#define HAL_VIDEO_H

#include <stdbool.h>
#include <stdint.h>

#include "video_modes.h"

/* Line buffers between core 0's rendering and core 1's encoding. */
#define VIDEO_RING_LINES	8

/*
 * True while nothing is rendering, so nothing reads the screen's grid:
 * the vertical blanking interval, about 1.2-1.7 ms a frame. The main loop
 * changes the grid only then (app.c, feed_line), so a frame shows one
 * moment of the screen, not the top of one and the bottom of the next
 * (devlog 031). It can end at any moment: change in small pieces and
 * check again between them.
 */
bool	video_in_gap(void);

/*
 * Fill `pixels` (video_width() RGB565 values, 4-byte aligned) for visible
 * line `line` (0..video_height()-1). Runs on core 0 in IRQ context; must
 * live in RAM (__not_in_flash_func) and must not block. Lines are always
 * requested in display order.
 */
typedef void (*video_scanline_fn)(uint16_t *pixels, unsigned line, void *ctx);

struct video_stats {
	uint32_t	frames;		  /* frames encoded since start */
	uint32_t	avg_encode_cycles;/* core 1, last frame */
	uint32_t	max_encode_cycles;
	uint32_t	avg_render_cycles;/* core 0 scanline callback, last frame */
	uint32_t	max_render_cycles;
	uint32_t	starved;	  /* lines the ring was empty (cumulative) */
	uint32_t	yields;		  /* render IRQ gave way to the main loop */
	/* Stats builds: the line rendered after the frame's longest pause
	 * (the blanking interval), and that pause in cycles. */
	uint32_t	gap_line;
	uint32_t	gap_cycles;
};

/*
 * Start output in `mode` (enum video_mode_id, see video_modes.h): set the
 * core voltage, flash timing and sysclk for the mode, bring up the PIO/DMA
 * serialisers and launch core 1. Never returns failure: if video can't
 * start the device is useless, so it panics (STYLE.md §7). Call once, from
 * core 0, at boot; changing mode means rebooting.
 */
void	video_init(unsigned mode, video_scanline_fn scanline, void *ctx);

/*
 * Draw with a different scanline callback from the next line on (the
 * boot splash swaps in and out this way, app.c). Core 0, thread code.
 */
void	video_set_scanline(video_scanline_fn scanline, void *ctx);

/* The running mode's active size, and sysclk cycles per line (budget). */
unsigned video_width(void);
unsigned video_height(void);
unsigned video_line_budget(void);

/* Snapshot of scanout statistics; safe to call from core 0 at any time. */
void	video_get_stats(struct video_stats *out);

/*
 * True once core 1 runs only from SRAM, so core 0 may make XIP flash
 * unavailable (BOOTSEL read, flash program/erase) without crashing it.
 * Core 0's own render IRQ must be masked for the duration; the picture
 * glitches if that exceeds ~250 us (the ring's slack).
 */
bool	video_flash_safe(void);

/* Can this driver send an interlaced timing (videomode.h)? One that
 * can't sends the first field's blanking and the whole picture. */
bool	video_can_interlace(void);

/* From the main loop, every pass: re-arms rendering after a yield. */
void	video_poll(void);

/*
 * Lower the renderer's interrupt from the top priority on core 0, for
 * something that must never be held off at all (the USB host's frame
 * timer, usbhost.h): the 8-line ring rides out its waits.
 */
void	video_set_priority(uint8_t priority);

#endif /* HAL_VIDEO_H */
