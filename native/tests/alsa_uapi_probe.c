/*
 * ABI probe for nova-device/src/audio.rs.
 *
 * Build against the exact SM6150 kernel UAPI header before changing the Rust
 * byte layouts or ioctl values:
 *   gcc -std=c11 -Wall -Wextra -Werror \
 *     -I/root/lineageos-src/kernel/xiaomi/sm6150/include/uapi \
 *     native/tests/alsa_uapi_probe.c -o /tmp/nova-alsa-uapi-probe
 *   /tmp/nova-alsa-uapi-probe
 */
#include <stddef.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <time.h>
#include <sound/asound.h>

_Static_assert(sizeof(struct snd_pcm_hw_params) == 608, "HW params size");
_Static_assert(offsetof(struct snd_pcm_hw_params, masks) == 4, "HW masks offset");
_Static_assert(offsetof(struct snd_pcm_hw_params, intervals) == 260, "HW intervals offset");
_Static_assert(offsetof(struct snd_pcm_hw_params, rmask) == 512, "HW rmask offset");
_Static_assert(offsetof(struct snd_pcm_hw_params, cmask) == 516, "HW cmask offset");
_Static_assert(offsetof(struct snd_pcm_hw_params, fifo_size) == 536, "HW fifo offset");

_Static_assert(sizeof(struct snd_xferi) == 24, "xferi size");
_Static_assert(offsetof(struct snd_xferi, result) == 0, "xferi result offset");
_Static_assert(offsetof(struct snd_xferi, buf) == 8, "xferi buffer offset");
_Static_assert(offsetof(struct snd_xferi, frames) == 16, "xferi frames offset");

_Static_assert(sizeof(struct snd_ctl_elem_list) == 80, "control list size");
_Static_assert(offsetof(struct snd_ctl_elem_list, used) == 8, "control list used offset");
_Static_assert(offsetof(struct snd_ctl_elem_list, count) == 12, "control list count offset");
_Static_assert(offsetof(struct snd_ctl_elem_list, pids) == 16, "control list pointer offset");

_Static_assert(sizeof(struct snd_ctl_elem_id) == 64, "control ID size");
_Static_assert(sizeof(struct snd_ctl_elem_info) == 272, "control info size");
_Static_assert(offsetof(struct snd_ctl_elem_info, type) == 64, "control type offset");
_Static_assert(offsetof(struct snd_ctl_elem_info, count) == 72, "control count offset");
_Static_assert(offsetof(struct snd_ctl_elem_info, value.enumerated.items) == 80,
               "control enum items offset");
_Static_assert(offsetof(struct snd_ctl_elem_info, value.enumerated.item) == 84,
               "control enum item offset");
_Static_assert(offsetof(struct snd_ctl_elem_info, value.enumerated.name) == 88,
               "control enum name offset");

_Static_assert(sizeof(struct snd_ctl_elem_value) == 1224, "control value size");
_Static_assert(offsetof(struct snd_ctl_elem_value, value.integer.value) == 72,
               "control value payload offset");

_Static_assert(SNDRV_PCM_IOCTL_HW_REFINE == 0xc2604110UL, "HW_REFINE ioctl");
_Static_assert(SNDRV_PCM_IOCTL_HW_PARAMS == 0xc2604111UL, "HW_PARAMS ioctl");
_Static_assert(SNDRV_PCM_IOCTL_WRITEI_FRAMES == 0x40184150UL, "WRITEI ioctl");
_Static_assert(SNDRV_PCM_IOCTL_READI_FRAMES == 0x80184151UL, "READI ioctl");
_Static_assert(SNDRV_CTL_IOCTL_ELEM_LIST == 0xc0505510UL, "ELEM_LIST ioctl");
_Static_assert(SNDRV_CTL_IOCTL_ELEM_INFO == 0xc1105511UL, "ELEM_INFO ioctl");
_Static_assert(SNDRV_CTL_IOCTL_ELEM_READ == 0xc4c85512UL, "ELEM_READ ioctl");
_Static_assert(SNDRV_CTL_IOCTL_ELEM_WRITE == 0xc4c85513UL, "ELEM_WRITE ioctl");

int main(void)
{
    puts("ALSA_UAPI_PROBE_PASS kernel=SM6150-Linux-4.14");
    return 0;
}
