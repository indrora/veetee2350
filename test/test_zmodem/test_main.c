/*
 * zmodem: the checks and headers against known values (lrzsz's own
 * ZRINIT among them), the receiver against a session built by hand,
 * and the sender against the receiver over a simulated line that can
 * damage, drop and dribble bytes.
 */
#include <stdio.h>
#include <string.h>

#include <unity.h>

#include "zmodem.h"

/* One end of the line: what it has sent, and the file it holds. */
struct end {
	struct zmodem zm;
	uint8_t	sent[16384];
	size_t	sent_len;
	size_t	send_limit;	/* most io.send takes per call; 0 = all */
	uint8_t	file[20000];
	size_t	file_len, file_pos;
	char	name[ZMODEM_NAME_MAX + 1];
	long	declared;
	int	begun, ended, completed, seeks;
};

static struct end rx, tx;

static size_t
io_send(const uint8_t *bytes, size_t len, void *ctx)
{
	struct end *end = ctx;

	if (end->send_limit != 0 && len > end->send_limit)
		len = end->send_limit;
	TEST_ASSERT_TRUE(end->sent_len + len <= sizeof(end->sent));
	memcpy(end->sent + end->sent_len, bytes, len);
	end->sent_len += len;
	return len;
}

static bool
io_begin(const char *name, long size, void *ctx)
{
	struct end *end = ctx;

	snprintf(end->name, sizeof(end->name), "%s", name);
	end->declared = size;
	end->file_len = 0;
	end->begun++;
	return true;
}

static bool
io_write(const uint8_t *bytes, size_t len, void *ctx)
{
	struct end *end = ctx;

	TEST_ASSERT_TRUE(end->file_len + len <= sizeof(end->file));
	memcpy(end->file + end->file_len, bytes, len);
	end->file_len += len;
	return true;
}

static bool
io_end(bool complete, void *ctx)
{
	struct end *end = ctx;

	end->ended++;
	if (complete)
		end->completed++;
	return true;
}

static long
io_read(uint8_t *buf, size_t len, void *ctx)
{
	struct end *end = ctx;
	size_t left = end->file_len - end->file_pos;

	if (len > 300)		/* short reads: the sender must keep asking */
		len = 300;
	if (len > left)
		len = left;
	memcpy(buf, end->file + end->file_pos, len);
	end->file_pos += len;
	return (long)len;
}

static bool
io_seek(long pos, void *ctx)
{
	struct end *end = ctx;

	end->file_pos = (size_t)pos;
	end->seeks++;
	return true;
}

static struct zmodem_io
io_for(struct end *end)
{
	return (struct zmodem_io){
		.send = io_send, .file_begin = io_begin, .file_write = io_write,
		.file_end = io_end, .file_read = io_read, .file_seek = io_seek,
		.ctx = end,
	};
}

void
setUp(void)
{
	memset(&rx, 0, sizeof(rx));
	memset(&tx, 0, sizeof(tx));
}

void
tearDown(void)
{
}

/* What an end has sent since the last call, NUL-terminated. */
static const char *
said(struct end *end)
{
	static char text[256];
	size_t len = end->sent_len < sizeof(text) - 1 ? end->sent_len :
	    sizeof(text) - 1;

	memcpy(text, end->sent, len);
	text[len] = '\0';
	end->sent_len = 0;
	return text;
}

static void
test_checks(void)
{
	static const uint8_t digits[] = "123456789";
	static const uint8_t rinit[] = {1, 0, 0, 0, 0x23};

	TEST_ASSERT_EQUAL_HEX16(0x31c3, zmodem_crc16(0, digits, 9));
	TEST_ASSERT_EQUAL_HEX32(0xcbf43926, zmodem_crc32(0, digits, 9));
	/* In two pieces is the same as in one. */
	TEST_ASSERT_EQUAL_HEX32(0xcbf43926,
	    zmodem_crc32(zmodem_crc32(0, digits, 4), digits + 4, 5));
	/* The check in the ZRINIT every lrzsz `rz` opens with. */
	TEST_ASSERT_EQUAL_HEX16(0xbe50, zmodem_crc16(0, rinit, 5));
}

static void
test_receiver_opens_like_lrzsz(void)
{
	struct zmodem_io io = io_for(&rx);

	/* Streaming, CRC-32: byte for byte what `rz` sends first. */
	zmodem_receive_start(&rx.zm, &io, 0, 0);
	TEST_ASSERT_EQUAL_STRING("**\x18" "B0100000023be50\r\x8a\x11",
	    said(&rx));
	/* Nothing heard: the same again after the timeout. */
	(void)zmodem_poll(&rx.zm, ZMODEM_TIMEOUT_MS);
	TEST_ASSERT_EQUAL_STRING("**\x18" "B0100000023be50\r\x8a\x11",
	    said(&rx));
	TEST_ASSERT_FALSE(rx.zm.engaged);
}

static void
test_receiver_gives_up(void)
{
	struct zmodem_io io = io_for(&rx);
	uint32_t now = 0;

	zmodem_receive_start(&rx.zm, &io, 0, 0);
	for (int i = 0; i < ZMODEM_START_TRIES; i++) {
		now += ZMODEM_TIMEOUT_MS;
		TEST_ASSERT_EQUAL(ZMODEM_ACTIVE, zmodem_poll(&rx.zm, now));
	}
	now += ZMODEM_TIMEOUT_MS;
	TEST_ASSERT_EQUAL(ZMODEM_FAILED, zmodem_poll(&rx.zm, now));
	TEST_ASSERT_NOT_NULL(strstr(rx.zm.error, "sz"));
}

/* Hand-built pieces of a session, CRC-16, the way an old sz would. */
static size_t
hex_header(uint8_t *out, uint8_t type, uint32_t pos)
{
	uint8_t packed[5] = {type, (uint8_t)pos, (uint8_t)(pos >> 8),
	    (uint8_t)(pos >> 16), (uint8_t)(pos >> 24)};
	uint16_t crc = zmodem_crc16(0, packed, 5);

	return (size_t)sprintf((char *)out,
	    "**\x18" "B%02x%02x%02x%02x%02x%04x\r\n", packed[0], packed[1],
	    packed[2], packed[3], packed[4], crc);
}

static size_t
put_escaped(uint8_t *out, uint8_t byte)
{
	if (byte == 0x18 || (byte & 0x7f) == 0x10 || (byte & 0x7f) == 0x11 ||
	    (byte & 0x7f) == 0x13) {
		out[0] = 0x18;
		out[1] = byte ^ 0x40;
		return 2;
	}
	out[0] = byte;
	return 1;
}

static size_t
bin16_header(uint8_t *out, uint8_t type, uint32_t pos)
{
	uint8_t packed[7] = {type, (uint8_t)pos, (uint8_t)(pos >> 8),
	    (uint8_t)(pos >> 16), (uint8_t)(pos >> 24)};
	uint16_t crc = zmodem_crc16(0, packed, 5);
	size_t len = 3;

	packed[5] = (uint8_t)(crc >> 8);
	packed[6] = (uint8_t)crc;
	memcpy(out, "*\x18" "A", 3);
	for (size_t i = 0; i < sizeof(packed); i++)
		len += put_escaped(out + len, packed[i]);
	return len;
}

static size_t
data16(uint8_t *out, const uint8_t *data, size_t data_len, uint8_t end)
{
	uint16_t crc = zmodem_crc16(zmodem_crc16(0, data, data_len), &end, 1);
	size_t len = 0;

	for (size_t i = 0; i < data_len; i++)
		len += put_escaped(out + len, data[i]);
	out[len++] = 0x18;
	out[len++] = end;
	len += put_escaped(out + len, (uint8_t)(crc >> 8));
	len += put_escaped(out + len, (uint8_t)crc);
	return len;
}

static void
test_receive_by_hand(void)
{
	static const uint8_t info[] = "dir/hello.txt\0" "40 0 100644 0 1 40";
	struct zmodem_io io = io_for(&rx);
	uint8_t wire[512], body[40];
	size_t len;

	zmodem_receive_start(&rx.zm, &io, 0, 0);
	(void)said(&rx);

	len = hex_header(wire, 0, 0);			/* ZRQINIT */
	zmodem_feed(&rx.zm, wire, len, 1);
	TEST_ASSERT_TRUE(rx.zm.engaged);
	TEST_ASSERT_EQUAL_STRING("**\x18" "B0100000023be50\r\x8a\x11",
	    said(&rx));

	len = bin16_header(wire, 4, 0);			/* ZFILE */
	len += data16(wire + len, info, sizeof(info), 'k');
	zmodem_feed(&rx.zm, wire, len, 2);
	TEST_ASSERT_EQUAL_STRING("hello.txt", rx.name);
	TEST_ASSERT_EQUAL(40, rx.declared);
	/* ZRPOS 0 */
	TEST_ASSERT_EQUAL_STRING("**\x18" "B0900000000a87c\r\x8a\x11",
	    said(&rx));
	/* The same ZFILE again (lrzsz does, once per ZRINIT it sees):
	 * the file is not begun twice, only ZRPOS repeated. */
	zmodem_feed(&rx.zm, wire, len, 2);
	TEST_ASSERT_EQUAL(1, rx.begun);
	TEST_ASSERT_EQUAL(0, rx.ended);
	TEST_ASSERT_EQUAL_STRING("**\x18" "B0900000000a87c\r\x8a\x11",
	    said(&rx));

	/* Bytes that need escaping are in there on purpose. */
	for (size_t i = 0; i < sizeof(body); i++)
		body[i] = (uint8_t)(i + 0x08);
	len = bin16_header(wire, 10, 0);		/* ZDATA 0 */
	len += data16(wire + len, body, 16, 'i');	/* streaming */
	len += data16(wire + len, body + 16, 16, 'j');	/* ZACK wanted */
	len += data16(wire + len, body + 32, 8, 'h');	/* frame ends */
	len += hex_header(wire + len, 11, 40);		/* ZEOF 40 */
	zmodem_feed(&rx.zm, wire, len, 3);
	TEST_ASSERT_EQUAL(40, rx.file_len);
	TEST_ASSERT_EQUAL_MEMORY(body, rx.file, 40);
	TEST_ASSERT_EQUAL(1, rx.completed);
	/* The ZACK for the ZCRCQ (no XON after a ZACK), then ZRINIT. */
	TEST_ASSERT_EQUAL_STRING_LEN("**\x18" "B0320000000", rx.sent, 14);
	TEST_ASSERT_NOT_NULL(strstr(said(&rx), "**\x18" "B0100000023be50"));

	len = hex_header(wire, 8, 0);			/* ZFIN */
	zmodem_feed(&rx.zm, wire, len, 4);
	TEST_ASSERT_EQUAL_STRING("**\x18" "B0800000000022d\r\x8a", said(&rx));
	TEST_ASSERT_EQUAL(ZMODEM_ACTIVE, rx.zm.status);
	zmodem_feed(&rx.zm, (const uint8_t *)"OO", 2, 5);
	TEST_ASSERT_EQUAL(ZMODEM_DONE, rx.zm.status);
	TEST_ASSERT_EQUAL(1, rx.zm.files);
}

static void
test_receive_bad_data_repositions(void)
{
	static const uint8_t info[] = "a.bin\0" "32";
	struct zmodem_io io = io_for(&rx);
	uint8_t wire[512], body[32];
	size_t len, damaged;

	zmodem_receive_start(&rx.zm, &io, 0, 0);
	len = bin16_header(wire, 4, 0);
	len += data16(wire + len, info, sizeof(info), 'k');
	zmodem_feed(&rx.zm, wire, len, 1);
	(void)said(&rx);

	memset(body, 'x', sizeof(body));
	len = bin16_header(wire, 10, 0);
	len += data16(wire + len, body, 16, 'i');
	damaged = len + 3;
	len += data16(wire + len, body + 16, 16, 'h');
	wire[damaged] ^= 0x20;
	zmodem_feed(&rx.zm, wire, len, 2);
	/* The good half is kept; ZRPOS 16 asks for the rest. */
	TEST_ASSERT_EQUAL(16, rx.file_len);
	TEST_ASSERT_EQUAL_STRING_LEN("**\x18" "B0910000000", said(&rx), 14);

	/* A ZEOF for the whole file is early: ignored, not believed. */
	len = hex_header(wire, 11, 32);
	zmodem_feed(&rx.zm, wire, len, 3);
	TEST_ASSERT_EQUAL(0, rx.completed);

	len = bin16_header(wire, 10, 16);
	len += data16(wire + len, body + 16, 16, 'h');
	len += hex_header(wire + len, 11, 32);
	zmodem_feed(&rx.zm, wire, len, 4);
	TEST_ASSERT_EQUAL(32, rx.file_len);
	TEST_ASSERT_EQUAL(1, rx.completed);
}

static void
test_five_cans(void)
{
	static const uint8_t cans[] = {0x18, 0x18, 0x18, 0x18, 'x', 0x18,
	    0x18, 0x18, 0x18, 0x18};
	struct zmodem_io io = io_for(&rx);

	zmodem_receive_start(&rx.zm, &io, 0, 0);
	(void)said(&rx);
	zmodem_feed(&rx.zm, cans, 5, 1);	/* four, then something else */
	TEST_ASSERT_EQUAL(ZMODEM_ACTIVE, rx.zm.status);
	zmodem_feed(&rx.zm, cans + 5, 5, 2);
	TEST_ASSERT_EQUAL(ZMODEM_FAILED, rx.zm.status);
	TEST_ASSERT_EQUAL(0, rx.sent_len);	/* nothing said back */
}

static void
test_user_cancel(void)
{
	struct zmodem_io io = io_for(&rx);

	zmodem_receive_start(&rx.zm, &io, 0, 0);
	(void)said(&rx);
	zmodem_cancel(&rx.zm, "cancelled");
	(void)zmodem_poll(&rx.zm, 1);
	TEST_ASSERT_EQUAL(ZMODEM_FAILED, rx.zm.status);
	TEST_ASSERT_EQUAL_STRING(
	    "\x18\x18\x18\x18\x18\x18\x18\x18\b\b\b\b\b\b\b\b", said(&rx));
}

/*
 * Move bytes between the two ends until both stop, a millisecond a
 * step. `damage_at`: flip a bit in the sender's Nth byte (once);
 * `drop_at`: lose its Nth byte (once); -1 for neither.
 */
static void
run_loopback(long damage_at, long drop_at)
{
	static uint8_t moved[sizeof(tx.sent)];
	uint32_t now = 0;
	long count = 0;

	for (int step = 0; step < 400'000; step++) {
		now += 1;
		if (tx.sent_len > 0) {
			size_t kept = 0;

			for (size_t i = 0; i < tx.sent_len; i++, count++) {
				if (count == drop_at)
					continue;
				moved[kept] = tx.sent[i];
				if (count == damage_at)
					moved[kept] ^= 0x04;
				kept++;
			}
			tx.sent_len = 0;
			zmodem_feed(&rx.zm, moved, kept, now);
		}
		if (rx.sent_len > 0) {
			size_t len = rx.sent_len;

			memcpy(moved, rx.sent, len);
			rx.sent_len = 0;
			zmodem_feed(&tx.zm, moved, len, now);
		}
		(void)zmodem_poll(&rx.zm, now);
		(void)zmodem_poll(&tx.zm, now);
		if (rx.zm.status != ZMODEM_ACTIVE &&
		    tx.zm.status != ZMODEM_ACTIVE && tx.sent_len == 0 &&
		    rx.sent_len == 0)
			break;
	}
}

static void
start_loopback(size_t file_len, unsigned window, bool crc16)
{
	struct zmodem_io rx_io = io_for(&rx), tx_io = io_for(&tx);

	/* Every byte value, control characters and all. */
	for (size_t i = 0; i < file_len; i++)
		tx.file[i] = (uint8_t)(i * 7 + (i >> 8));
	tx.file_len = file_len;
	rx.zm.crc16_only = crc16;
	zmodem_send_start(&tx.zm, &tx_io, "blob.bin", (long)file_len, 0);
	zmodem_receive_start(&rx.zm, &rx_io, window, 0);
}

static void
check_loopback(size_t file_len)
{
	TEST_ASSERT_EQUAL_STRING("", tx.zm.error);
	TEST_ASSERT_EQUAL_STRING("", rx.zm.error);
	TEST_ASSERT_EQUAL(ZMODEM_DONE, tx.zm.status);
	TEST_ASSERT_EQUAL(ZMODEM_DONE, rx.zm.status);
	TEST_ASSERT_EQUAL_STRING("blob.bin", rx.name);
	TEST_ASSERT_EQUAL((long)file_len, rx.declared);
	TEST_ASSERT_EQUAL(file_len, rx.file_len);
	if (file_len > 0)
		TEST_ASSERT_EQUAL_MEMORY(tx.file, rx.file, file_len);
	TEST_ASSERT_EQUAL(1, rx.completed);
	TEST_ASSERT_EQUAL(1, tx.zm.files);
}

static void
test_loopback_sizes(void)
{
	static const size_t sizes[] = {0, 1, 1023, 1024, 1025, 5000, 20000};

	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		setUp();
		start_loopback(sizes[i], 0, false);
		run_loopback(-1, -1);
		check_loopback(sizes[i]);
		TEST_ASSERT_TRUE(tx.zm.use_crc32);
	}
}

static void
test_loopback_crc16(void)
{
	start_loopback(5000, 0, true);
	run_loopback(-1, -1);
	check_loopback(5000);
	TEST_ASSERT_FALSE(tx.zm.use_crc32);
}

static void
test_loopback_window(void)
{
	/* A ZACK every 1024, then every 2500 (not a subpacket multiple),
	 * then every 300 (under one). */
	static const unsigned windows[] = {1024, 2500, 300};

	for (size_t i = 0; i < sizeof(windows) / sizeof(windows[0]); i++) {
		setUp();
		start_loopback(9000, windows[i], false);
		run_loopback(-1, -1);
		check_loopback(9000);
	}
}

static void
test_loopback_dribble(void)
{
	start_loopback(6000, 0, false);
	tx.send_limit = 7;
	rx.send_limit = 3;
	run_loopback(-1, -1);
	check_loopback(6000);
}

static void
test_loopback_errors(void)
{
	/*
	 * A damaged and (fresh run) a lost byte, at places that land in
	 * the ZFILE frame (60), in the first data subpacket (400), and
	 * deep in the stream (7000): each must end with the file whole.
	 */
	static const long places[] = {60, 400, 7000};

	for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		setUp();
		start_loopback(12000, 0, false);
		run_loopback(places[i], -1);
		check_loopback(12000);

		setUp();
		start_loopback(12000, 0, false);
		run_loopback(-1, places[i]);
		check_loopback(12000);

		setUp();
		start_loopback(12000, 2048, true);
		run_loopback(places[i], -1);
		check_loopback(12000);
	}
	/* The deep one made the sender go back. */
	TEST_ASSERT_TRUE(tx.seeks > 0);
}

static void
test_send_no_host(void)
{
	struct zmodem_io io = io_for(&tx);
	uint32_t now = 0;

	zmodem_send_start(&tx.zm, &io, "x", 0, 0);
	TEST_ASSERT_EQUAL_STRING("**\x18" "B00000000000000\r\x8a\x11",
	    said(&tx));
	for (int i = 0; i <= ZMODEM_START_TRIES; i++) {
		now += ZMODEM_TIMEOUT_MS;
		(void)zmodem_poll(&tx.zm, now);
	}
	TEST_ASSERT_EQUAL(ZMODEM_FAILED, tx.zm.status);
	TEST_ASSERT_NOT_NULL(strstr(tx.zm.error, "rz"));
}

static void
test_send_skipped(void)
{
	struct zmodem_io io = io_for(&tx);
	uint8_t wire[64];
	size_t len;

	tx.file_len = 10;
	zmodem_send_start(&tx.zm, &io, "x", 10, 0);
	len = hex_header(wire, 1, 0x23000000);		/* ZRINIT */
	zmodem_feed(&tx.zm, wire, len, 1);
	len = hex_header(wire, 5, 0);			/* ZSKIP */
	zmodem_feed(&tx.zm, wire, len, 2);
	len = hex_header(wire, 8, 0);			/* ZFIN */
	zmodem_feed(&tx.zm, wire, len, 3);
	TEST_ASSERT_EQUAL(ZMODEM_FAILED, tx.zm.status);
	TEST_ASSERT_NOT_NULL(strstr(tx.zm.error, "refused"));
	TEST_ASSERT_EQUAL(0, tx.file_pos);	/* never read */
}

int
main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_checks);
	RUN_TEST(test_receiver_opens_like_lrzsz);
	RUN_TEST(test_receiver_gives_up);
	RUN_TEST(test_receive_by_hand);
	RUN_TEST(test_receive_bad_data_repositions);
	RUN_TEST(test_five_cans);
	RUN_TEST(test_user_cancel);
	RUN_TEST(test_loopback_sizes);
	RUN_TEST(test_loopback_crc16);
	RUN_TEST(test_loopback_window);
	RUN_TEST(test_loopback_dribble);
	RUN_TEST(test_loopback_errors);
	RUN_TEST(test_send_no_host);
	RUN_TEST(test_send_skipped);
	return UNITY_END();
}
