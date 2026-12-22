.text
.align 2
.global __udivsi3_i4
__udivsi3_i4:
 trapa #1
 rts
 nop
.global __sdivsi3_i4
__sdivsi3_i4:
 trapa #2
 rts
 nop
