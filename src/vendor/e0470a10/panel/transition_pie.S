#include "sdkconfig.h"
#include "soc/soc_caps.h"

#if CONFIG_IDF_TARGET_ESP32S31 && SOC_CPU_HAS_PIE && !defined(__clang__)
    .text
    .balign 4
    .global a10_transition_pie
    .type a10_transition_pie, @function
// a0 old, a1 target, a2 output, a3 positive 16-byte block count,
// a4 DU flag, a5 aligned scratch (initially 16 bytes of 0x0f).
// a6 bit 0 reverses zip operands, bit 1 reverses the two output halves.
// Return the accumulated DU quantization differences in scratch.
a10_transition_pie:
    mv t0, a0
    esp.movx.r.sar a0
    mv t1, a0
    li a0, 4
    esp.movx.w.sar a0
    mv a0, t0
    esp.vld.128.ip q4, a5, 0
    esp.xorq q5, q5, q5
    esp.xorq q6, q6, q6
    esp.notq q7, q4
.Lpair:
    esp.vld.128.ip q0, a0, 16
    esp.vld.128.ip q1, a1, 16
    esp.andq q2, q1, q4
    // Shift each low nibble independently. The largest result is 240.
    esp.vadd.u8 q2, q2, q2
    esp.vadd.u8 q2, q2, q2
    esp.vadd.u8 q2, q2, q2
    esp.vadd.u8 q2, q2, q2
    beqz a4, .Lgray
    // Each target nibble's MSB is now the sign bit of its byte lane.
    esp.vcmp.lt.s8 q2, q2, q5
    esp.vcmp.lt.s8 q3, q1, q5
    esp.andq q3, q3, q7
    esp.andq q7, q2, q4
    esp.orq q3, q3, q7
    esp.xorq q1, q1, q3
    esp.orq q6, q6, q1
    esp.orq q1, q3, q5
    esp.notq q7, q4
.Lgray:
    esp.andq q1, q1, q7
    esp.andq q2, q2, q7
    esp.vsr.u32 q3, q0
    esp.andq q3, q3, q4
    esp.andq q0, q0, q4
    esp.orq q1, q1, q3
    esp.orq q2, q2, q0
    andi t2, a6, 1
    bnez t2, .Lreverse_zip
    esp.vzip.8 q1, q2
    j .Lstore
.Lreverse_zip:
    esp.vzip.8 q2, q1
.Lstore:
    andi t2, a6, 2
    bnez t2, .Lreverse_store
    esp.vst.128.ip q1, a2, 16
    esp.vst.128.ip q2, a2, 16
    j .Lnext
.Lreverse_store:
    esp.vst.128.ip q2, a2, 16
    esp.vst.128.ip q1, a2, 16
.Lnext:
    addi a3, a3, -1
    bnez a3, .Lpair
    esp.vst.128.ip q6, a5, 0
    mv a0, t1
    esp.movx.w.sar a0
    ret
    .size a10_transition_pie, .-a10_transition_pie
#endif
