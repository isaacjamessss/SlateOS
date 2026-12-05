/* codecwatch: log AppleCS42L63Audio's CodecRegisterData (the codec's live
 * registers, published by iOS's own driver) and every change, with a
 * timestamp and a label typed on stdin.  iOS 6, jailbroken.
 *   codecwatch            dump once, then watch every 100 ms (Ctrl+C stops)
 *   codecwatch -1         dump once
 * Lines: "= REG VAL" (initial), "+t REG OLD->NEW" (change). */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/time.h>
/* header-free, like ioprops.c */
typedef unsigned int io_service_t;
typedef const void *CFTypeRef, *CFStringRef, *CFDataRef, *CFNumberRef;
typedef long CFIndex;
#define kIOMasterPortDefault 0
#define kCFNumberIntType 9
extern void *IOServiceMatching(const char *);
extern io_service_t IOServiceGetMatchingService(unsigned, void *);
extern CFTypeRef IORegistryEntryCreateCFProperty(io_service_t, CFStringRef, const void *, unsigned);
extern CFStringRef __CFStringMakeConstantString(const char *);
#define CFSTR(s) __CFStringMakeConstantString(s)
extern int CFNumberGetValue(CFNumberRef, int, void *);
extern CFIndex CFDataGetLength(CFDataRef);
extern const unsigned char *CFDataGetBytePtr(CFDataRef);
extern void CFRelease(CFTypeRef);

static int getregs(io_service_t s, unsigned char *out, int max, int *start) {
    CFNumberRef si = IORegistryEntryCreateCFProperty(s, CFSTR("CodecRegisterStartIndex"), 0, 0);
    *start = 1;
    if (si) { CFNumberGetValue(si, kCFNumberIntType, start); CFRelease(si); }
    CFDataRef d = IORegistryEntryCreateCFProperty(s, CFSTR("CodecRegisterData"), 0, 0);
    if (!d) return -1;
    int n = (int)CFDataGetLength(d); if (n > max) n = max;
    memcpy(out, CFDataGetBytePtr(d), n); CFRelease(d);
    return n;
}

static double now(void) { struct timeval t; gettimeofday(&t, 0); return t.tv_sec + t.tv_usec / 1e6; }

int main(int argc, char **argv) {
    io_service_t s = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("AppleCS42L63Audio"));
    if (!s) { printf("no AppleCS42L63Audio\n"); return 1; }
    CFNumberRef w = IORegistryEntryCreateCFProperty(s, CFSTR("CodecRegisterDisplayBase"), 0, 0);
    int base = 0; if (w) { CFNumberGetValue(w, kCFNumberIntType, &base); CFRelease(w); }
    unsigned char a[4096], b[4096]; int start, n = getregs(s, a, sizeof a, &start);
    if (n < 0) { printf("no CodecRegisterData\n"); return 1; }
    /* entries are 16 bits wide (iPhone 4: value in the low byte) */
    printf("# %d bytes, StartIndex %d, DisplayBase %d\n", n, start, base);
    for (int i = 0; i + 1 < n; i += 2) printf("= %02x %02x %02x\n", start + i / 2, a[i], a[i + 1]);
    fflush(stdout);
    if (argc > 1 && !strcmp(argv[1], "-1")) return 0;
    double t0 = now();
    for (;;) {
        usleep(100000);
        int m = getregs(s, b, sizeof b, &start);
        if (m != n) { printf("# length %d -> %d\n", n, m); n = m; memcpy(a, b, n); continue; }
        for (int i = 0; i + 1 < n; i += 2)
            if (a[i] != b[i] || a[i + 1] != b[i + 1])
                printf("+%.1f %02x %02x%02x->%02x%02x\n", now() - t0, start + i / 2, a[i], a[i + 1], b[i], b[i + 1]);
        memcpy(a, b, n); fflush(stdout);
    }
}
