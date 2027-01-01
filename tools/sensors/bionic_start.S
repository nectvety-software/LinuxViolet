/* Minimal Bionic CRT entry for standalone arm64 sensor tools.
 * Bionic's __libc_init takes: raw_args(sp), onexit, main, structors.
 */
.global _start
.type _start, %function
_start:
    mov     x0, sp
    mov     x1, #0
    adrp    x2, main
    add     x2, x2, :lo12:main
    adrp    x3, __nova_structors
    add     x3, x3, :lo12:__nova_structors
    bl      __libc_init
1:  b       1b

.section .data
.global __nova_structors
__nova_structors:
    .quad 0, 0, 0, 0
