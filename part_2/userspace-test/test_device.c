/*
 * test_device.c - userspace pass/fail test for /dev/simdeviceN
 *
 * Exercises simdevice through plain open/lseek/write/read/close:
 *   1. single-byte write-then-read-back
 *   2. multi-byte write-then-read-back
 *   3. exclusive-open enforcement (second open must fail EBUSY)
 *
 * Exit status: 0 if every test passed, 1 otherwise (also printed as a
 * human-readable summary), so this can be dropped straight into a CI step.
 *
 * Usage: test_device [/dev/simdeviceN]
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int tests_run;
static int tests_failed;

static void report(const char *name, int passed, const char *detail)
{
	tests_run++;
	if (!passed)
		tests_failed++;
	printf("[%s] %-28s %s\n", passed ? "PASS" : "FAIL", name, detail ? detail : "");
}

/* Single-byte round trip at a given register offset. */
static void test_single_byte(const char *path, off_t offset, uint8_t value)
{
	char detail[128];
	int fd;
	uint8_t readback = 0;
	ssize_t n;

	fd = open(path, O_RDWR);
	if (fd < 0) {
		snprintf(detail, sizeof(detail), "open(%s) failed: %s", path, strerror(errno));
		report("single-byte round trip", 0, detail);
		return;
	}

	if (lseek(fd, offset, SEEK_SET) != offset) {
		snprintf(detail, sizeof(detail), "lseek to 0x%02lx failed: %s",
			 (unsigned long)offset, strerror(errno));
		report("single-byte round trip", 0, detail);
		close(fd);
		return;
	}

	n = write(fd, &value, 1);
	if (n != 1) {
		snprintf(detail, sizeof(detail), "write failed: n=%zd errno=%s",
			 n, strerror(errno));
		report("single-byte round trip", 0, detail);
		close(fd);
		return;
	}

	if (lseek(fd, offset, SEEK_SET) != offset) {
		snprintf(detail, sizeof(detail), "lseek back to 0x%02lx failed: %s",
			 (unsigned long)offset, strerror(errno));
		report("single-byte round trip", 0, detail);
		close(fd);
		return;
	}

	n = read(fd, &readback, 1);
	if (n != 1) {
		snprintf(detail, sizeof(detail), "read failed: n=%zd errno=%s",
			 n, strerror(errno));
		report("single-byte round trip", 0, detail);
		close(fd);
		return;
	}

	if (readback == value) {
		snprintf(detail, sizeof(detail), "offset=0x%02lx wrote=0x%02x read=0x%02x",
			 (unsigned long)offset, value, readback);
		report("single-byte round trip", 1, detail);
	} else {
		snprintf(detail, sizeof(detail), "offset=0x%02lx wrote=0x%02x but read=0x%02x",
			 (unsigned long)offset, value, readback);
		report("single-byte round trip", 0, detail);
	}

	close(fd);
}

/* Multi-byte round trip, to exercise the read()/write() loop over several
 * smbus transactions rather than just the len==1 case. */
static void test_multi_byte(const char *path, off_t offset)
{
	static const uint8_t pattern[] = { 0xDE, 0xAD, 0xBE, 0xEF };
	uint8_t readback[sizeof(pattern)] = { 0 };
	char detail[160];
	int fd;
	ssize_t n;

	fd = open(path, O_RDWR);
	if (fd < 0) {
		snprintf(detail, sizeof(detail), "open(%s) failed: %s", path, strerror(errno));
		report("multi-byte round trip", 0, detail);
		return;
	}

	if (lseek(fd, offset, SEEK_SET) != offset) {
		snprintf(detail, sizeof(detail), "lseek failed: %s", strerror(errno));
		report("multi-byte round trip", 0, detail);
		close(fd);
		return;
	}

	n = write(fd, pattern, sizeof(pattern));
	if (n != (ssize_t)sizeof(pattern)) {
		snprintf(detail, sizeof(detail), "short/failed write: n=%zd errno=%s",
			 n, strerror(errno));
		report("multi-byte round trip", 0, detail);
		close(fd);
		return;
	}

	if (lseek(fd, offset, SEEK_SET) != offset) {
		snprintf(detail, sizeof(detail), "lseek back failed: %s", strerror(errno));
		report("multi-byte round trip", 0, detail);
		close(fd);
		return;
	}

	n = read(fd, readback, sizeof(readback));
	if (n != (ssize_t)sizeof(readback)) {
		snprintf(detail, sizeof(detail), "short/failed read: n=%zd errno=%s",
			 n, strerror(errno));
		report("multi-byte round trip", 0, detail);
		close(fd);
		return;
	}

	if (memcmp(pattern, readback, sizeof(pattern)) == 0) {
		report("multi-byte round trip", 1, "4-byte pattern matched");
	} else {
		snprintf(detail, sizeof(detail),
			 "mismatch: wrote %02x%02x%02x%02x read %02x%02x%02x%02x",
			 pattern[0], pattern[1], pattern[2], pattern[3],
			 readback[0], readback[1], readback[2], readback[3]);
		report("multi-byte round trip", 0, detail);
	}

	close(fd);
}

/* The driver enforces single-open (see simdevice_open()): while one fd is
 * held open, a second open() must fail with -EBUSY, not block or succeed. */
static void test_exclusive_open(const char *path)
{
	char detail[128];
	int fd1, fd2;

	fd1 = open(path, O_RDWR);
	if (fd1 < 0) {
		snprintf(detail, sizeof(detail), "first open(%s) failed: %s", path, strerror(errno));
		report("exclusive-open enforcement", 0, detail);
		return;
	}

	fd2 = open(path, O_RDWR);
	if (fd2 >= 0) {
		snprintf(detail, sizeof(detail),
			 "second open unexpectedly succeeded (driver should return EBUSY)");
		report("exclusive-open enforcement", 0, detail);
		close(fd2);
		close(fd1);
		return;
	}

	if (errno == EBUSY) {
		report("exclusive-open enforcement", 1, "second open correctly rejected with EBUSY");
	} else {
		snprintf(detail, sizeof(detail), "second open failed with unexpected errno: %s",
			 strerror(errno));
		report("exclusive-open enforcement", 0, detail);
	}

	close(fd1);

	/* Now that fd1 is closed, a fresh open must succeed again. */
	fd2 = open(path, O_RDWR);
	if (fd2 < 0) {
		snprintf(detail, sizeof(detail), "re-open after release failed: %s", strerror(errno));
		report("open available again after release", 0, detail);
		return;
	}
	report("open available again after release", 1, NULL);
	close(fd2);
}

int main(int argc, char **argv)
{
	const char *path = (argc > 1) ? argv[1] : "/dev/simdevice0";

	printf("simdevice test: %s\n", path);
	printf("----------------------------------------\n");

	test_single_byte(path, 0x10, 0xA5);
	test_multi_byte(path, 0x20);
	test_exclusive_open(path);

	printf("----------------------------------------\n");
	printf("%d/%d tests passed\n", tests_run - tests_failed, tests_run);

	return tests_failed ? 1 : 0;
}
