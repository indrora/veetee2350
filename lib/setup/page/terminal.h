/*
 * terminal.h — SET-UP's Terminal page: emulation level and what follows
 * from it, the modes a terminal has, and the answerback. Private to
 * lib/setup.
 */
#ifndef SETUP_PAGE_TERMINAL_H
#define SETUP_PAGE_TERMINAL_H

#include "common.h"

extern const struct setup_page_def setup_terminal_page;

/*
 * A key while the answerback is being typed (setup->editing, set by
 * Enter on its line). Every key comes here until Enter or Esc ends it:
 * setup_key asks before anything else, so S and F4 are letters and
 * nothing more. Redraws.
 */
enum setup_action setup_terminal_edit_key(struct setup *setup,
	    const struct key_event *key);

#endif /* SETUP_PAGE_TERMINAL_H */
