/* stb_vorbis implementation as its own translation unit: minimp3 and
 * stb_vorbis both define a static get_bits() and cannot share a TU. */
#include "vendor/stb_vorbis.c"
