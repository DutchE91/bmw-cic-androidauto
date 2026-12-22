# CIC FULL11f: Android Auto on the CarPlay port's picture route, one build for all known CIC HIGH versions

A complete, separately built variant of AAPlugin for the BMW CIC HIGH, kept here as **source for reference and
cherry-picking**. It does not replace or change anything outside `contrib/cic-full11`.

It started from AAPlugin 1.1.2 and took code from `beterFlowControl` up to 2026-12-21 and from the CarPlay port
(bmw-cic-mmi). It is **not** rebased onto the current `beterFlowControl` head (loader split, `libaahmi`, B0909 Build 84).

No binaries, certificates, keys, BMW firmware or DSP images, third-party source trees or car logs are in this folder.

## What it does

| Area | What | Where |
|---|---|---|
| Picture | 1280x720 stream, top 1280x480 shown 1:1 on Carmine layer L1 through `libcicplay`'s RGB route | `src/libcicaa/aa_video_cpl.c`, `src/plugin/AAPlugin.cpp` (`cpl_*`) |
| HmiMain versions | 22 profiles; the plugin recognises the build itself and calls no address it has not checked | `src/plugin/iba_profiles.h`, `cic_builds.h` |
| DSP images | 5 DM642 images: 2356132, 2363004, 2362340, 2362232, 2026684 | `decoder/`, `src/cpldspload/dspload.c` |
| Decoder | P3b: CAVLC slice parsing in C for c64avc, packed two-load VLC lookup, hot loops in L2 | `decoder/patches/` |
| Camera / PDC | AA gives the screen to the reverse camera, PDC or night vision, and comes back by itself | `src/plugin/cic_camguard.h`, `aa_screen.h` |
| TUI video guard | HmiMain's own video request is dropped while AA runs | `src/plugin/cic_extras.h` |
| GPS | position with speed, course and altitude to the phone | `src/plugin/cic_extras.h`, `src/libcicaa/aa_core.c` |
| Leaving AA | BACK held for 0.8 s and let go opens the BMW main menu; the session, sound and decoder go on | `src/plugin/aa_screen.h`, `aa_hardkeys.h` |
| No picture | the display is started again, at most four times, then the plugin page opens | `src/plugin/AAPlugin.cpp` (`aa_poll_thread`) |
| Phone link | the faster AES-GCM of `beterFlowControl`, checked against the old one before each session | `src/libcicaa/cicaa_gcm*` |
| Sound | BT Audio, or AA Audio through the music DSP | `src/aadsp/aadsp.c`, `src/plugin/aa_dspaudio.h` |
| USB | recovery of a stuck io-usb and reconnecting by itself | `src/libcicaa/aa_usb_recover.c` |
| UI | 19 languages, following the CIC's own language | `src/plugin/aap_i18n.h` |
| Installer | one transaction with backups; a failed or interrupted installation is rolled back | `installer/` |

### BACK in FULL11f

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
| `fastcrypto.off` | the faster AES-GCM |

`hardkeys.on` is off by default and lets NAV, CD/MEDIA and TEL work Android Auto. Autoconnect is a button on the plugin page.

## What has been tested

**In the author's car** (E90, C13, HmiMain B1009-500-1019C, DSP image 2356132):

- the P3b decoder, since FULL7;
- with FULL11d: AA returning after PDC (3 of 3), the fast AES-GCM, AA Audio, 28 to 29 fps. The first picture took 32.6 s,
  of which 24 s was waiting for the CIC's USB;
- FULL11f: the author reports that everything works, on 2026-12-22. No logs were collected, so there are no measurements, and it
  is not known whether the repeated main menu jump was ever needed. FULL11d's BACK had failed in 5 of 6 tries.

**Not tested in a car:**

- every other HmiMain version, and the other four DSP images. Their address tables were only compared with upstream's and the
  CarPlay port's;
- the TUI video guard on other builds, and the installer's rollback on a real CIC (only simulated on a PC).

**On a PC:** `tools/test_screen.ps1` compiles `aa_screen.h` itself and replays leaving and returning against a model of
HmiMain (83 checks, 9 deliberately broken variants are all caught). `tools/sim_installer.py` plays the installer with
stubbed CIC commands. `tools/cryptotest` runs the built SH-4 crypto code in an emulator (last run for FULL11d; the crypto
code has not changed since).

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

Repeat for the other images; their output is called `h264blob_<image>.bin`. Built from this folder, all five gave the files on the stick. Only 2356132 has run in a car:

| Image | sha256 of the blob |
|---|---|
| 2356132 | `facdf8f5dc4e8aa0c12692d6ca95a7dc78ec24a0ca9169d333c8866131552f7e` |
| 2363004 | `9a5af60dbf9633c8255f742e5a6fa52db6cd60fef73881dffc7b001242b2c6b6` |
| 2362340 | `9a6d193e5c38a3897527b8da98bd536461aff442e5dca8f84ecf5e20e497d7e4` |
| 2362232 | `e5bda9f06f4c636029369c6a6ff3f61647c0239cda6463c03001b3b15fb97f93` |
| 2026684 | `d1ce8e7b916d957929854e93466391986048f3244f54474d3ad470beaff230f5` |

### The stick

| Folder | Content |
|---|---|
| root | `copie_scr.sh`: `installer/copie_scr.plain.sh`, encoded with `tools/encdec_sh.py` (`build.py` does this) |
| `AAP/` | the output of `build.py` |
| `AAVIDEO/` | `installer/aavideo_install.sh` as `install.sh`, the blobs, `dspload` (`tools/build_cpldspload.py`), and from the CarPlay port's own build: `libcicplay.so`, `cicaalive`, `auxsrc` |
| `AAPSET/`, `AAVSET/` | switches |

The stick used in the car still carries two older prebuilt files in `AAP/`, `cicaalive` (`e1f2260b...`) and `dspload`
(`65d0de72...`); the ones `build.py` makes from this source are not byte-identical to those and were not run in the car.
The other files `build.py` puts in `AAP/`, and `copie_scr.sh`, come out byte-identical to the FULL11f stick.

The blob, `libcicplay.so` and its `cicaalive` belong together. Add your own head-unit certificate as `AAHU.CRT` and
`AAHU.KEY`; never publish those.

## Licences

- Plugin, libcicaa, cicaalive, aadsp, dspload, tools: PolyForm Noncommercial 1.0.0, as this repository (`LICENSE.md`, `NOTICE.md`).
- `decoder/`: GPL-3.0, as c64avc (`src/c64avc/LICENSE`).
- `installer/aavideo_install.sh` was adapted from the CarPlay port's installer, and `cic_camguard.h`, `cic_builds.h`,
  `ptt_scan.h`, `mfl_roller.h` and `tui_key_scan.h` contain or follow its plugin code. That part of the port is GPL-3.0.
  Please check this combination before moving any of it into the main tree.
- mbed TLS 3.6.7: Apache-2.0, not included.
