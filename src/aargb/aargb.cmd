/* aargb link map: one contiguous block from 0x819f7000 (header first) with libavc in it.
   The block becomes one boot-table section of dvd_dm642.bin (dspload). Everything from
   0x819f3960 to 0x81ec0000 is unused by the BMW image (docs/STEP_B_CARMINE.md). */
-c
--abi=coffabi
--disable_auto_rts
--entry_point=_aa_process   /* no start-up code here */
--diag_suppress=10063       /* "entry point other than _c_int00": intended */
_aa_arena_start = 0x81a80000;   /* libavc memory (bump arena, aavc_dsp.c) */
_aa_arena_end   = 0x81eb0000;
_aa_stack_top   = 0x81ec0000;   /* 64 KB stack for libavc below this */
MEMORY
{
    AAHDR: o = 0x819f7000, l = 0x00000020
    AACODE: o = 0x819f7020, l = 0x00088fe0     /* up to the arena */
}
SECTIONS
{
    .aahdr  > AAHDR
    .text   > AACODE
    .const  > AACODE
    .switch > AACODE
    .rodata > AACODE
    .cinit  > AACODE, START(_aa_cinit)
    GROUP > AACODE, START(_aa_zero_start), END(_aa_zero_end)
    {
        .bss
        .far
        .fardata
        .neardata
    }
}
