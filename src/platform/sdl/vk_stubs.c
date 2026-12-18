/*
 * No-Vulkan build: the few moon_vk_* entry points that OpenGL code and the
 * renderer probe still call. Vulkan is never available, so the probe fails
 * cleanly and the markers do nothing. Not built when MOON_PC_VULKAN is set.
 */
#ifndef MOON_PC_VULKAN
#include "vk_render.h"
#include "vulkan_device.h"
#include <stdio.h>

void moon_vk_gpu_mark(const char *label)
{
    (void)label;
}

void moon_vk_car_index(int index)
{
    (void)index;
}

moon_vk_device *moon_vk_open(const char *loader, char *error, size_t capacity)
{
    (void)loader;
    if (error && capacity)
        snprintf(error, capacity, "Vulkan is not built into this program");
    return NULL;
}

const char *moon_vk_name(const moon_vk_device *device)
{
    (void)device;
    return "none";
}

int moon_vk_check_transfer(moon_vk_device *device, uint32_t pattern, uint32_t expected,
                           char *error, size_t capacity)
{
    (void)device;
    (void)pattern;
    (void)expected;
    if (error && capacity)
        snprintf(error, capacity, "Vulkan is not built into this program");
    return 0;
}

void moon_vk_close(moon_vk_device *device)
{
    (void)device;
}
#endif
