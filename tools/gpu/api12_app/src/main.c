/* gputest - ABI v12 acceptance probe for the OS-owned GPU service.
 *
 * Runs headless on LinuxViolet: asks the OS for GPU information and for one
 * validated GPU job (fill + fence + readback), then logs the results. The
 * module never touches /dev/kgsl; the runtime (Turnip/KGSL) does the work.
 */
#include "qeaf_api.h"
#include "qeaf_native_abi.h"

static const qeaf_app_api_v6 *g_api;
static char g_line[192];

static char *put_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *put_int(char *p, int v)
{
    char d[12];
    int n = 0;
    if (v < 0) {
        *p++ = '-';
        v = -v;
    }
    if (v == 0) {
        *p++ = '0';
        return p;
    }
    while (v > 0 && n < 12) {
        d[n++] = (char)('0' + v % 10);
        v /= 10;
    }
    while (n > 0)
        *p++ = d[--n];
    return p;
}

static char *put_hex(char *p, unsigned v)
{
    static const char H[] = "0123456789abcdef";
    *p++ = '0';
    *p++ = 'x';
    for (int i = 28; i >= 0; i -= 4)
        *p++ = H[(v >> i) & 0xF];
    return p;
}

static void log_line(const char *a, int value)
{
    char *p = g_line;
    if (g_api == NULL || g_api->log_utf8 == NULL)
        return;
    p = put_str(p, a);
    p = put_int(p, value);
    *p = 0;
    g_api->log_utf8(g_line);
}

void *create(const qeaf_app_api_v6 *api)
{
    if (api == NULL)
        return NULL;
    g_api = api;
    return (void *)&g_api;
}

int start(void *handle)
{
    (void)handle;
    const qeaf_app_api_v12 *v12 = qeaf_api_v12(g_api);
    log_line("V12-TABLE ", v12 != NULL);

    qeaf_gpu_info_t info;
    for (size_t i = 0; i < sizeof(info); i++)
        ((unsigned char *)&info)[i] = 0;
    info.size = sizeof(info);
    int rc = v12 ? v12->gpu_info(&info) : QEAF_GPU_ERR_UNSUPPORTED;
    {
        char *p = g_line;
        p = put_str(p, "V12-INFO rc=");
        p = put_int(p, rc);
        p = put_str(p, " vendor=");
        p = put_hex(p, info.vendor_id);
        p = put_str(p, " api=");
        p = put_hex(p, info.api_version);
        p = put_str(p, " drv=");
        p = put_str(p, info.driver_name);
        p = put_str(p, " dev=");
        p = put_str(p, info.device_name);
        *p = 0;
        if (g_api->log_utf8)
            g_api->log_utf8(g_line);
    }

    uint32_t first = 0;
    rc = v12 ? v12->gpu_fill_test(4096, 0xDEADBEEF, &first)
             : QEAF_GPU_ERR_UNSUPPORTED;
    {
        char *p = g_line;
        p = put_str(p, "V12-FILL rc=");
        p = put_int(p, rc);
        p = put_str(p, " first=");
        p = put_hex(p, first);
        *p = 0;
        if (g_api->log_utf8)
            g_api->log_utf8(g_line);
    }
    log_line("V12-START ", 1);
    return 0;
}

int stop(void *handle)
{
    (void)handle;
    log_line("V12-STOP ", 1);
    return 0;
}

void destroy(void *handle)
{
    (void)handle;
    g_api = NULL;
}
