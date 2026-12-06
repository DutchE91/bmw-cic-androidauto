; aavc_on_stack(fn, arg, stack_top): calls fn(arg) on another stack and returns its result.
; C64x, COFF ABI: A4 = fn, B4 = arg, A6 = stack top (8-byte aligned). B14 (BMW data page) is
; not touched. The old SP and return address are kept on the new stack.
        .sect   ".text"
        .global _aavc_on_stack
_aavc_on_stack:
        MV      .L2X    A6, B0
        SUBAW   .D2     B0, 4, B0           ; new SP = top - 16
        MV      .L2X    A4, B5              ; fn
        STW     .D2T2   B15, *+B0(8)        ; old SP
        STW     .D2T2   B3, *+B0(12)        ; return address
        MV      .L2     B0, B15
        B       .S2     B5
        MVKL    .S2     ret, B3
        MVKH    .S2     ret, B3
        MV      .L1X    B4, A4              ; arg
        NOP     2
ret:
        LDW     .D2T2   *+B15(12), B3
        LDW     .D2T2   *+B15(8), B15
        NOP     4
        B       .S2     B3
        NOP     5
