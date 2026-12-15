/* Wrapper header for bindgen: the subset of FFmpeg 9 headers the OS
 * video library needs. Struct layouts come from these headers, which
 * match the libavcodec/libavformat 63 sonames shipped in the Chromium
 * chroot (/opt/chromeroot/usr/lib). */
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
