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
    /* internal L2 window the CarPlay port's decoder uses in the same image (2363004): code
       copied to 0x1ce00 (46944 B) around each decode, restored after (car-proven by them).
       Margi's overlays at 0x1ce00 and 0x23780 lie inside; aavc_dsp.c saves and restores the
       bytes. docs/STEP_B_CARMINE.md */
    L2OVL: o = 0x0001ce00, l = 0x0000b760
}
SECTIONS
{
    .aahdr  > AAHDR
    /* hot path while decoding a P/I picture of AA (CAVLC, deblocking off): our C64x kernels
       but the deblocking one, libavc's CAVLC residual parsing, MB header parsing and inter
       prediction. Only called inside aavc_decode() (the window holds them only then). */
    .aavc_l2: { aavc_c64x_luma.obj(.text) aavc_c64x_intra.obj(.text)
                aavc_c64x_itrans.obj(.text) aavc_c64x_inter.obj(.text)
                ih264d_parse_cavlc.obj(.text) ih264d_parse_mb_header.obj(.text)
                ih264d_inter_pred.obj(.text) }
              load = AACODE, run = L2OVL,
              LOAD_START(_aa_l2_load), RUN_START(_aa_l2_run), SIZE(_aa_l2_size)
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
