/* devsize DEV -- bytes of a disk device (DKIOCGETBLOCKSIZE * DKIOCGETBLOCKCOUNT) */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#define DKIOCGETBLOCKSIZE  0x40046418UL
#define DKIOCGETBLOCKCOUNT 0x40086419UL
int main(int argc, char **argv)
{
	uint32_t bs = 0; uint64_t n = 0;
	int fd = argc > 1 ? open(argv[1], O_RDONLY) : -1;
	if (fd < 0 || ioctl(fd, DKIOCGETBLOCKSIZE, &bs) || ioctl(fd, DKIOCGETBLOCKCOUNT, &n)) { perror("devsize"); return 1; }
	printf("%llu\n", (unsigned long long)bs * n);
	return 0;
}
