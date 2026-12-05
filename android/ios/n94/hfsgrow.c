/* hfsgrow MOUNTPOINT BYTES -- Apple's HFS resize (HFSIOC_RESIZE_VOLUME) on a
 * mounted volume, as cascadia-hfs does for Data; prints the result. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int fsctl(const char *path, unsigned long request, void *data, unsigned int options);
#define HFSIOC_RESIZE_VOLUME 0x80086802UL
int main(int argc, char **argv)
{
	uint64_t bytes;
	int r;

	if (argc != 3) {
		printf("usage: hfsgrow MOUNTPOINT BYTES\n");
		return 2;
	}
	bytes = strtoull(argv[2], NULL, 0);
	r = fsctl(argv[1], HFSIOC_RESIZE_VOLUME, &bytes, 0);
	printf("fsctl=%d errno=%d (%s)\n", r, r ? errno : 0, r ? strerror(errno) : "ok");
	return r ? 1 : 0;
}
