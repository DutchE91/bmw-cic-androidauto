# Step B: AA video straight into Carmine VRAM (no HMI DVD video path)

Status: design + first host-side test tool (`src/aacarmine`). Nothing car-proven yet.
All code here is our own.

## Why

Today (step A): cicaalive -> H.264 + silent AAC clock -> DM642 (dvd_dm642) -> DSP video port
-> Carmine video capture -> layer L1 -> HMI layer 26 / cid 28 via DVD sink source 8.
Limits of that path:
- ~800 px usable width, right 80 px cut (PAL/720 capture geometry, scaler).
- avSync clock/backlog resyncs -> black flashes.
- C13 (2010 firmware): picture frozen although the DSP decodes fine; the freeze is in the
  HMI video path, which we cannot fix from outside HmiMain.

Step B removes everything after the decoder: the DSP writes finished pictures into VRAM and
the host points L1 at them.

```
phone -> cicaalive -> dspipc -> DM642: Margi H.264 decoder
                                        |  (our wrapper, after each decoded picture)
                                        v
                       YUV420 -> UYVY 4:2:2, PCI master write -> Carmine VRAM (BAR2)
                                        |  mailbox: done_seq
                                        v
                host flip thread (aacarmine / later cicaalive): L1DA <- buffer, DCM2.RUF
```

## DSP side (DM642, dvd_dm642 image)

Hook point: the Margi H.264 decoder interface table, 16 function pointers
(groups of 12 + 4) right before the "MARGI VERSION ... 2010" string:

| Image | Table VA | File offset | Free gap for our code |
|---|---|---|---|
| C1A 2363004 | 0x8197adf4 | 0x1362f0..0x13631c, 0x136330..0x13633c | 0x81ec0000.. (checked free) |
| C13 2356132-20100420 | (same layout) | 0x134eb0.. | to locate with `dspimg.py` (`DSPIMG` env) |

Plan:
1. Our wrapper (C64x, built with TI cgt 7.4.24, own linker command file placing .text/.bss
   in the gap) keeps the original 16 pointers and forwards every call. Only the
   "decode picture / get output" entry gets extra work after the original returns.
2. After a picture: read the decoder's output descriptor (Y/Cb/Cr planes, pitch, crop),
   convert to UYVY 4:2:2 (chroma line-doubled) into an L2/SDRAM strip buffer, then QDMA/EDMA
   the strips to the PCI window that maps Carmine BAR2 (DM642 PCI master: PCIMAR/DSPMA
   registers, 40 KB-class segments, wait for completion before the next strip).
3. Triple buffer in VRAM (3 x 1280x480x2 = 3.75 MB, or 3 x 800x480x2). The DSP never
   writes the buffer the host currently shows (ack_seq tells it which).
4. dspload: new table per image (wrapper blob + relocations + the 16 pointer words), same
   style as the existing width / SPS / late-frame-skip patches; refuse to patch if the
   image hash does not match.
5. Clock: video-only start (AVPipeReady -> "video PTS slot != -1") stays a separate patch;
   with step B the presentation timing no longer depends on the HMI avSync, the DSP just
   decodes as fast as frames come (decode order = display order for AA baseline streams).

Open: decoder output descriptor layout (find in the disassembly with `c64dis.py` around the
table's targets); whether the decoder output is still needed by the original video port
code (keep it running, or stub the port output to save DSP time).

### Mailbox / handshake

A small page in host RAM (shared object, physically contiguous, `mmap` with
`MAP_PHYS|MAP_ANON`, `mem_offset` for the physical address). The host has to tell the DSP
where it is; candidates, in order of preference:
- a new dspipc command on the existing video channel (we own cicaalive), if the wrapper can
  hook the command dispatcher;
- an in-band H.264 SEI user_data_unregistered NAL with our own UUID carrying the address
  (works without touching dspipc; the wrapper sees it in the bitstream before the decoder).

Block layout (ours, versioned):
```
+0x00 magic "AAB1", +0x04 version, +0x08 n_buf, +0x0c w, +0x10 h, +0x14 pitch
+0x20 buf_vram[3] (offsets inside BAR2)
+0x40 done_seq (DSP writes), +0x44 done_buf, +0x48 ack_seq (host writes), +0x4c shown_buf
+0x50 dsp_err, +0x54 frames, +0x58 dropped
```
DSP writes done_* last (after the PCI write completed); host flips on done_seq change and
writes ack_seq/shown_buf after the RUF latch cleared (= after vsync).

## Host side

Process: first the standalone `aacarmine` tool, later a flip thread in cicaalive (or a
separate process, so a crash cannot take down the AA session).

- Carmine on PCI: vendor 0x10cf, device 0x202b. BAR2 = VRAM (128 MB, vsize of
  carmine-*.conf), BAR3 = registers. Display 0 at BAR3 + 0x100000, display 1 + 0x140000
  (from devg-carmine.so `carmine_update_l1_matrix` / `carmine_layer_program`).
- Surfaces: `gf_surface_create` in VRAM (driver-owned, freed on exit), 1280x480 or
  800x480, 2 bytes/pixel UYVY; VRAM offset = surface paddr - BAR2 CPU address.
- Capture: `gf_vcap_bind_to_layer(vcap, -1)` while we own L1, bind back to layer 1 when we
  give it back.
- Registers (display 0, offsets from display base = BAR3 + 0x100000). Source column:
  **OB** = observed hardware behaviour / write sequence (to be confirmed with aacarmine),
  **DG** = devg-carmine.so of the CIC, **DS** = MB8629x datasheet family (unverified).

| Reg | Offset | Source | Use / value |
|---|---|---|---|
| HDP | 0x008 | OB | (v & 0xfff) + 1 = active width; sanity check before any write |
| L1M | 0x030 | OB | 0xc0000000 (L1C, YUV 4:2:2) \| (stride/64) << 16; 1280 px: 0xc0280000. Without L1C: 8 bpp, double width, wrong colours |
| L1DA | 0x034 | OB | VRAM offset of the buffer, written at each flip |
| (L1DA 2nd) | 0x038 | OB | written with the same value as L1DA |
| DCM1 | 0x100 | DS | display control, read only for us |
| DCM2 | 0x104 | OB | written 3 after a flip: bit 0 RUF (latch at vsync, clears itself), bit 1 RUM |
| L1EM | 0x120 | DG | CAOFS field (low 13 bits) must be 0, else Cb/Cr swap + 1 px shift |
| L1WX/WY | 0x124 | DG | window position |
| L1YCR0/1, L1YCG0/1, L1YCB0/1 | 0x1e0..0x1f4 | DG | YC->RGB matrix |

  PCI: vendor 0x10cf, device 0x202b. We map only 4 KB at BAR3 + 0x100000 with
  PROT_NOCACHE and refuse to write if HDP does not match the display width.
  BT.601 limited matrix: YCR 0x0000012b 0x01f00198, YCG 0x079c012b 0x01f0072f,
  YCB 0x0204012b 0x01f00000 (DG computes the same base values).
- Capture: unbound from L1 (display 0, layer -1) while we own it, bound back at the
  hand-back. aacarmine uses `gf_vcap_bind_to_layer` behind the `unbind` option.
- Hand-back: when HmiMain shows cid 28 (camera / other video), L1 is returned, the matrix
  put back only if it is still the one written, capture re-bound; L1 taken again ~1.5 s
  after cid 28 leaves.
- Flip: write L1DA = buffer offset, set DCM2.RUF, wait until RUF reads 0 (vsync), then ack.
  Flip thread at RR priority above the HMI, below the audio threads.

### aacarmine (this branch)

```
aacarmine dump [log]                          read-only: BARs + display-0 regs 0x000..0x1ff
aacarmine pattern <s> [w=800|1280] [unbind] [matrix] [log]
```
Without a console: put `AACARMINE.TXT` on the stick root next to `AAP/` with one line,
e.g. `dump` or `pattern 5 unbind matrix`. The installer (copie_scr.sh) runs it once from
/tmp before installing anything, logs to `AALOGS/aacarmine.txt`, writes
`AACARMINE_RUN/EXIT` into AAINSTALL.TXT and renames the trigger to `AACARMINE.DONE`.
Unknown words in the line -> not run (`AACARMINE_BAD_LINE`). The installer splash is on
screen at that moment: if it hides L1, the log is still the result.
`pattern` allocates one gf surface, fills UYVY colour bars with a white frame, points L1 at
it for <s> seconds and writes back every register it touched (also on SIGINT/SIGTERM).
It writes L1M (L1C + stride), L1DA, +0x38 and DCM2 RUM|RUF, waits for RUF to clear, and
refuses to write anything if HDP at +0x08 does not match the display width (exit 6).

## HMI coexistence

HmiMain still owns layer 26 / cid 28 for the reverse camera, DVD/TV and our own step-A path.
- While AA is in front and no other video is wanted: L1 is ours (capture unbound).
- When HmiMain shows cid 28 for something else (reverse gear, PDC camera, video source):
  give L1 back immediately (restore L1DA/L1M, bind capture), take it again ~1.5 s after cid
  28 leaves. Detection options: our plugin already sees the HMI state (camera guard in
  AAPlugin.so); a hook on `lmgrShowDisplayables` is not needed if the
  plugin's camera guard and AA focus events are enough. Start with the plugin signals.
- Always restore on exit / crash: a supervisor (cicaalive) restores the saved registers if
  the flip process dies.

## Risks / open questions

- L1M/L1DA/DCM2 values not yet run by us:
  `aacarmine dump` first, then `pattern`.
- The vcap driver may rewrite L1DA every capture frame even when unbound -> needs `unbind`;
  check the "L1DA overwritten" log lines of `pattern`.
- Watchdog: HmiMain and other supervised processes can reset the CIC if blocked.
  Do NOT inspect HmiMain with `pidin` (it resets the unit). aacarmine never touches HmiMain.
- PCI master writes from the DM642 into BAR2: needs the DSP's PCI window mapped onto the
  Carmine BAR (DM642 PCI is the host's bridge; confirm which address the DSP sees BAR2 at).
- VRAM bandwidth: 1280x480x2 x 30 fps = 37 MB/s over PCI 33 MHz (~133 MB/s peak, shared with
  the HMI's own traffic) -> fine for 30 fps, tight for 60.
- C13 image: confirm the table offset and the free gap with `dspimg.py` before any patch.
- Layer L1 may be in RGB mode outside video use; `pattern` keeps L1M as it is, so colours may
  be wrong until L1M is understood (that is a finding, not a failure).

## Next steps

1. Car (AACARMINE.TXT): `dump`; `pattern 5`; `pattern 5 unbind`; `pattern 5 unbind matrix`;
   then `w=1280`.
2. Adjust from the logs (L1EM CAOFS, "L1 not ours any more" lines = capture still writing).
3. DSP: locate the decoder output descriptor behind the 0x8197adf4 table (C1A), write the
   wrapper skeleton (forwarding only), get dspload to place it in the gap, prove the image
   still decodes.
4. DSP: UYVY conversion + PCI write of one static frame; then the mailbox and triple buffer.
5. Host flip thread inside the AA session + coexistence with cid 28.

## Findings for the DSP side (2026-12-10, C1A 2363004)

- Disassembly: `python tools/dsp_dis6x.py <addr> <len>` (TI dis6x on the boot-table image,
  absolute addresses). capstone's C64x mode mis-decodes this image (parallel bits, MVKH);
  use dis6x.
- Free memory for our code + .bss: the image's sections end at 0x819f3960 below 0x81ec0000
  (0x81ec0000.. is the vdd/avSync code section itself, e.g. AVPipeReady 0x81f18d94, so the
  earlier "gap at 0x81ec0000" note was wrong). Our block goes at 0x819f7000.
- vdd task (C1A): "vddGetPicture() error=%d" logged at 0x81f1e0b4, "Decoded %d frames, PTS"
  at 0x81f1ff80, "Decoded frame has id = %d" at 0x81f20794, "display (%dx%d), active,
  stream" at 0x81f20b48, avSyncShowFrame at 0x81f19af8/0x81f19c6c. The picture descriptor
  read at 0x81f1e0c8.. (*(ctx+0x40) -> words 2,3,4,11,12,13) is the next thing to name.
- Decoder interface table 0x8197adf4: entries [0..11] + [16..19]; [4] and [6] tail-call
  0x81fa8060 (shared helper), [9] is a command switch (cmplt 5), [1]/[5] are the large ones
  (decode / get-picture candidates).
- DM642 PCI master (layout from TI SPRU581): base 0x01C00000,
  PCIIS +0x08 (status, write-1-to-clear), DSPMA +0x10 (DSP address), PCIMA +0x14 (PCI
  address), PCIMC +0x18 (count bytes << 16 | start: 1 = write to PCI), +0x2c used once.
  Max 0xffff bytes per transfer -> segments (we use 0xF000, or one per row). L2 must be written back (L2WBAR/L2WWC) before a transfer reads SDRAM.
- Host -> DSP addresses: in an H.264 SEI (user_data_unregistered, our own UUID and
  payload), which is why we wrap the decoder API (it sees the bitstream); DSP -> host status can live in VRAM (written by the same PCI path), so no
  host RAM mailbox is needed.

## Implemented chain (v1, 2026-12-10, not run in the car yet)

- DSP `src/aargb` (tools/build.py -> `aargb.bin`, 3.5 KB at 0x819f7000): XDM process()
  wrapper. Process slot = interface table entry 8 (IALG 0..7: activate, alloc, control stub,
  deactivate, free, init, moved, numAlloc=200; 8 process, 9 control). The picture is taken
  from outBufs ({numBufs, bufs, bufSizes}) when outArgs[4] (output ID) != 0. Format and
  luma pitch from the plane sizes (overrides: `carmine.txt` = `on <pitch> <fmt>`, fmt 1 =
  4:2:0, 2 = 4:2:2). Inert (plain forward) until a config SEI arrives.
- dspload adds the block as boot-table section 70 and redirects the slot (C1A 0x136310,
  C13 0x134ed0); simulated on the C1A image: 70 sections, slot -> 0x819f7c44, header
  word 3 = 0x8197d760.
- cicaalive (`carmine.inc`, `carmine.txt` = `on`): VRAM buffers, config SEI (every IDR and
  every 2 s), flip thread, status line `CARMINE st ...` every 5 s in cicaalive.log.
- Plugin: `/dev/shmem/aap.cam` while the camera view is up -> L1 given back.

### What the first car run tells (cicaalive.log, logs on)
- `CARMINE surface ... bus ...`: VRAM allocation and bus addresses.
- `CARMINE st ... cfgs=` > 0: the DSP saw the SEI. `calls` grows: wrapper is in the path.
- `outid`, `nbufs/ysz/csz/pitch/fmt`: what the decoder hands out (pitch 0 or fmt 0 =
  picture skipped: set the override in carmine.txt).
- `pcierr`/`pciis`: PCI master result. `seq` grows + `CARMINE first picture` + flips: done.
- (Later: carmine.txt removed, step B with libavc always on; see step C v1 below.)

## Step C: own H.264 decoder on the DSP (libavc port) for 1280 px

Why: the BMW decoder (Margi) caps the picture: SPS total MBs <= 1620 (0x81952814, PAL area;
1280x720 = 3600) and a 720 px wide output frame pool (0x81f148ac; 800 -> "ReEstablishVport:
MEMORY ALLOCATION ERROR only 9 frames allocated", car_logs/v46b/CICDSP26.RUN.TXT). Even the
step-B wrapper would get Margi's 720 px picture. Full screen (1280x480 out of a 1280x720 AA
stream with margins) needs our own decoder.

Source: libavc (Android external/libavc, Apache-2.0), official commit e67b0aa, already in
04_analysis/dm642_research/libavc (with its earlier Margi research). Our files:
- `src/aavc/c64x/ih264_platform_macros.h` (C64x intrinsics: _lmbd, _swap4/_rotl),
  `src/aavc/aavc_arch.c` (generic C kernels), `src/aavc/aavc_ithread.c` (single thread).
- With them all 49 libavc common+decoder files compile for C64x with cl6x
  (`-mv6400 --abi=coffabi --mem_model:data=far --gcc -O3`) without errors: .text 360 KB,
  tables ~100 KB (95 KB of them CABAC). Still needed from outside: __divi/__divu/__remi/
  __remu/__mpyll (TI RTS helpers, no data), memcpy/memset/qsort/snprintf/strnlen (own small
  versions), no assert (NDEBUG), and our own .cinit processing (no C start-up on the DSP).
- `tools/aavc_host` (PC, gcc): the same build on the PC. Real AA capture
  (corpus 9daa52e6..., Android 800x480 Baseline) decodes: 1382 frames, checksum 5ee76d43.

### Memory (measured with aavc_host, peak of libavc's own allocations)
| stream | peak | fixed at create | size dependent |
|---|---|---|---|
| AA 800x480 Baseline | 12.6 MB | 6.5 MB | 6.1 MB |
| iOS 720x270 High, 4 refs | 11.4 MB | 6.5 MB | 4.9 MB |

- Fixed: 256 PPS x 20296 B = 5.2 MB and 32 SPS x 20296 B = 0.65 MB (scaling lists in each).
  AA uses PPS/SPS id 0: MAX_NUM_PIC_PARAMS / MAX_NUM_SEQ_PARAMS down to 4/4 saves ~5.7 MB
  (needs a small libavc patch; ids above the limit are rejected by the parser).
- Size dependent at 800x480: picture buffers 2.18 MB, colocated-MV bank 1.37 MB, display/
  format buffer 0.77 MB, others ~1.3 MB. 1280x720 is 2.4x the area: ~15 MB as is. For AA
  (Baseline, 1 reference, no B frames) the target is 2 padded pictures (~3.1 MB at 1280x720)
  + small state: needs libavc's buffer counts bounded for Baseline, no display copy (convert
  to UYVY strips straight from the decoded picture), no MV bank for B.

### DSP memory map (C1A, from the boot table; dspimg sections)
- 0x00000000..0x00037780 internal L2 used as SRAM by the image (222 KB of 256 KB); CCFG is
  set at run time (0x8199a4a8, 0x81f9eddc). L2 is full: hot code/tables for the decoder
  must reuse Margi's L2 work areas while Margi is not running (the earlier research maps
  Margi's overlays).
- 0x80000000..0x81894300 (24.6 MB): not in the image; run-time buffers (ES rings at
  0x816d7080.., 0x817d7080.., 0x81808400.., 0x81871300..) and vdd's frame pool (~8.3 MB:
  10 x 720x576 4:2:2, or 9 at 800 px).
- 0x81894300..0x819f3960 code/data of the image.
- **0x819f3960..0x81ec0000 (4.80 MB): no reference anywhere in the image** (no MVK/MVKH
  constant, no data pointer). Free for us.
- 0x81ec0000..0x81ff2990 vdd/avSync code and data.
- So: code + tables (~0.5 MB) + 2 pictures at 1280x720 (~3.1 MB) + state fit in the 4.8 MB
  gap only after the trims above; otherwise the decoder's memory must come from vdd's heap
  through XDM algAlloc/memTab.

### Next
1. libavc patch (kept in `patches/`, applied by tools/build.py): small PPS/SPS limits, Baseline
   buffer bounds; measure again with aavc_host (target < 4 MB at 1280x720).
2. A 1280x720 Baseline test stream (libavc's own encoder, built on the PC) for aavc_host.
3. DSP link of the whole decoder at 0x819f7000 (with our memcpy/memset, cinit, RTS helpers)
   and an XDM IALG/IVIDDEC front end in the slots of the 0x8197adf4 table.
4. Cycle count: run aavc_host-like decoding in TI's simulator? (not in cgt 7.4) -> first real
   number comes from the DSP status block (decode us per picture).

### Trims applied (patches/libavc-e67b0aa-*.patch, applied to a copy by tools/libavc_tree.py)
- SPS/PPS limits 32/256 -> 4/4 (ids above rejected): -0.2 MB.
- Film-grain SEI skipped and its tables cut to 1 interval (constant defined twice:
  common/ih264_defs.h and decoder/ivd.h, both must change or structs differ between files):
  every `sei` copy (inside each of 256 pic_buffer_t, plus 32 SPS slots) was 20 KB.
- Result on the AA 800x480 capture: same checksum 5ee76d43, peak **6.89 MB** (was 12.6).
  Left at 800x480: pictures 2.18 MB, MV bank 1.37 MB, display 0.77+0.85 MB, bits 0.25 MB.

### 1280x720 measured (after the trims)
Test stream: AA capture decoded, scaled to 1280x720, re-encoded Baseline/CAVLC, 1 ref, no B
(libavc's own encoder built on the PC with gcc, generic kernels). aavc_host: 148 frames OK.
Peak **15.4 MB**:
| block | size | note |
|---|---|---|
| pictures (u1_pic_bufs = 3) | 4.84 MB | 1.61 MB each (padded 4:2:0); 2 is the floor |
| MV bank (2 bufs) | 3.30 MB | already at libavc's minimum of 2 |
| coeff data | 2.04 MB | per-frame, size of whole picture |
| frame MB info / slice bufs | 1.84 MB | |
| packed pred info | 1.62 MB | 32 entries per MB |
| dynamic bitstream buffer | 1.38 MB | w*h*3/2; could be capped (~0.5 MB) |
| rest | ~0.4 MB | |

Conclusion: even with 2 pictures and a capped bitstream buffer libavc needs ~12 MB at
1280x720 because it keeps whole-frame side buffers (it parses a frame, then reconstructs).
That does **not** fit the 4.8 MB free gap. Options:
1. Take the memory from vdd's frame pool (~8.3 MB, 0x80000000..0x81894300 area) while AA
   runs: Margi is not decoding then. Needs the pool's exact address range from vdd (algAlloc
   / memTab path).
2. Lower size: 1280x480 coded directly (AA allows only 800x480, 1280x720, 1920x1080;
   1280x720 with margins is the way to get 1280 px wide), so not an option for AA.
Next step: find vdd's pool base/size in the image and how XDM algAlloc hands memory out.

### Further trims (same pixels: aavc_host output compared byte for byte)
- `row-buffers-*`: with one core libavc reconstructs every MB group right after parsing it
  (ih264d_decode_recon_tfr_nmb); the coefficient, packed-prediction and MB-info buffers are
  restarted after each group and sized for 4 MB rows instead of a frame. 720p: -5.0 MB.
- Decoder run in IVD_DECODE_FRAME_OUT (no display delay: AA Baseline has no reordering):
  2 pictures instead of 3 and a 1-entry slice ref map. Also outputs the last 2 frames that
  display mode kept back. 720p: -3.2 MB. aavc_host uses it (AAVC_DISPLAY_OUT=1 for the old
  mode); frames identical in both modes (800x480 300 frames, 1280x720 148 frames).
- `bitstream-cap`: dynamic bitstream buffer max 512 KB (larger access units are truncated by
  libavc itself, buflen = MIN(buflen, buf_size - 8)).

| stream | peak now (PC, 64-bit pointers) |
|---|---|
| AA 800x480 | 3.63 MB |
| 1280x720 Baseline | 6.75 MB: 2 pictures 3.23, MV bank 1.62, bitstream 0.52, coeff 0.40, slice map 0.32, rest 0.66 |

### Memory plan for 1280x720 on the DSP
- vdecHeap is 12800 KB (dm642_research PROGRESS, CreateDecoder failure log). Margi's memTabs
  and vdd's frame pool (~8.3 MB, "only 9 frames allocated" at 800) come out of it, so with
  the pool in place ~4.2 MB are left for the decoder memTabs.
- Fits without touching the pool: code + tables (~0.5 MB) and the 2 pictures (3.23 MB) as
  static buffers in the free 4.8 MB gap; the rest (~3.3 MB) through our IALG alloc memTabs in
  vdecHeap instead of Margi's.

## Step C v1: libavc in place of Margi for AA (always on, no setting)
Chain:
- cicaalive (carmine.inc): always (carmine.txt removed; the installer deletes an old one) -> config SEI flag 1 and a second SEI
  "AAP1 <n> <hex>" with SPS/PPS (start codes) taken from the avcC (BMW path gets the avcC
  out of band, libavc needs them in band). No SPS/PPS SEI possible -> flag 0 (BMW decoder).
- DSP block (aargb.bin, ~490 KB: aargb + libavc + our glue, one boot-table section at
  0x819f7000, dspload unchanged apart from the size limit 0x89000):
  - first call: aavc_boot() zeroes .bss/.far, runs .cinit (no C start-up), starts a free
    DM642 timer at CPU/8;
  - avc mode: the access unit in the input buffer (4-byte lengths) is rewritten in place to
    start codes and decoded by libavc on its own 64 KB stack (0x81eb0000..0x81ec0000); memory
    from a bump arena 0x81a80000..0x81eb0000 (4.19 MB). outArgs: [1] = 0, [2] = bytes,
    [4] = 0 ("used, no picture", assumed layout). BMW decoder not called;
  - picture -> crop/centre to the host size -> UYVY 8 rows -> PCI to VRAM (also for Margi
    pictures now: no full-frame staging buffer any more).
- Status block v2 (cicaalive log "CARMINE avc ..."): state (1 created, 2 SPS taken, < 0
  error), libavc error, coded size, calls, pictures, decode us (last/max/avg), conversion+PCI
  us, arena peak, malformed inputs, SPS SEIs seen.

Checked on the PC (tools/aavc_host/aavc_dsp_host: the same aavc_dsp.c fed NAL by NAL in AVC
format, SPS/PPS through the SEI path): same pictures as plain libavc on the AA capture
(1384, 213fea48), a second AA capture and the 1280x720 stream. Arena peak on the PC (64-bit
pointers): 3.93 MB at 800x480 (fits 4.19 MB), 8.0 MB at 1280x720 (does not: needs vdecHeap).
dspload patch run on the PC against the C1A image: 70 sections, block intact, slot
0x8197d760 -> aa_process, original kept in the header, nothing else in the gap.

Not known until the car: the format of process()'s input buffer (assumed: one access unit,
4-byte lengths; else "bad" counts up and nothing is decoded), what vdd does when the decoder
reports no picture for every call, the stack depth of libavc, real decode time.
First car test: AA at 800x480, read the CARMINE avc lines.

### Required next: C64x kernels (decided 2026-12-11)
Our generic libavc build uses almost no C64x packed arithmetic (dis6x counts: add2 42,
mpyu4 13, packl4 22, dotpu4 4) and runs everything from SDRAM. The BMW decoder already loads
the DSP to ~67 % at 800x480. So: profile, rewrite the heaviest libavc kernels with C64x intrinsics (own code,
selected through aavc_arch.c, each checked byte-exact on the PC), then hot code/tables in L2.

#### C64x kernels: first two (inter-prediction)
PC profile (tools/aavc_host/sampler.c + profile.py; gprof gets no samples on mingw), 800x480
stream, 1384 frames: inter_pred_chroma 24 %, inter_pred_luma_copy 9 %, fmt_conv_420sp_to_420p
5 %, then deblocking, CAVLC and boundary strength spread at 1-2 % each.
- `src/aavc/c64x/aavc_c64x_inter.c`: chroma bilinear (4 output bytes per step with MPYU4,
  16-bit lanes) and luma copy (64-bit loads/stores). Selected in aavc_arch.c with AAVC_C64X
  (always on in the DSP build).
- `aavc_c64x_intrin.h`: the intrinsics in plain C on the PC.
- Check: `python tools/aavc_host/build_host.py --test` (206600 cases, byte-exact) and
  `--c64x` full decode: same checksums as generic (213fea48 800x480, 708e9351 720x270).
- `src/aavc/c64x/aavc_c64x_luma.c`: all 15 luma quarter-pel positions. 6-tap horizontal with
  DOTPSU4, vertical in 16-bit lanes (ADD2/SUB2), 2-D centre on 16-bit intermediates with
  DOTP2/MPY2 in a local buffer (not pu1_tmp), quarter-pel averages with AVGU4. Reads up to 3
  pixels past the generic filter's reach (inside the reference padding).
- Test: 233600 kernel cases byte-exact; full decode equal to generic on 5 streams (800x480,
  720x270, 720x576). DSP build: 0 warnings, aargb.bin 493120 B.
- `aavc_c64x_deblk.c`: deblocking, luma and chroma, horizontal and vertical edges, bS 4 and
  bS < 4 (MBAFF variants stay generic). Four samples per word, decisions as byte masks
  (SUBABS4/CMPGTU4/XPND4), arithmetic in 16-bit lanes; vertical luma edges through a 4x4 byte
  transpose, vertical chroma edges two rows per word (Cb,Cr,Cb,Cr).
- `aavc_c64x_itrans.c`: 4x4 inverse quantisation + transform + reconstruction, luma, chroma
  and DC-only. Keeps generic's 16-bit intermediates; (x+32)>>6 done without overflow.
  8x8 (High profile) stays generic.
- Test: 713600 kernel cases byte-exact (deblocking: 62579 of 80000 cases really filter);
  full decode equal to generic on 5 streams. DSP build 0 warnings, aargb.bin 500416 B.
- `aavc_c64x_intra.c`: intra 16x16 (vertical, horizontal, DC, plane), 4x4 (vertical,
  horizontal, DC), chroma (vertical, horizontal, plane) and picture padding (64-bit stores;
  plane rows in 16-bit lanes).
- Test: 1025600 kernel cases byte-exact; full decode equal to generic on 5 streams. DSP build
  0 warnings, aargb.bin 504512 B.
Not yet measured on the DSP. Left generic: fmt_conv (whole-picture copy to the output
buffer), 4x4 diagonal intra modes, chroma DC, 8x8 transform/intra (High), CAVLC/CABAC.

### Car run 2 (2026-12-11, build without the clock block)
- `AARG v2 first call` arrives (~3 s after the first IDR), then `AARG calls N cfg 0 avc 0`
  for 3000 calls: the config SEI was never found and no "AARG in" line was logged, so the
  input check failed on every call: the descriptor layout {numBufs, bufs, bufSizes} was wrong.
  TI XDM's XDM_BufDesc is {bufs, numBufs, bufSizes}. Fix: both orders recognised (desc_of),
  raw descriptor words logged for the first 3 calls ("AARG raw"), the BMW decoder still gets
  the caller's own pointers.
- Only 1 picture buffer in VRAM (surfaces 1, 2 came from system RAM); DSP load 62-100 %
  with the BMW decoder; resyncs as before (Margi path).

### Output to VRAM: unchanged strips are not sent (2026-12-06)
- Per VRAM buffer, a hash of the source samples of each 8-row strip; a strip whose hash is
  the one already in that buffer is neither converted nor PCI-written. Table reset when the
  geometry/session/buffer changes or after a PCI error; every 64 pictures a buffer is sent
  whole. AA screens change little between frames, so most strips should be skipped.
- UYVY conversion four pixels per step (aargb_conv.c, UNPKLU4/UNPKHU4/PACKL4).
- Status words 40/41 (strips sent / unchanged), also in the "AARG calls" DSP line and the
  host "CARMINE avc" line. Tests: tools/aavc_host/conv_test.c (conversion byte-exact, hash
  changes on any changed sample).

### L2 for the decoder: what is known (2026-12-06)
- Whole-image scan of MVK/MVKH address pairs into internal RAM:
  - 0x01ce00..0x02ec80 (73 KB, no image section): referenced by Margi (0x8194..0x819c), by
    vdd/demux (0x81ef..0x81f1) and by audio code (0x81f39934 -> 0x1f400). Shared by several
    tasks: NOT free, not even with save/restore around our process() (a task switch in the
    middle would see our data).
  - Margi's code overlays inside it (0x23780 +0x5620, 0x33500, 0x34a00, 0x31f80, 0x30980,
    0x35380, 0x1ce00): only the overlay loader (video task) and Margi use those ranges; they
    are the candidates to borrow while libavc decodes (copy in, restore after).
  - 0x037780..0x040000 (34 KB): 5 references only (0x393d8, 0x3e800, 0x3ff80, 0x3ffe8,
    0x3fffc). Free SRAM or L2 cache depending on CCFG.L2MODE, set at run time.
- Probe added: first call logs "AARG CCFG / L2WBAR / MAR128". Next car log decides:
  L2MODE 0 (no L2 cache): SDRAM code runs from L1 only, so hot libavc kernels in L2 SRAM
  (overlay ranges, restored after) are the big win; L2MODE != 0: the top of L2 is cache and
  the win is smaller (mostly tables and the MC/deblocking working rows).

### No copy of the decoded picture (2026-12-06)
- libavc patch `no-fmt-conv`: `ih264d_format_convert` returns at once when `aavc_no_fmt_conv`
  is set (aavc_dsp.c sets it; the PC harness of plain libavc keeps 0). libavc's output buffer
  is a 64-byte dummy it never writes.
- aavc_dsp hands aargb the display picture in place (`s_disp_frame_info`: Y, Cb/Cr
  interleaved, own pitches); aargb converts 4:2:0 semi-planar (fmt 3, conv_row_sp) straight
  to UYVY strips. Saves the whole-picture copy (5 % on the PC profile) and 0.55 MB of arena.
- Check: aavc_dsp_host checksums unchanged (213fea48 800x480, 6c887219 720x270).
- Strip hash: was rotate-xor (linear: two equal changes 256 B apart cancelled); now with a
  multiply per step; conv_test checks that case. The car build of 6501f43 still has the
  linear hash (worst case: a strip refreshed only by the 64-picture full send).

### C64x kernels in internal L2 (2026-12-06, test switch, off by default)
- aargb.cmd: section `.aavc_l2` (all aavc_c64x_*.obj .text, 0x3f40 B) loaded in our block,
  run address 0x00023780 = Margi's largest code overlay area (0x5620 B). That range is below
  image sections at 0x30980, so it is SRAM whatever CCFG says.
- With `dspl2.on` in the AAP folder (config SEI flag bit 1): around each libavc decode,
  aavc_dsp.c saves Margi's 16 KB there, copies the kernels in, writes back/invalidates
  L1D and invalidates L1P over the range, decodes, then puts Margi's bytes back (same
  cache steps). Only the video task uses that overlay area (overlay loader in vdd + Margi),
  and our decode runs in that task in place of Margi.
- Without the switch, the function pointers are moved to the load copy in SDRAM (kernels
  are position independent: checked in the disassembly, no absolute code addresses, no
  calls out, no switch tables).
- DSP log: "AARG kernels in L2 on/off". Compare "us avg/max" with and without the file.

### Car run 3 (2026-12-11): config seen, libavc got nothing
- `AARG cfg ... flags 3` and libavc created 800x480 (descriptor fix works), but every input
  was rejected (`bad` = all input calls, avc calls 0): the DSP's framework hands process()
  one bare NAL unit per call (no start code, no length: "67 42 80 1f..." = the SPS).
- aavc now takes AVC (4-byte lengths), Annex B, or one bare NAL (copied behind a start code
  into 256 KB reserved at the top of the arena). PC: same checksum fed bare NALs (RAWNAL=1).
- Calls alternate input-only / output-only descriptors (raw 0/1/2): output-only calls still
  go to the BMW decoder.

### Car run 4 (2026-12-11): libavc decodes, cicaalive crashes at the first L1 take
- `AARG first picture to VRAM` (25 ms for the IDR): the bare-NAL fix works.
- cicaalive: `CARMINE first picture from the DSP (seq 1)` then `CRASH sig=11 addr=0xffffffff`,
  before "L1 taken": in cm_take, i.e. gf_vcap_bind_to_layer with the handle attached in
  main and used in the flip thread (first time this path ran in the car).
- Now: cm_thread attaches/detaches gf_vcap itself; log lines before each step of the take
  and at the first flip; the crash line also gives the faulting pc.

### Car run 5 (2026-12-11): gf_vcap_bind_to_layer(-1) is the crash
- `CARMINE take: capture unbind` then `CRASH sig=11 addr=0xffffffff pc=0x080426bc`: the return
  address of the gf_vcap_bind_to_layer(vcap, -1) call, also with the handle attached in the
  flip thread. Capture is now left bound (vcap.on brings the old behaviour back); L1DA is
  written at every flip and a foreign write is logged ("L1DA ... written by someone else").

### Fast switch (2026-12-07, fastswitch.on, off by default)
- Leaving AA (focus loss, MENU...) while the session runs: the plugin only hides layer 26 and
  writes /dev/shmem/aap.park; cicaalive gives L1 back as for the camera. IBA, cicaalive, the
  DSP session and libavc keep running. Coming back: layer 26 on, park flag removed,
  cicaalive takes L1 at the next picture. AA exit / session end stops everything as before.
- Plugin log: "hide only (fast switch)", "fast switch: AA hidden / shown again".

### Car run 6 (2026-12-12): capture left bound -> black; fix from the CarPlay port's method
- No crash, L1 taken, libavc 40 pictures, but `L1DA ... written by someone else` ~5/s: the
  bound capture flips L1 back to its own buffers -> black. Then `buffer return TIMEOUT`, end.
- gf_vcap_bind_to_layer's second argument is a layer handle (libgf read 0xffffffff from -1).
  Unbind now: bind to a stand-in layer {display struct with index 0 at +48, layer -1}, then
  gf_vcap_update(vcap, 0). Bind back: L1 from gf_layer_attach(disp, 1, passive) (stand-in
  {display 0, layer 1} if that fails) + gf_vcap_update, 3 tries.
- Between pictures L1M.L1C / L1DA are re-asserted if someone else wrote them (logged).
- Fault/SIGTERM/exit: registers and capture put back (cm_emergency). vcapoff.on keeps the
  capture bound (old behaviour).
