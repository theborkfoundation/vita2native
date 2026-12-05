#ifndef VITA2NATIVE_HOST_RAW_GUIDE_H
#define VITA2NATIVE_HOST_RAW_GUIDE_H

#include <SDL.h>
#include <stdbool.h>
#include <string.h>

#if defined(__linux__)
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#endif

/* SDL's raw button indices depend on the device's advertised key set. On
 * Linux, query BTN_MODE by evdev code instead of guessing an index that might
 * correspond to an ordinary game button. SDL_JoystickPath is optional on
 * older SDL2 releases. */
static int host_raw_guide_open(SDL_Joystick *joystick)
{
#if defined(__linux__)
    typedef const char *(*JoystickPathFn)(SDL_Joystick *);
    JoystickPathFn path_fn = (JoystickPathFn)dlsym(RTLD_DEFAULT, "SDL_JoystickPath");
    const char *path = path_fn ? path_fn(joystick) : NULL;

    if (path && strncmp(path, "/dev/input/event", 16) == 0)
        return open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
#else
    (void)joystick;
#endif
    return -1;
}

static bool host_raw_guide_down(int fd)
{
#if defined(__linux__)
    unsigned long keys[(KEY_MAX / (sizeof(unsigned long) * 8)) + 1] = {0};

    return fd >= 0 && ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) >= 0 &&
           (keys[BTN_MODE / (sizeof(unsigned long) * 8)] &
            (1ul << (BTN_MODE % (sizeof(unsigned long) * 8)))) != 0;
#else
    (void)fd;
    return false;
#endif
}

#endif
