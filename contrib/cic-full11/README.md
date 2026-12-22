# CIC FULL11g: Android Auto on the CarPlay port's picture route, one build for all known CIC HIGH versions

A complete, separately built variant of AAPlugin for the BMW CIC HIGH, kept here as **source for reference and
cherry-picking**. It does not replace or change anything outside `contrib/cic-full11`.

**FULL11g has not been in a car yet.** FULL11f, the version before it, works in the author's car (see "What has been tested").

It started from AAPlugin 1.1.2 and took code from `beterFlowControl` up to 2026-12-21 and from the CarPlay port
(bmw-cic-mmi). It is **not** rebased onto the current `beterFlowControl` head (loader split, `libaahmi`, B0909 Build 84).

No binaries, certificates, keys, BMW firmware or DSP images, third-party source trees or car logs are in this folder.

## What it does

| Area | What | Where |
|---|---|---|
| Picture | 1280x720 stream, top 1280x480 shown 1:1 on Carmine layer L1 through `libcicplay`'s RGB route | `src/libcicaa/aa_video_cpl.c`, `src/plugin/AAPlugin.cpp` (`cpl_*`) |
| HmiMain versions | 22 profiles; the plugin recognises the build itself and calls no address it has not checked | `src/plugin/iba_profiles.h`, `cic_builds.h` |
| DSP images | 5 DM642 images: 2356132, 2363004, 2362340, 2362232, 2026684 | `decoder/`, `src/cpldspload/dspload.c` |
| Decoder | P3b: CAVLC slice parsing in C for c64avc, packed two-load VLC lookup, hot loops in L2. New in FULL11g: upstream's C64x linear assembly for residual blocks and ue(v), and its strip copy for skipped macroblocks, adapted to this decoder's bit reader | `decoder/patches/` |
| Camera / PDC | AA gives the screen to the reverse camera, PDC or night vision, and comes back by itself | `src/plugin/cic_camguard.h`, `aa_screen.h` |
| TUI video guard | HmiMain's own video request is dropped while AA runs | `src/plugin/cic_extras.h` |
| GPS | position with speed, course and altitude to the phone | `src/plugin/cic_extras.h`, `src/libcicaa/aa_core.c` |
| Leaving AA | BACK held for 0.8 s and let go opens the BMW main menu; the session, sound and decoder go on | `src/plugin/aa_screen.h`, `aa_hardkeys.h` |
| No picture | the display is started again, at most four times, then the plugin page opens | `src/plugin/AAPlugin.cpp` (`aa_poll_thread`) |
| Phone link | the faster AES-GCM of `beterFlowControl`, checked against the old one before each session. New in FULL11g: the SH-4 receive kernel and direct TLS record decryption of upstream PR 147 | `src/libcicaa/cicaa_gcm*`, `aa_gcm_*`, `aa_tls_rx.*` |
| Fewer copies | new in FULL11g: records are decrypted straight into the message, the receive buffer is no longer moved up after each frame, and a picture is handed to the video queue instead of being copied | `src/libcicaa/aa_core.c`, `aa_video.c` |
| Sound | BT Audio, or AA Audio through the music DSP | `src/aadsp/aadsp.c`, `src/plugin/aa_dspaudio.h` |
| USB | recovery of a stuck io-usb and reconnecting by itself | `src/libcicaa/aa_usb_recover.c` |
| UI | 19 languages, following the CIC's own language | `src/plugin/aap_i18n.h` |
| Installer | one transaction with backups; a failed or interrupted installation is rolled back | `installer/` |

### New in FULL11g

- **AA Audio leak** (upstream PR 151): `dspipc_destroy` gets the handle itself. This car's log showed `destroy rc=5` before the fix.
- **SH-4 AES-GCM and direct TLS receive** (upstream PR 147), on top of this build's two selectable AES-GCM copies. The assembler is
  used only after it gave the same as mbed TLS in its self-test. PR 147's assembly of pictures inside the shared ring and its
  `cicaalive` changes are not taken over: here `libcicplay.so` owns that ring.
- **C64x CAVLC** (upstream): blocks the assembly cannot finish (long escapes, the last bytes of a slice, 8x8 transform) are parsed
  again by the P3b C code.

`cicaa.log` names the kernel in use at each connection and every 300 pictures how much was decrypted directly, the time per byte and
the copies. `plugin.log` names the decoder.

### BACK, since FULL11f

Until FULL11d the main menu opened while BACK was still held. HmiMain then took the release as "page back" and showed the
AA page again. Now the key hook (`CTerminalUIInputHandler::handleKeyCode`) keeps both the press and the release from
HmiMain while AA is on screen, and acts on the release, however long BACK was held:

- under 0.8 s: Android Auto's BACK;
- 0.8 s or longer: BMW main menu.

If HmiMain still returns to the AA page within 1.5 s, the main menu is opened once more, and AA then waits for the user.
Without the hook, the page's own key events do the same work.

### Switches

An empty file in `AAPSET/` on the stick; the installer copies it to `/mnt/hbdebug/aap` and removes the ones that are gone.

| File | Turns off |
|---|---|
| `camguard.off` | camera / PDC guard |
| `tuiv.off` | TUI video guard |
| `gpsraw.off` | GPS speed, course, altitude |
| `roller.off` | steering-wheel scroll wheel |
| `ptt.off` | voice button for Google Assistant (off = BMW voice control) |
| `focus.off` | page shown / hidden events |
| `tuikeys.off` | iDrive keys from the TerminalUI parcel on 2010 builds |
| `usbrec.off` | USB recovery and reconnecting |
| `aadsp.off` | AA Audio through the music DSP |
| `fastcrypto.off` | the faster AES-GCM (and with it the SH-4 kernel) |
| `sh4crypto.off` | the SH-4 assembler kernel (off = the C code of FULL11f) |
| `zerocopy.off` | direct decryption and handing pictures over (off = the copies of FULL11f) |

The decoder has its own way back: an empty `AAVSET/p3bblob.on` installs FULL11f's decoder from `AAVIDEO/alt_p3b/`.

`hardkeys.on` is off by default and lets NAV, CD/MEDIA and TEL work Android Auto. Autoconnect is a button on the plugin page.

## What has been tested

**In the author's car** (E90, C13, HmiMain B1009-500-1019C, DSP image 2356132):

- the P3b decoder, since FULL7;
- with FULL11d: AA returning after PDC (3 of 3), the fast AES-GCM, AA Audio, 28 to 29 fps. The first picture took 32.6 s,
  of which 24 s was waiting for the CIC's USB;
- FULL11f: the author reports that everything works, on 2026-12-22. No logs were collected, so there are no measurements, and it
  is not known whether the repeated main menu jump was ever needed. FULL11d's BACK had failed in 5 of 6 tries.

**Not tested in a car:**

- FULL11g itself: the SH-4 kernel, the direct receive path, the C64x decoder and the AA Audio fix;
- every other HmiMain version, and the other four DSP images. Their address tables were only compared with upstream's and the
  CarPlay port's;
- the TUI video guard on other builds, and the installer's rollback on a real CIC (only simulated on a PC).

**On a PC:** `tools/test_screen.ps1` compiles `aa_screen.h` itself and replays leaving and returning against a model of
HmiMain (83 checks, 9 deliberately broken variants are all caught). `tools/sim_installer.py` plays the installer with
stubbed CIC commands. For FULL11g:

- `tools/cryptotest` runs the built SH-4 crypto code, with the assembler kernel in use, in an emulator and compares it with Windows' own
  AES-GCM: 14,316 checks, sealing and opening, in place, all alignments, one wrong bit refused. Opening 16 KB takes 118.7 instructions
  per byte instead of 190.3; that is not a measurement of time on the CIC;
- `tools/rxtest` runs the real `aa_core.c` and `aa_video.c` in the same emulator on random messages, fragments, records and chunk sizes, for
  every combination of the switches: 76 runs on valid data (4,207 messages, 2,105 pictures) all correct, 32 runs with one wrong bit all refused; the deliberate errors in `build_rx.py` are found, except two that a second check makes harmless;
- `decoder/test` compares the whole decoder with P3b on 48 random streams (4,412 pictures, also damaged ones, all equal), and interprets
  the scheduled C64x code of the assembly functions for all five images against its source: 6,000 residual blocks, 6,000 ue(v) codes and 612 strip calls per image, no difference. That says nothing about cache or interrupts on the real DSP.

## Building

The commands are for Git Bash, from the root of this repository.

### Plugin, libcicaa, cicaalive, aadsp

Needs the QNX 6.3 SH4 toolchain, Python 3.8+ and the `third_party/mbedtls` submodule of this repository (v3.6.7).

```
git submodule update --init third_party/mbedtls
export QNX_HOST=C:/QNX632/host/win32/x86
export QNX_TARGET=C:/QNX632/target/qnx6
python contrib/cic-full11/tools/build.py --out out/full11
```

`tools/build_plugin_only.py <contrib/cic-full11> <out>` builds only `AAPlugin.so`.

### Decoder blobs

`decoder/patches` is a series on top of `src/c64avc` of upstream commit `9e0a398`:

| Patch | What |
|---|---|
| `0001-base-91ef794.patch` | to the c64avc of the CarPlay port's 91ef794, which this decoder was developed on |
| `0002-cavlc-v5.patch` | CAVLC entropy decoding in C, code tables as a generated LUT |
| `0003-p3b-parse-and-timing.patch` | P3b: register bit reader, packed VLC lookup, level and trailing-one shortcuts; optional stage timing |
| `0004-image-2026684.patch` | the CIC 0947B's DSP image, from upstream's shim |
| `0005-c64x-cavlc.patch` | FULL11g: upstream's C64x CAVLC and skip strips on this decoder; leave it out for FULL11f's decoder |

Needs the TI C6000 code generation tools 7.4.24.

```
git worktree add ../c64avc-p3b 9e0a398
cd ../c64avc-p3b
git apply --directory=src/c64avc <repo>/contrib/cic-full11/decoder/patches/*.patch
export TI_CGT=<c6000_7.4.24>
export IMAGE=2356132
python <contrib>/decoder/dsp_build_img.py src/c64avc build_2356132 -DC64AVC_CAVLC_HOT --ldef C64AVC_CAVLC_HOT
python <contrib>/decoder/package.py build_2356132/dsp-c64avc h264blob.bin
```

Repeat for the other images; their output is called `h264blob_<image>.bin`. None of these five has run in a car yet; FULL11f's decoder for 2356132 has:

| Image | sha256 of the blob |
|---|---|
| 2356132 | `52f0363146ddabb685d962c55dc90ad05589c021cdb22b35b5979c11956b718c` |
| 2363004 | `482fbfc92fdf37f663584c56d2a41a0f1f6b3852f92f1990d29fe03cce96a958` |
| 2362340 | `dc7652c1130840623477934770c9375b2d8dffdc37dbfcb591e9e4659319f9be` |
| 2362232 | `14e85e1c7a9dc41e0df7db6aa473ee09ab8d51428cba87e5f9ff78579fca5db4` |
| 2026684 | `97734ee30597c7db342874ee980030ac247feea8b35f1f4c3fcd5d1c3e4dc073` |

### The stick

| Folder | Content |
|---|---|
| root | `copie_scr.sh`: `installer/copie_scr.plain.sh`, encoded with `tools/encdec_sh.py` (`build.py` does this) |
| `AAP/` | the output of `build.py` |
| `AAVIDEO/` | `installer/aavideo_install.sh` as `install.sh`, the blobs, in `alt_p3b/` FULL11f's blobs, `dspload` (`tools/build_cpldspload.py`), and from the CarPlay port's own build: `libcicplay.so`, `cicaalive`, `auxsrc` |
| `AAPSET/`, `AAVSET/` | switches |

The stick used in the car still carries two older prebuilt files in `AAP/`, `cicaalive` (`e1f2260b...`) and `dspload`
(`65d0de72...`); the ones `build.py` makes from this source are not byte-identical to those and were not run in the car.
The other files `build.py` puts in `AAP/`, and `copie_scr.sh`, come out byte-identical to the FULL11g stick.

The blob, `libcicplay.so` and its `cicaalive` belong together. Add your own head-unit certificate as `AAHU.CRT` and
`AAHU.KEY`; never publish those.

## Licences

- Plugin, libcicaa, cicaalive, aadsp, dspload, tools: PolyForm Noncommercial 1.0.0, as this repository (`LICENSE.md`, `NOTICE.md`).
- `decoder/`: GPL-3.0, as c64avc (`src/c64avc/LICENSE`).
- `installer/aavideo_install.sh` was adapted from the CarPlay port's installer, and `cic_camguard.h`, `cic_builds.h`,
  `ptt_scan.h`, `mfl_roller.h` and `tui_key_scan.h` contain or follow its plugin code. That part of the port is GPL-3.0.
  Please check this combination before moving any of it into the main tree.
- mbed TLS 3.6.7: Apache-2.0, not included.
