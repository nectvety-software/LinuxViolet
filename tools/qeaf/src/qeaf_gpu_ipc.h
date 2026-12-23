/* qeaf_gpu_ipc.h - talks to the QEAF GPU helper process.
 *
 * The helper is a separate dynamic-musl process that owns the Adreno device
 * through Turnip/KGSL (qeaf-run is static and cannot dlopen). The runtime
 * validates every command before sending it; apps never see this channel.
 */
#ifndef QEAF_GPU_IPC_H
#define QEAF_GPU_IPC_H

#include <stddef.h>

/* Sends one protocol line ("INFO", "FILL <size> <pattern>") to the helper,
 * spawning it on first use, and copies its reply (without the newline).
 * Returns 0 for an "OK ..." reply, a negative QEAF_GPU_ERR_* for an
 * "ERR <n>" reply or -7 on timeout/IO failure, -8 when the helper cannot
 * be spawned. */
int qeaf_gpu_ipc_request(const char *cmd, char *reply, size_t cap);

/* Sends QUIT, closes the pipes and reaps the helper. */
void qeaf_gpu_ipc_shutdown(void);

#endif
