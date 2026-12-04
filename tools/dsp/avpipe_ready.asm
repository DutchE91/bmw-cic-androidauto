; AVPipeReady replacement for the BMW CIC DM642 DVD image (dspload patch).
; Video-only clock: the pipe is "ready" as soon as the first video PTS is known,
; so no audio track (silent AAC) is needed to start the reference clock.
;   int AVPipeReady(void) { return *(int *)0x81908d68 /* first video PTS */ != -1; }
; 0x81908d68 is the same slot in the C1A and C13 images. 7 words, one per
; execute packet; the caller only uses A4 (0/1) and returns through B3.
        .text
        .global avpipe_ready
avpipe_ready:
        MVKL    .S1     0x81908d68, A3
        MVKH    .S1     0x81908d68, A3
        LDW     .D1T1   *A3, A4             ; A4 ready 4 cycles later
        B       .S2     B3                  ; return after 5 delay slots
        NOP             3
        CMPEQ   .L1     -1, A4, A1          ; 1 = no video PTS yet
        XOR     .L1     1, A1, A4           ; last delay slot: 1 = ready
