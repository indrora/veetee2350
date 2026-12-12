/*
 * ymodem: the receiver against frames built by hand from YMODEM.DOC,
 * and the sender against the receiver over a simulated line that can
 * damage, drop and dribble bytes.
 */
#include <stdio.h>
#include <string.h>

#include <unity.h>

#include "ymodem.h"

enum { SOH = 0x01, STX = 0x02, EOT = 0x04, ACK = 0x06, NAK = 0x15, CAN = 0x18 };

/* One end of the line: what it has sent, and the file it holds. */
struct end {
	struct ymodem ym;
	uint8_t	sent[8192];	/* bytes given to io.send, not yet moved */
	size_t	sent_len;
	size_t	send_limit;	/* most io.send takes per call; 0 = all */
	uint8_t	file[6000];	/* tx: source; rx: what arrived */
	size_t	file_len, file_pos;
	char	name[YMODEM_NAME_MAX + 1];
	long	declared;
	int	begun, ended, completed;
	bool	refuse_write;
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

	if (end->refuse_write)
		return false;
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

	/* Short reads on purpose: the sender must keep asking. */
	if (len > 300)
		len = 300;
	if (len > left)
		len = left;
	memcpy(buf, end->file + end->file_pos, len);
	end->file_pos += len;
	return (long)len;
}

static struct ymodem_io
io_for(struct end *end)
{
	return (struct ymodem_io){
		.send = io_send, .file_begin = io_begin, .file_write = io_write,
		.file_end = io_end, .file_read = io_read, .ctx = end,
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

/* Append a frame to `out`; returns its length. */
static size_t
make_frame(uint8_t *out, uint8_t number, const uint8_t *data, size_t len)
{
	uint16_t crc = ymodem_crc16(data, len);

	out[0] = len == YMODEM_BLOCK_SMALL ? SOH : STX;
	out[1] = number;
	out[2] = (uint8_t)~number;
	memcpy(out + 3, data, len);
	out[3 + len] = (uint8_t)(crc >> 8);
	out[3 + len + 1] = (uint8_t)crc;
	return 3 + len + 2;
}

static size_t
make_header(uint8_t *out, const char *name, const char *size)
{
	uint8_t data[YMODEM_BLOCK_SMALL] = {0};

	if (name != nullptr) {
		memcpy(data, name, strlen(name));
		if (size != nullptr)
			memcpy(data + strlen(name) + 1, size, strlen(size));
	}
	return make_frame(out, 0, data, sizeof(data));
}

/* What the receiver has said since the last call, as a string. */
static const char *
rx_said(void)
{
	static char text[64];
	size_t at = 0;

	for (size_t i = 0; i < rx.sent_len && at < sizeof(text) - 1; i++)
		text[at++] = rx.sent[i] == ACK ? 'A' : rx.sent[i] == NAK ? 'N' :
		    rx.sent[i] == CAN ? 'X' : rx.sent[i] == 'C' ? 'C' :
		    rx.sent[i] == 0x08 ? 'b' : '?';
	text[at] = '\0';
	rx.sent_len = 0;
	return text;
}

static void
start_receiver(void)
{
	struct ymodem_io io = io_for(&rx);

	ymodem_receive_start(&rx.ym, &io, 0);
}

static void
test_crc(void)
{
	/* The catalogued check value of CRC-16/XMODEM. */
	TEST_ASSERT_EQUAL_HEX16(0x31c3,
	    ymodem_crc16((const uint8_t *)"123456789", 9));
}

static void
test_receive_by_hand(void)
{
	uint8_t frame[YMODEM_FRAME_MAX], data[YMODEM_BLOCK_LARGE];
	size_t len;

	start_receiver();
	TEST_ASSERT_EQUAL_STRING("C", rx_said());

	/* A path: only its last component is kept. */
	len = make_header(frame, "../some/dir/hello.txt", "1100 0 100644");
	ymodem_feed(&rx.ym, frame, len, 10);
	TEST_ASSERT_EQUAL_STRING("AC", rx_said());
	TEST_ASSERT_EQUAL_STRING("hello.txt", rx.name);
	TEST_ASSERT_EQUAL(1100, rx.declared);

	for (size_t i = 0; i < sizeof(data); i++)
		data[i] = (uint8_t)(i * 7);
	len = make_frame(frame, 1, data, YMODEM_BLOCK_LARGE);
	ymodem_feed(&rx.ym, frame, len, 20);
	TEST_ASSERT_EQUAL_STRING("A", rx_said());

	/* The last block, 128 bytes: 76 of file, the rest padding. */
	memset(data, 0x1a, YMODEM_BLOCK_SMALL);
	memset(data, 'z', 76);
	len = make_frame(frame, 2, data, YMODEM_BLOCK_SMALL);
	ymodem_feed(&rx.ym, frame, len, 30);
	TEST_ASSERT_EQUAL_STRING("A", rx_said());
	TEST_ASSERT_EQUAL(1100, rx.file_len);	/* cut to the header's */
	TEST_ASSERT_EQUAL_UINT8('z', rx.file[1099]);

	frame[0] = EOT;
	ymodem_feed(&rx.ym, frame, 1, 40);
	TEST_ASSERT_EQUAL_STRING("AC", rx_said());
	TEST_ASSERT_EQUAL(1, rx.completed);

	len = make_header(frame, nullptr, nullptr);
	ymodem_feed(&rx.ym, frame, len, 50);
	TEST_ASSERT_EQUAL_STRING("A", rx_said());
	TEST_ASSERT_EQUAL(YMODEM_DONE, rx.ym.status);
	TEST_ASSERT_EQUAL(1, rx.ym.files);
}

static void
test_receive_bad_crc_and_duplicate(void)
{
	uint8_t frame[YMODEM_FRAME_MAX], data[YMODEM_BLOCK_SMALL];
	size_t len;

	start_receiver();
	(void)rx_said();
	len = make_header(frame, "a.bin", nullptr);	/* no length */
	ymodem_feed(&rx.ym, frame, len, 0);
	TEST_ASSERT_EQUAL_STRING("AC", rx_said());
	TEST_ASSERT_EQUAL(-1, rx.declared);

	/* Damaged: nothing until the line has been quiet, then 'C'
	 * (still the first block), and nothing is written. */
	memset(data, 'q', sizeof(data));
	len = make_frame(frame, 1, data, sizeof(data));
	frame[10] ^= 0x40;
	ymodem_feed(&rx.ym, frame, len, 100);
	TEST_ASSERT_EQUAL_STRING("", rx_said());
	(void)ymodem_poll(&rx.ym, 100 + YMODEM_PURGE_MS - 1);
	TEST_ASSERT_EQUAL_STRING("", rx_said());
	(void)ymodem_poll(&rx.ym, 100 + YMODEM_PURGE_MS);
	TEST_ASSERT_EQUAL_STRING("C", rx_said());
	TEST_ASSERT_EQUAL(0, rx.file_len);

	frame[10] ^= 0x40;
	ymodem_feed(&rx.ym, frame, len, 1000);
	TEST_ASSERT_EQUAL_STRING("A", rx_said());
	/* The same block again (the ACK was lost): ACK, not written. */
	ymodem_feed(&rx.ym, frame, len, 1100);
	TEST_ASSERT_EQUAL_STRING("A", rx_said());
	TEST_ASSERT_EQUAL(YMODEM_BLOCK_SMALL, rx.file_len);

	/* A block from the future is fatal. */
	len = make_frame(frame, 5, data, sizeof(data));
	ymodem_feed(&rx.ym, frame, len, 1200);
	TEST_ASSERT_EQUAL(YMODEM_FAILED, rx.ym.status);
	TEST_ASSERT_EQUAL_STRING("XXXXXXXXbbbbbbbb", rx_said());
	TEST_ASSERT_EQUAL(1, rx.ended);
	TEST_ASSERT_EQUAL(0, rx.completed);
}

static void
test_receive_timeouts(void)
{
	uint32_t now = 0;

	start_receiver();
	(void)rx_said();
	/* A 'C' every interval, then it gives up and says so. */
	for (int i = 0; i < YMODEM_START_TRIES; i++) {
		now += YMODEM_START_INTERVAL_MS;
		(void)ymodem_poll(&rx.ym, now);
		TEST_ASSERT_EQUAL_STRING("C", rx_said());
		TEST_ASSERT_EQUAL(YMODEM_ACTIVE, rx.ym.status);
	}
	now += YMODEM_START_INTERVAL_MS;
	TEST_ASSERT_EQUAL(YMODEM_FAILED, ymodem_poll(&rx.ym, now));
	TEST_ASSERT_NOT_NULL(strstr(rx.ym.error, "sb"));
}

static void
test_receive_cancel_and_noise(void)
{
	static const uint8_t noise[] = "$ sb file\r\nSending...";
	static const uint8_t cans[] = {CAN, 'x', CAN, CAN};

	start_receiver();
	(void)rx_said();
	ymodem_feed(&rx.ym, noise, sizeof(noise) - 1, 5);
	TEST_ASSERT_EQUAL(YMODEM_ACTIVE, rx.ym.status);
	/* One CAN, then something else: not a cancel. Two in a row: is. */
	ymodem_feed(&rx.ym, cans, 2, 6);
	TEST_ASSERT_EQUAL(YMODEM_ACTIVE, rx.ym.status);
	ymodem_feed(&rx.ym, cans + 2, 2, 7);
	TEST_ASSERT_EQUAL(YMODEM_FAILED, rx.ym.status);
	TEST_ASSERT_EQUAL_STRING("", rx_said());	/* no CANs back */
}

static void
test_receive_write_failure(void)
{
	uint8_t frame[YMODEM_FRAME_MAX], data[YMODEM_BLOCK_SMALL] = {1};
	size_t len;

	start_receiver();
	len = make_header(frame, "full.bin", "128");
	ymodem_feed(&rx.ym, frame, len, 0);
	(void)rx_said();
	rx.refuse_write = true;
	len = make_frame(frame, 1, data, sizeof(data));
	ymodem_feed(&rx.ym, frame, len, 1);
	TEST_ASSERT_EQUAL(YMODEM_FAILED, rx.ym.status);
	TEST_ASSERT_EQUAL_STRING("XXXXXXXXbbbbbbbb", rx_said());
}

/*
 * Move bytes between the two ends until both stop, a millisecond a
 * step. `damage_at`: flip a bit in the sender's Nth byte (once);
 * `drop_ack`: lose the receiver's Nth byte (once); -1 for neither.
 */
static void
run_loopback(long damage_at, long drop_ack)
{
	uint32_t now = 0;
	long tx_count = 0, rx_count = 0;

	for (int step = 0; step < 200'000; step++) {
		now += 1;
		if (tx.sent_len > 0) {
			for (size_t i = 0; i < tx.sent_len; i++)
				if (tx_count++ == damage_at)
					tx.sent[i] ^= 0x01;
			size_t len = tx.sent_len;
			tx.sent_len = 0;
			ymodem_feed(&rx.ym, tx.sent, len, now);
		}
		if (rx.sent_len > 0) {
			size_t kept = 0;
			for (size_t i = 0; i < rx.sent_len; i++)
				if (rx_count++ != drop_ack)
					rx.sent[kept++] = rx.sent[i];
			rx.sent_len = 0;
			ymodem_feed(&tx.ym, rx.sent, kept, now);
		}
		(void)ymodem_poll(&rx.ym, now);
		(void)ymodem_poll(&tx.ym, now);
		if (rx.ym.status != YMODEM_ACTIVE &&
		    tx.ym.status != YMODEM_ACTIVE && tx.sent_len == 0 &&
		    rx.sent_len == 0)
			break;
	}
}

static void
start_loopback(size_t file_len, size_t send_limit)
{
	struct ymodem_io rx_io = io_for(&rx), tx_io = io_for(&tx);

	for (size_t i = 0; i < file_len; i++)
		tx.file[i] = (uint8_t)(i * 31 + (i >> 8));
	tx.file_len = file_len;
	tx.send_limit = send_limit;
	ymodem_send_start(&tx.ym, &tx_io, "blob.bin", (long)file_len, 0);
	ymodem_receive_start(&rx.ym, &rx_io, 0);
}

static void
check_loopback(size_t file_len)
{
	TEST_ASSERT_EQUAL(YMODEM_DONE, tx.ym.status);
	TEST_ASSERT_EQUAL(YMODEM_DONE, rx.ym.status);
	TEST_ASSERT_EQUAL_STRING("blob.bin", rx.name);
	TEST_ASSERT_EQUAL(file_len, rx.file_len);
	if (file_len > 0)
		TEST_ASSERT_EQUAL_MEMORY(tx.file, rx.file, file_len);
	TEST_ASSERT_EQUAL(1, rx.completed);
	TEST_ASSERT_EQUAL((long)file_len, tx.ym.done);
}

static void
test_loopback_sizes(void)
{
	/* Empty; one short block; exactly 1 K; 1 K and a bit; several. */
	static const size_t sizes[] = {0, 1, 128, 129, 1024, 1025, 5000};

	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		setUp();
		start_loopback(sizes[i], 0);
		run_loopback(-1, -1);
		check_loopback(sizes[i]);
	}
}

static void
test_loopback_dribble(void)
{
	/* The line takes 7 bytes at a time: a frame over many polls. */
	start_loopback(3000, 7);
	run_loopback(-1, -1);
	check_loopback(3000);
}

static void
test_loopback_damage(void)
{
	/* A bit flipped in the header, then (fresh run) in block 2. */
	start_loopback(3000, 0);
	run_loopback(20, -1);
	check_loopback(3000);

	setUp();
	start_loopback(3000, 0);
	run_loopback(133 + 1029 + 500, -1);
	check_loopback(3000);
}

static void
test_loopback_lost_ack(void)
{
	/*
	 * The receiver's bytes are C, A, C, A(block 1), A(block 2)...:
	 * lose the header's ACK (1), the second 'C' (2), a data ACK (4).
	 */
	static const long lost[] = {1, 2, 4};

	for (size_t i = 0; i < sizeof(lost) / sizeof(lost[0]); i++) {
		setUp();
		start_loopback(3000, 0);
		run_loopback(-1, lost[i]);
		check_loopback(3000);
	}
}

static void
test_send_no_host(void)
{
	struct ymodem_io io = io_for(&tx);

	ymodem_send_start(&tx.ym, &io, "x", 0, 0);
	TEST_ASSERT_EQUAL(YMODEM_ACTIVE,
	    ymodem_poll(&tx.ym, YMODEM_HOST_WAIT_MS - 1));
	TEST_ASSERT_EQUAL(YMODEM_FAILED,
	    ymodem_poll(&tx.ym, YMODEM_HOST_WAIT_MS));
	TEST_ASSERT_TRUE(ymodem_drained(&tx.ym));
}

static void
test_user_cancel(void)
{
	start_receiver();
	(void)rx_said();
	ymodem_cancel(&rx.ym, "cancelled");
	(void)ymodem_poll(&rx.ym, 1);
	TEST_ASSERT_EQUAL(YMODEM_FAILED, rx.ym.status);
	TEST_ASSERT_EQUAL_STRING("cancelled", rx.ym.error);
	TEST_ASSERT_EQUAL_STRING("XXXXXXXXbbbbbbbb", rx_said());
}

int
main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_crc);
	RUN_TEST(test_receive_by_hand);
	RUN_TEST(test_receive_bad_crc_and_duplicate);
	RUN_TEST(test_receive_timeouts);
	RUN_TEST(test_receive_cancel_and_noise);
	RUN_TEST(test_receive_write_failure);
	RUN_TEST(test_loopback_sizes);
	RUN_TEST(test_loopback_dribble);
	RUN_TEST(test_loopback_damage);
	RUN_TEST(test_loopback_lost_ack);
	RUN_TEST(test_send_no_host);
	RUN_TEST(test_user_cancel);
	return UNITY_END();
}
