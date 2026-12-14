/**
 * @file vqg.c
 * @brief Session version + engine pump.
 */

#include "vqg/vqg.h"

const char * vqg_version(void)
{
    return VQG_VERSION_STRING;
}

uint32_t vqg_pump(void)
{
    return 16;
}

void vqg_redraw(void)
{
    /* The host owns the display and calls vqe_display_refresh itself. */
}
