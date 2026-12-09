/*
 * resolution.h — SET-UP's Resolution page: every video mode there is to
 * choose, and of each what choosing it means. Opened with Enter on the
 * Display page's Resolution line, not from the directory. Private to
 * lib/setup.
 */
#ifndef SETUP_PAGE_RESOLUTION_H
#define SETUP_PAGE_RESOLUTION_H

#include "common.h"

extern const struct setup_page_def setup_resolution_page;

/*
 * Video mode `id`'s timing in a line or two, for whoever is arguing
 * with a monitor. The Display page shows it under its settings as well,
 * which is why it is here and not static. It wraps into TIMING_ROWS
 * rows at most on the narrowest SET-UP (64 columns).
 */
#define TIMING_ROWS	3

void	setup_format_timing(unsigned id, char *out, size_t size);

#endif /* SETUP_PAGE_RESOLUTION_H */
