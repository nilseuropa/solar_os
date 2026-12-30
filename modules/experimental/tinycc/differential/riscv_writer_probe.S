/* SPDX-License-Identifier: LGPL-2.0-or-later
 * Exercise the RV32 writer's internal pointers, imported host call and BSS.
 */
.option norvc
.option norelax
.text
.balign 4
.global main
.type main,@function
main:
    addi sp,sp,-16
    sw ra,12(sp)
    sw s0,8(sp)
    # Skip a word literal, then load it PC-relatively.
    .word 0x0080006f
    .word state
    auipc t0,0
    lw t0,-4(t0)
    lw t1,0(t0)
    sltiu s0,t1,1
    addi t1,zero,42
    sw t1,0(t0)
    lw t0,0(t0)
    xor t0,t0,t1
    sltiu t0,t0,1
    and s0,s0,t0
    .word 0x0080006f
    .word solar_os_native_host_v1
    auipc t0,0
    lw t0,-4(t0)
    jalr ra,0(t0)
    lw t1,16(a0)
    .word 0x0080006f
    .word message_pointer
    auipc a0,0
    lw a0,-4(a0)
    lw a0,0(a0)
    addi a1,zero,15
    mul a1,a1,s0
    jalr ra,0(t1)
    xori a0,s0,1
    lw s0,8(sp)
    lw ra,12(sp)
    addi sp,sp,16
    jalr zero,0(ra)
.size main,.-main
.section .rodata
message:
    .ascii "xxxxRV32_WRITER_OK\n"
.data
.balign 4
message_pointer:
    .word message+4
.bss
.balign 4
state:
    .space 4
