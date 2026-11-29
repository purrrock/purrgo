#include "purrgo/boot_guard.h"
#include <stddef.h>

#define GUARD_MAGIC 0xB007U

static uint32_t pack(uint32_t count)
{
    return ((uint32_t)GUARD_MAGIC << 16) | (count & 0xFFFFU);
}

uint8_t purrgo_boot_guard_count(uint32_t stored)
{
    if ((stored >> 16) != GUARD_MAGIC) {
        return 0U;
    }
    const uint32_t c = stored & 0xFFFFU;

    return (c > 255U) ? 255U : (uint8_t)c;
}

uint32_t purrgo_boot_guard_on_boot(uint32_t stored, purrgo_reset_kind_t kind, bool* halt)
{
    uint32_t count = purrgo_boot_guard_count(stored);

    if (kind == PURRGO_RESET_NORMAL) {
        count = 0U;
    } else if (count < 255U) {
        count++;
    }
    if (halt != NULL) {
        *halt = (count >= PURRGO_BOOT_GUARD_MAX);
    }
    return pack(count);
}

uint32_t purrgo_boot_guard_on_healthy(uint32_t stored)
{
    (void)stored;
    return pack(0U);
}
