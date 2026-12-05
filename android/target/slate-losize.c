// SPDX-License-Identifier: GPL-2.0-only
/* slate-losize LOOPDEV FILE SIZE -- attach FILE to LOOPDEV, SIZE bytes long
 * (busybox losetup has no --sizelimit).  For an HFS+ volume smaller than its
 * partition: Linux looks for the backup header at the device's end. */
#include <fcntl.h>
#include <linux/loop.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
int main(int argc, char **argv)
{
	struct loop_info64 li;
	int lo, f;

	if (argc != 4) {
		fprintf(stderr, "usage: slate-losize LOOPDEV FILE SIZE\n");
		return 2;
	}
	lo = open(argv[1], O_RDWR);
	f = open(argv[2], O_RDWR);
	if (lo < 0 || f < 0) {
		perror("open");
		return 1;
	}
	if (ioctl(lo, LOOP_SET_FD, f)) {
		perror("LOOP_SET_FD");
		return 1;
	}
	memset(&li, 0, sizeof(li));
	li.lo_sizelimit = strtoull(argv[3], NULL, 0);
	strncpy((char *)li.lo_file_name, argv[2], LO_NAME_SIZE - 1);
	if (ioctl(lo, LOOP_SET_STATUS64, &li)) {
		perror("LOOP_SET_STATUS64");
		ioctl(lo, LOOP_CLR_FD, 0);
		return 1;
	}
	return 0;
}
