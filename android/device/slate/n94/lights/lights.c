/*
 * Slate OS, iPad 2 (K93): the lights HAL.  One light, the backlight -- the
 * PMU's WLED, /sys/class/backlight/apple-pmu-wled (Cascadia's
 * apple-pmu-wled driver).  Android's 0..255 is scaled to the driver's
 * max_brightness; anything above 0 is kept above a floor, because the
 * panel is unreadable long before the level reaches 1.
 */
#define LOG_TAG "lights_n94"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cutils/log.h>
#include <hardware/hardware.h>
#include <hardware/lights.h>

#define BL "/sys/class/backlight/apple-pmu-wled/"
#define FLOOR_PERMILLE 30

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_max = -1;

static int read_int(const char *path)
{
    char buf[24];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n;

    if (fd < 0)
        return -errno;
    n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return -EIO;
    buf[n] = 0;
    return atoi(buf);
}

static int write_int(const char *path, int value)
{
    char buf[24];
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    int n, ret = 0;

    if (fd < 0)
        return -errno;
    n = snprintf(buf, sizeof(buf), "%d\n", value);
    if (write(fd, buf, n) != n)
        ret = -errno;
    close(fd);
    return ret;
}

static int set_backlight(struct light_device_t *dev, struct light_state_t const *state)
{
    unsigned int c = state->color & 0x00ffffff;
    /* the framework sends grey; this is its own luma formula for anything else */
    int level = ((77 * ((c >> 16) & 0xff)) + (150 * ((c >> 8) & 0xff)) + (29 * (c & 0xff))) >> 8;
    int value, ret;

    pthread_mutex_lock(&g_lock);
    if (g_max <= 0)
        g_max = read_int(BL "max_brightness");
    if (g_max <= 0) {
        pthread_mutex_unlock(&g_lock);
        return -ENODEV;
    }
    value = level * g_max / 255;
    if (level > 0 && value < g_max * FLOOR_PERMILLE / 1000)
        value = g_max * FLOOR_PERMILLE / 1000;
    ret = write_int(BL "brightness", value);
    pthread_mutex_unlock(&g_lock);
    if (ret)
        ALOGE("backlight %d -> %d: %s", level, value, strerror(-ret));
    return ret;
}

static int close_lights(struct hw_device_t *dev)
{
    free(dev);
    return 0;
}

static int open_lights(const struct hw_module_t *module, char const *name,
                       struct hw_device_t **device)
{
    struct light_device_t *dev;

    if (strcmp(name, LIGHT_ID_BACKLIGHT))
        return -EINVAL;
    dev = calloc(1, sizeof(*dev));
    if (!dev)
        return -ENOMEM;
    dev->common.tag = HARDWARE_DEVICE_TAG;
    dev->common.version = 0;
    dev->common.module = (struct hw_module_t *)module;
    dev->common.close = close_lights;
    dev->set_light = set_backlight;
    *device = &dev->common;
    return 0;
}

static struct hw_module_methods_t lights_methods = {
    .open = open_lights,
};

struct hw_module_t HAL_MODULE_INFO_SYM = {
    .tag = HARDWARE_MODULE_TAG,
    .version_major = 1,
    .version_minor = 0,
    .id = LIGHTS_HARDWARE_MODULE_ID,
    .name = "Slate K93 lights (backlight)",
    .author = "Slate OS",
    .methods = &lights_methods,
};
