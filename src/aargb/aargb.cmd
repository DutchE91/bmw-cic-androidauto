/* aargb link map: one contiguous block from 0x819f7000 (header first), nothing else.
   The block becomes one boot-table section of dvd_dm642.bin (dspload). */
-c
--abi=coffabi
--disable_auto_rts
_c_int00 = _aa_process;   /* default entry symbol: no start-up code here */
MEMORY
{
    AAHDR: o = 0x819f7000, l = 0x00000020
    AACODE: o = 0x819f7020, l = 0x00008fe0     /* up to the staging buffer at 0x81a00000 */
}
SECTIONS
{
    .aahdr  > AAHDR
    .text   > AACODE
    .const  > AACODE
    .bss    > AACODE
    .far    > AACODE
    .fardata > AACODE
    .neardata > AACODE
    .rodata > AACODE
    .switch > AACODE
    .cinit  > AACODE
}
