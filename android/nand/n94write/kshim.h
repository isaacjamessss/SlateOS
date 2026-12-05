/* kshim.h -- just enough of the kernel API to run apple_ppn.c, the Swiss FTL
 * core and lwvmw.c as one static userspace program on the iPhone 4S's Linux
 * (registers through /dev/mem, as the port's read-only tools do). */
#ifndef KSHIM_H
#define KSHIM_H
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
#define __iomem
#define BIT(n) (1u << (n))
#define GFP_KERNEL 0
#define likely(x) (x)
#define unlikely(x) (x)
static inline u32 readl(const volatile void *a) { return *(const volatile u32 *)a; }
static inline void writel(u32 v, volatile void *a) { *(volatile u32 *)a = v; }
static inline void ioread32_rep(const volatile void *a, void *b, unsigned long n)
{ u32 *d = b; while (n--) *d++ = *(const volatile u32 *)a; }
static inline void iowrite32_rep(volatile void *a, const void *b, unsigned long n)
{ const u32 *s = b; while (n--) *(volatile u32 *)a = *s++; }
static inline u64 ks_now_us(void)
{ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u64)t.tv_sec * 1000000 + t.tv_nsec / 1000; }
#define readl_poll_timeout(addr, val, cond, sleep_us, timeout_us) ({		\
	u64 __t0 = ks_now_us(); int __r = 0;					\
	for (;;) {								\
		(val) = readl(addr);						\
		if (cond) break;						\
		if ((timeout_us) && ks_now_us() - __t0 > (u64)(timeout_us)) {	\
			(val) = readl(addr); __r = (cond) ? 0 : -ETIMEDOUT; break; } \
	}									\
	__r; })
#define readl_poll_timeout_atomic readl_poll_timeout
static inline void msleep(unsigned int ms) { usleep(ms * 1000); }
static inline void udelay(unsigned long us) { u64 t = ks_now_us(); while (ks_now_us() - t < us) ; }
static inline void usleep_range(unsigned long a, unsigned long b) { usleep(a); }
static inline void cond_resched(void) { }
typedef int64_t ktime_t;			/* microseconds */
static inline ktime_t ktime_get(void) { return (ktime_t)ks_now_us(); }
static inline ktime_t ktime_add_us(ktime_t t, u64 us) { return t + (ktime_t)us; }
static inline bool ktime_after(ktime_t a, ktime_t b) { return a > b; }
static inline int64_t ktime_us_delta(ktime_t a, ktime_t b) { return a - b; }
#define cpu_relax() do { } while (0)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define cpu_to_le32(x) ((u32)(x))		/* ARM little-endian */
struct device { const char *name; };
#define dev_err(d, fmt, ...)  fprintf(stderr, "ppn: ERR " fmt, ##__VA_ARGS__)
#define dev_warn(d, fmt, ...) fprintf(stderr, "ppn: WARN " fmt, ##__VA_ARGS__)
#define dev_info(d, fmt, ...) fprintf(stderr, "ppn: " fmt, ##__VA_ARGS__)
#define dev_dbg(d, fmt, ...)  do { } while (0)
struct mutex { int x; };
#define mutex_init(m) do { } while (0)
#define mutex_lock(m) do { } while (0)
#define mutex_unlock(m) do { } while (0)
#define DEFINE_MUTEX(n) struct mutex n
static inline void *kmalloc(size_t n, int f) { return malloc(n); }
static inline void *kzalloc(size_t n, int f) { return calloc(1, n); }
static inline void kfree(const void *p) { free((void *)p); }
static inline u32 get_unaligned_le32(const void *p)
{ const u8 *b = p; return b[0] | b[1] << 8 | b[2] << 16 | (u32)b[3] << 24; }
#define module_param(n, t, p)
#define MODULE_PARM_DESC(n, d)
#endif
