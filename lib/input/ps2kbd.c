/*
 * ps2kbd.c — PS/2 scan code set 2 to HID boot reports (see ps2kbd.h).
 *
 * The tables map set-2 make codes to HID keyboard usages (HID Usage
 * Tables, page 0x07). Sources cross-checked: the IBM PS/2 Technical
 * Reference's set-2 table, Adam Chapweske's "PS/2 keyboard interface"
 * notes, and Microsoft's "Keyboard Scan Code Specification" (2000),
 * whose appendix lists each key's set-2 code beside its HID usage --
 * that appendix is the authority when the others disagree.
 */
#include "ps2kbd.h"

#include <string.h>

/* HID modifier usages E0..E7 are bits 0..7 of the report's first byte. */
#define USAGE_FIRST_MODIFIER	0xe0
#define USAGE_LAST_MODIFIER	0xe7
#define USAGE_PAUSE		0x48

/* Set-2 make code -> usage, codes 0x00..0x83 without a prefix. */
static const uint8_t plain[0x84] = {
	[0x01] = 0x42,	/* F9 */
	[0x03] = 0x3e,	/* F5 */
	[0x04] = 0x3c,	/* F3 */
	[0x05] = 0x3a,	/* F1 */
	[0x06] = 0x3b,	/* F2 */
	[0x07] = 0x45,	/* F12 */
	[0x09] = 0x43,	/* F10 */
	[0x0a] = 0x41,	/* F8 */
	[0x0b] = 0x3f,	/* F6 */
	[0x0c] = 0x3d,	/* F4 */
	[0x0d] = 0x2b,	/* Tab */
	[0x0e] = 0x35,	/* ` ~ */
	[0x11] = 0xe2,	/* left Alt */
	[0x12] = 0xe1,	/* left Shift */
	[0x13] = 0x88,	/* International 2 (Katakana/Hiragana) */
	[0x14] = 0xe0,	/* left Ctrl */
	[0x15] = 0x14,	/* Q */
	[0x16] = 0x1e,	/* 1 */
	[0x1a] = 0x1d,	/* Z */
	[0x1b] = 0x16,	/* S */
	[0x1c] = 0x04,	/* A */
	[0x1d] = 0x1a,	/* W */
	[0x1e] = 0x1f,	/* 2 */
	[0x21] = 0x06,	/* C */
	[0x22] = 0x1b,	/* X */
	[0x23] = 0x07,	/* D */
	[0x24] = 0x08,	/* E */
	[0x25] = 0x21,	/* 4 */
	[0x26] = 0x20,	/* 3 */
	[0x29] = 0x2c,	/* Space */
	[0x2a] = 0x19,	/* V */
	[0x2b] = 0x09,	/* F */
	[0x2c] = 0x17,	/* T */
	[0x2d] = 0x15,	/* R */
	[0x2e] = 0x22,	/* 5 */
	[0x31] = 0x11,	/* N */
	[0x32] = 0x05,	/* B */
	[0x33] = 0x0b,	/* H */
	[0x34] = 0x0a,	/* G */
	[0x35] = 0x1c,	/* Y */
	[0x36] = 0x23,	/* 6 */
	[0x3a] = 0x10,	/* M */
	[0x3b] = 0x0d,	/* J */
	[0x3c] = 0x18,	/* U */
	[0x3d] = 0x24,	/* 7 */
	[0x3e] = 0x25,	/* 8 */
	[0x41] = 0x36,	/* , < */
	[0x42] = 0x0e,	/* K */
	[0x43] = 0x0c,	/* I */
	[0x44] = 0x12,	/* O */
	[0x45] = 0x27,	/* 0 */
	[0x46] = 0x26,	/* 9 */
	[0x49] = 0x37,	/* . > */
	[0x4a] = 0x38,	/* / ? */
	[0x4b] = 0x0f,	/* L */
	[0x4c] = 0x33,	/* ; : */
	[0x4d] = 0x13,	/* P */
	[0x4e] = 0x2d,	/* - _ */
	[0x51] = 0x87,	/* International 1 (Ro) */
	[0x52] = 0x34,	/* ' " */
	[0x54] = 0x2f,	/* [ { */
	[0x55] = 0x2e,	/* = + */
	[0x58] = 0x39,	/* Caps Lock */
	[0x59] = 0xe5,	/* right Shift */
	[0x5a] = 0x28,	/* Enter */
	[0x5b] = 0x30,	/* ] } */
	[0x5d] = 0x31,	/* \ | (ISO: the # ~ key, same position) */
	[0x61] = 0x64,	/* ISO \ | (left of Z) */
	[0x64] = 0x8a,	/* International 4 (Henkan) */
	[0x66] = 0x2a,	/* Backspace */
	[0x67] = 0x8b,	/* International 5 (Muhenkan) */
	[0x69] = 0x59,	/* keypad 1 End */
	[0x6a] = 0x89,	/* International 3 (Yen) */
	[0x6b] = 0x5c,	/* keypad 4 Left */
	[0x6c] = 0x5f,	/* keypad 7 Home */
	[0x70] = 0x62,	/* keypad 0 Ins */
	[0x71] = 0x63,	/* keypad . Del */
	[0x72] = 0x5a,	/* keypad 2 Down */
	[0x73] = 0x5d,	/* keypad 5 */
	[0x74] = 0x5e,	/* keypad 6 Right */
	[0x75] = 0x60,	/* keypad 8 Up */
	[0x76] = 0x29,	/* Escape */
	[0x77] = 0x53,	/* Num Lock */
	[0x78] = 0x44,	/* F11 */
	[0x79] = 0x57,	/* keypad + */
	[0x7a] = 0x5b,	/* keypad 3 PgDn */
	[0x7b] = 0x56,	/* keypad - */
	[0x7c] = 0x55,	/* keypad * */
	[0x7d] = 0x61,	/* keypad 9 PgUp */
	[0x7e] = 0x47,	/* Scroll Lock */
	[0x83] = 0x40,	/* F7: the one code above 0x7f */
};

/* After E0. 0x12 and 0x59 (fake shifts) stay 0, so they're dropped. */
static const uint8_t extended[0x80] = {
	[0x11] = 0xe6,	/* right Alt */
	[0x14] = 0xe4,	/* right Ctrl */
	[0x1f] = 0xe3,	/* left GUI */
	[0x27] = 0xe7,	/* right GUI */
	[0x2f] = 0x65,	/* Menu (Application) */
	[0x4a] = 0x54,	/* keypad / */
	[0x5a] = 0x58,	/* keypad Enter */
	[0x69] = 0x4d,	/* End */
	[0x6b] = 0x50,	/* Left */
	[0x6c] = 0x4a,	/* Home */
	[0x70] = 0x49,	/* Insert */
	[0x71] = 0x4c,	/* Delete */
	[0x72] = 0x51,	/* Down */
	[0x74] = 0x4f,	/* Right */
	[0x75] = 0x52,	/* Up */
	[0x7a] = 0x4e,	/* Page Down */
	[0x7c] = 0x46,	/* Print Screen */
	[0x7d] = 0x4b,	/* Page Up */
	[0x7e] = USAGE_PAUSE,	/* Ctrl+Break: Pause, as Ctrl is down */
};

uint8_t
ps2kbd_usage(uint8_t code, bool is_extended)
{
	if (is_extended)
		return code < sizeof(extended) ? extended[code] : 0;
	return code < sizeof(plain) ? plain[code] : 0;
}

void
ps2kbd_init(struct ps2kbd *kbd)
{
	memset(kbd, 0, sizeof(*kbd));
}

static void
make_report(const struct ps2kbd *kbd, uint8_t report[PS2KBD_REPORT])
{
	report[0] = kbd->modifiers;
	report[1] = 0;
	memcpy(report + 2, kbd->held, PS2KBD_KEYS);
}

/*
 * Press or release `usage`. True if that changed anything: a typematic
 * repeat of a key already down doesn't. A seventh key is dropped -- a
 * boot report has room for six -- and its release then finds nothing.
 */
static bool
set_key(struct ps2kbd *kbd, uint8_t usage, bool down)
{
	if (usage >= USAGE_FIRST_MODIFIER && usage <= USAGE_LAST_MODIFIER) {
		uint8_t bit = (uint8_t)(1u << (usage - USAGE_FIRST_MODIFIER));
		uint8_t before = kbd->modifiers;
		kbd->modifiers = down ? kbd->modifiers | bit :
		    kbd->modifiers & (uint8_t)~bit;
		return kbd->modifiers != before;
	}

	int free_slot = -1;
	for (int i = 0; i < PS2KBD_KEYS; i++) {
		if (kbd->held[i] == usage) {
			if (down)
				return false;		/* typematic */
			/* Close the gap: reports list keys oldest first. */
			memmove(kbd->held + i, kbd->held + i + 1,
			    (size_t)(PS2KBD_KEYS - 1 - i));
			kbd->held[PS2KBD_KEYS - 1] = 0;
			return true;
		}
		if (kbd->held[i] == 0 && free_slot < 0)
			free_slot = i;
	}
	if (!down || free_slot < 0)
		return false;
	kbd->held[free_slot] = usage;
	return true;
}

bool
ps2kbd_byte(struct ps2kbd *kbd, uint8_t byte, uint8_t report[PS2KBD_REPORT])
{
	/* Pause's 8-byte make: pressed at E1, released at its last byte. */
	if (kbd->pause_left > 0) {
		if (--kbd->pause_left > 0 || !set_key(kbd, USAGE_PAUSE, false))
			return false;
		make_report(kbd, report);
		return true;
	}

	switch (byte) {
	case 0xe0:
		kbd->extended = true;
		return false;
	case 0xf0:
		kbd->release = true;
		return false;
	case 0xe1:
		kbd->extended = kbd->release = false;
		kbd->pause_left = 7;
		if (!set_key(kbd, USAGE_PAUSE, true))
			return false;
		make_report(kbd, report);
		return true;
	case 0x00:	/* overrun: anything half-read is gone */
	case 0xff:
	case 0xaa:	/* self-test passed */
	case 0xfa:	/* ack */
	case 0xee:	/* echo */
	case 0xfe:	/* resend */
	case 0xfc:	/* self-test failed */
	case 0xfd:
		kbd->extended = kbd->release = false;
		return false;
	default:
		break;
	}

	bool down = !kbd->release;
	uint8_t usage = ps2kbd_usage(byte, kbd->extended);
	kbd->extended = kbd->release = false;
	if (usage == 0 || !set_key(kbd, usage, down))
		return false;
	make_report(kbd, report);
	return true;
}
