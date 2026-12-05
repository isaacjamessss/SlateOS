/* sectput: put a 4096-byte file into one 4 KiB sector of a raw disk on iOS,
 * only if the sector holds what EXPECT holds now; then read it back.
 *   sectput DEV SECTOR EXPECT NEW      (EXPECT == NEW: an identical rewrite)
 * Exit 0 only if the sector reads back as NEW. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
static int slurp(const char *p, unsigned char *b)
{
    int fd = open(p, O_RDONLY);
    if (fd < 0) return -1;
    int n = read(fd, b, 4096); close(fd);
    return n == 4096 ? 0 : -1;
}
int main(int argc, char **argv)
{
    static unsigned char cur[4096], exp[4096], neu[4096], back[4096];
    if (argc != 5) { printf("usage: sectput DEV SECTOR EXPECT NEW\n"); return 2; }
    off_t off = (off_t)strtoull(argv[2], 0, 0) * 4096;
    if (slurp(argv[3], exp) || slurp(argv[4], neu)) { printf("error=files must be 4096 bytes\n"); return 2; }
    int fd = open(argv[1], O_RDWR);
    if (fd < 0) { printf("error=open %s: %s\n", argv[1], strerror(errno)); return 1; }
    if (pread(fd, cur, 4096, off) != 4096) { printf("error=read: %s\n", strerror(errno)); return 1; }
    if (memcmp(cur, exp, 4096)) { printf("error=sector %s is not what EXPECT holds; nothing written\n", argv[2]); return 1; }
    ssize_t w = pwrite(fd, neu, 4096, off);
    if (w != 4096) { printf("error=write: %zd %s\n", w, strerror(errno)); return 1; }
    fsync(fd);
    if (pread(fd, back, 4096, off) != 4096) { printf("error=readback: %s\n", strerror(errno)); return 1; }
    printf("write=ok readback=%s\n", memcmp(back, neu, 4096) ? "DIFFERENT" : "same");
    close(fd);
    return memcmp(back, neu, 4096) ? 1 : 0;
}
