# Step B: AA video straight into Carmine VRAM (no HMI DVD video path)

Status: design + first host-side test tool (`src/aacarmine`). Nothing car-proven yet.
All code here is our own. The third-party CarPlay plugin (cic_cpl-2026.12.9) was studied
only for behaviour (research_notes/cpl-2026.12.9-re.md); none of its code, blobs
(`h264blob*.bin`) or binaries are used or copied.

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
- Registers (display 0, offsets from display base):

| Reg | Offset | Source | Use |
|---|---|---|---|
| DCM1 | 0x100 | MB8629x layout, unverified | display control |
| DCM2 | 0x104 | MB8629x layout, unverified | bit 0 RUF: latch layer regs at next vsync |
| L1M | 0x030 | MB8629x layout, unverified | L1 mode (YUV/RGB, stride) |
| L1DA | 0x034 | MB8629x layout, unverified | L1 display address (flip) |
| L1EM | 0x120 | devg-carmine.so (pair 0x120/0x124) | L1 extended mode |
| L1WX/WY | 0x124 | devg-carmine.so | L1 window position |
| L1YCR0/1, L1YCG0/1, L1YCB0/1 | 0x1e0..0x1f4 | devg-carmine.so `carmine_update_l1_matrix` (0x1bc + 36..56) | YC->RGB matrix |

  BT.601 limited matrix: YCR 0x0000012b 0x01f00198, YCG 0x079c012b 0x01f0072f,
  YCB 0x0204012b 0x01f00000.
- Flip: write L1DA = buffer offset, set DCM2.RUF, wait until RUF reads 0 (vsync), then ack.
  Flip thread at RR priority above the HMI, below the audio threads.

### aacarmine (this branch)

```
aacarmine dump [log]                          read-only: BARs + display-0 regs 0x000..0x1ff
aacarmine pattern <s> [w=800|1280] [da=<hex>] [unbind] [matrix] [log]
```
`pattern` allocates one gf surface, fills UYVY colour bars with a white frame, points L1 at
it for <s> seconds and writes back every register it touched (also on SIGINT/SIGTERM).
It refuses to write if the L1DA candidate does not hold a VRAM-looking value (exit 6).
`da=` lets us retarget the address register after reading a dump in the car.

## HMI coexistence

HmiMain still owns layer 26 / cid 28 for the reverse camera, DVD/TV and our own step-A path.
- While AA is in front and no other video is wanted: L1 is ours (capture unbound).
- When HmiMain shows cid 28 for something else (reverse gear, PDC camera, video source):
  give L1 back immediately (restore L1DA/L1M, bind capture), take it again ~1.5 s after cid
  28 leaves. Detection options: our plugin already sees the HMI state (camera guard in
  AAPlugin.so); a hook on `lmgrShowDisplayables` like the CarPlay plugin is not needed if the
  plugin's camera guard and AA focus events are enough. Start with the plugin signals.
- Always restore on exit / crash: a supervisor (cicaalive) restores the saved registers if
  the flip process dies.

## Risks / open questions

- Register offsets L1M/L1DA/DCM2 not verified on the CIC: run `aacarmine dump` first (with AA
  video on and off) and compare which word changes with the capture buffers.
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

1. Car: `aacarmine dump` with AA video showing and not showing; `aacarmine pattern 5`, then
   with `unbind`, then `matrix`, then `w=1280`.
2. Fix the register table from the dumps; add an L1M/stride write once known.
3. DSP: locate the decoder output descriptor behind the 0x8197adf4 table (C1A), write the
   wrapper skeleton (forwarding only), get dspload to place it in the gap, prove the image
   still decodes.
4. DSP: UYVY conversion + PCI write of one static frame; then the mailbox and triple buffer.
5. Host flip thread inside the AA session + coexistence with cid 28.
