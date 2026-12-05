/* extend FILE BYTES -- grow (never shrink) a file to BYTES */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
int main(int argc, char **argv)
{
	struct stat st; long long want;
	int fd = argc > 2 ? open(argv[1], O_RDWR) : -1;
	if (fd < 0 || fstat(fd, &st)) { perror("extend"); return 1; }
	want = atoll(argv[2]);
	if (want <= st.st_size) { printf("already %lld bytes\n", (long long)st.st_size); return 0; }
	if (ftruncate(fd, want)) { perror("ftruncate"); return 1; }
	fsync(fd); printf("%s: %lld -> %lld bytes\n", argv[1], (long long)st.st_size, want);
	return 0;
}
