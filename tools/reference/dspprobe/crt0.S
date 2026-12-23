@ crt0.S - AIF header, 3DO program header and start-up for the DSP probe.
@ Position independent: the OS loads programs where it likes (image base 0),
@ and this one has no relocations, so everything is PC-relative (-fropi) and
@ the few variables live in .text (RAM on the 3DO, so writable).
    .arm
    .section .aifhdr, "ax"
    .global _aif
_aif:
    mov     r0, r0                  @ 0x00 no decompression
    mov     r0, r0                  @ 0x04 no self-relocation
    mov     r0, r0                  @ 0x08 no zero-init code
    bl      _start                  @ 0x0C entry
    swi     0x11                    @ 0x10 exit
    .word   __ro_size               @ 0x14 read-only size (includes header)
    .word   0                       @ 0x18 read-write size
    .word   0                       @ 0x1C debug size
    .word   0                       @ 0x20 zero-init size
    .word   0                       @ 0x24 debug type
    .word   0                       @ 0x28 image base
    .word   0x40000000              @ 0x2C workspace (as the games' programs have)
    .word   32                      @ 0x30 address mode
    .word   0, 0, 0                 @ 0x34 data base, reserved
    .word   0                       @ 0x40 debug init
    .space  0x80 - 0x44
    @ 0x80: 3DO program header: name, flags, version, then the stack size
    @ (20000, at 0xA8 as in the games' own programs); the rest zero.
    .space  0xA8 - 0x80
    .word   20000
    .space  0x100 - 0xAC

    .text
    .global _start
_start:
    adr     r2, KernelBase
    str     r7, [r2]
    mov     r0, r5
    mov     r1, r6
    mov     r9, r7
    mov     lr, pc
    ldr     pc, [r9, #-120]         @ vector -30: start-up init
    mov     r2, r7                  @ main(argc, argv, KernelBase)
    bl      main
    ldr     r9, KernelBase
    ldr     pc, [r9, #-148]         @ vector -37: exit(r0)
    .global KernelBase
KernelBase:
    .word   0
