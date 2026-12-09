/*
 * comms.c — SET-UP's Communications page: the line.
 *
 * Port chooses among USB and the board's UARTs, described by the strings
 * the app gave (setup_set_ports); one the board lacks is stepped over.
 * Speed, bits, parity and flow control only mean anything on a UART.
 * Nothing here touches a port: the app applies `work` when it is saved.
 *
 * Layering: private to lib/setup; one of the pages setup.c lists.
 */
#include "comms.h"

#include <stdio.h>

static const struct setup_line lines[] = {
	{ITEM_LINE_PORT, "Port"},
	{ITEM_BAUD, "Speed (baud)"},
	{ITEM_DATA_BITS, "Data bits"},
	{ITEM_PARITY, "Parity"},
	{ITEM_STOP_BITS, "Stop bits"},
	{ITEM_FLOW, "Flow control"},
};

static void
format(const struct setup *setup, unsigned item, char *out, size_t len)
{
	const struct settings *work = &setup->work;

	switch (item) {
	case ITEM_LINE_PORT:
		snprintf(out, len, "%s", work->line_port < LINE_PORT_COUNT &&
		    setup->ports[work->line_port] != nullptr ?
		    setup->ports[work->line_port] :
		    "(not on this board: USB is used)");
		break;
	case ITEM_BAUD:
		snprintf(out, len, "%lu", (unsigned long)settings_bauds[
		    work->line_baud % SETTINGS_BAUDS]);
		break;
	case ITEM_DATA_BITS:
		snprintf(out, len, "%u", work->line_data_bits);
		break;
	case ITEM_PARITY: {
		static const char *const names[PARITY_COUNT] = {
			"none", "even", "odd",
		};
		snprintf(out, len, "%s", names[work->line_parity %
		    PARITY_COUNT]);
		break;
	}
	case ITEM_STOP_BITS:
		snprintf(out, len, "%u", work->line_stop_bits);
		break;
	case ITEM_FLOW:
		snprintf(out, len, "%s", work->line_flow == FLOW_RTS_CTS ?
		    "RTS/CTS" : "none");	/* which pins: the port's text */
		break;
	default:
		out[0] = '\0';
		break;
	}
}

static void
change(struct setup *setup, unsigned item, int step)
{
	struct settings *work = &setup->work;

	switch (item) {
	case ITEM_LINE_PORT:
		/* To the next port this board has; USB always is one. */
		do {
			work->line_port = (uint8_t)setup_cycle(work->line_port,
			    LINE_PORT_COUNT, step);
		} while (setup->ports[work->line_port] == nullptr);
		break;
	case ITEM_BAUD:
		work->line_baud = (uint8_t)setup_cycle(work->line_baud,
		    SETTINGS_BAUDS, step);
		break;
	case ITEM_DATA_BITS:	/* 5 to 8 */
		work->line_data_bits = (uint8_t)(5 + setup_cycle(
		    (unsigned)(work->line_data_bits - 5) % 4, 4, step));
		break;
	case ITEM_PARITY:
		work->line_parity = (uint8_t)setup_cycle(work->line_parity,
		    PARITY_COUNT, step);
		break;
	case ITEM_STOP_BITS:
		work->line_stop_bits = work->line_stop_bits == 1 ? 2 : 1;
		break;
	case ITEM_FLOW:
		work->line_flow = (uint8_t)setup_cycle(work->line_flow,
		    FLOW_COUNT, step);
		break;
	default:
		break;
	}
}

const struct setup_page_def setup_comms_page = {
	.title = "Communications",
	.note = "Applies when saved.  Speed, bits, parity, flow: UART only.",
	.count = sizeof(lines) / sizeof(lines[0]),
	.lines = lines,
	.format = format,
	.change = change,
};
