/* Shared paths and switches. Every component (plugin, libcicaa, cicaalive,
 * dspload) uses only these. Nothing under AAP_DIR is written at runtime except
 * logs (only while AAP_LOGS_ON exists, "Logging" button) and the small mode files of
 * the plugin's buttons (zoom.on / wide.on, later aaaudio.on). */
#ifndef AAP_PATHS_H
#define AAP_PATHS_H
#define AAP_VERSION   "1.1.2-cpl4-full11g"
/* CarPlay-style test build (C13): picture through libcicplay's RGB route on Carmine L1
 * (CarPlay's DSP image, cicaalive and libcicplay from /mnt/hbdebug/cpl, installed by
 * cic_cpl) instead of the IBA/DVD video route + VP1 capture. 0 = original behaviour. */
#define AAP_CPL_STYLE 1
#define AAP_CPL_DIR   "/mnt/hbdebug/cpl"
#define AAP_CPL_LIB   AAP_CPL_DIR "/libcicplay.so"
#define AAP_DIR       "/mnt/hbdebug/aap"            /* HDD: binaries + certificate (installer) */
#define AAP_LOGS_ON   AAP_DIR "/logs.on"            /* exists = logging enabled */
#define AAP_LOGDIR    AAP_DIR "/logs"               /* log files (only when enabled) */
#define AAP_ZOOM_ON   AAP_DIR "/zoom.on"            /* screen mode Left (old Fullscreen, Zoom Mode button) */
#define AAP_CENTER_ON AAP_DIR "/center.on"          /* screen mode Centred: 960 px picture at x 160, CIC menu hidden */
#define AAP_WIDE_ON   AAP_DIR "/wide.on"            /* screen mode Stretched */
#define AAP_RIGHT_ON  AAP_DIR "/right.on"           /* screen mode Right: 960 px picture at the right edge */
#define AAP_FULL_ON   AAP_DIR "/full.on"            /* screen mode Full screen 8:3 (writes full_video.txt + full_geom.txt) */
#define AAP_FULL_TXT  AAP_DIR "/fullscreen.txt"     /* optional "margin_w margin_h dpi" for Full screen */
#define AAP_FULL_VIDEO AAP_DIR "/full_video.txt"    /* written by the plugin in Full screen: replaces video.txt */
#define AAP_FULL_GEOM  AAP_DIR "/full_geom.txt"     /* written by the plugin in Full screen: replaces geom.txt */
#define AAP_AUTO_ON   AAP_DIR "/autoconnect.on"     /* exists = autoconnect (menu button; default off) */
#define AAP_AAUDIO_ON AAP_DIR "/aaaudio.on"         /* exists = AA audio over USB; missing = BT audio */
#define AAP_LIB       AAP_DIR "/libcicaa.so"
#if AAP_CPL_STYLE
#define AAP_LIVE      AAP_CPL_DIR "/cicaalive"
#else
#define AAP_LIVE      AAP_DIR "/cicaalive"
#endif
#if AAP_CPL_STYLE
#define AAP_DSPLOAD   AAP_CPL_DIR "/dspload"
#define AAP_DSP_IMG   AAP_CPL_DIR "/dvd_dm642_cpl.bin"  /* CarPlay's image (RGB route + h264blob) */
#else
#define AAP_DSPLOAD   AAP_DIR "/dspload"
#define AAP_DSP_IMG   AAP_DIR "/dvd_dm642_aa.bin"   /* DSP image patched at install from the car's own copy */
#endif
#define AAP_DSP_ORIG  "/mnt/EFS_RO/DSP/DM642/dvd_dm642.bin"
#define AAP_STOP      "/dev/shmem/aap.stop"         /* RAM: asks cicaalive to stop */
#define AAP_SEED      "/dev/shmem/aap.seed"         /* RAM: entropy chaining (CIC has no /dev/random) */
/* Optional read-only overrides (never created by the plugin): */
#define AAP_KEYMAP    AAP_DIR "/keymap.txt"         /* lines "cic_key android_key" */
#define AAP_VLEAD_TXT AAP_DIR "/vlead_ms.txt"       /* video lead in ms */
/* Video layout requested from the phone: 800x480 stream, AA draws its UI in a 720x360
 * area. width/height margin shrink the UI area, ui_config.margins (bottom/right) place
 * it in the top-left corner, so the plugin crops exactly (0,0,720,360).
 * Why 720 wide: the DM642 DVD decoder outputs at most 720 columns; with 800 columns the
 * right 80 were cut off (and full 800-px decoding needs more DSP patches, tested: heavy
 * white/black line noise). 720x360 + the AA status bar at the side looked best in the
 * car (sharp, no letterbox); 640x320/640x400 variants were less sharp.
 * The source rectangle is scaled 4:3 horizontally to 960x480 so the picture is not
 * distorted on the 1280x480 (wide pixel) CIC display. */
#if AAP_CPL_STYLE
/* CPL5_FULL (720 change): the phone sends 1280x720 (codec_resolution 2) and draws its UI
 * in the top 1280x480 (height margin 240, ui_config bottom 240). c64avc decodes the top
 * rows, L1 shows them 1:1 on the 1280x480 display: full screen, right aspect. */
#define AAP_VIDEO_RES 2               /* VideoCodecResolutionType: 1 = 800x480, 2 = 1280x720 */
#define AAP_VIDEO_W   1280
#define AAP_VIDEO_H   720
#define AAP_MARGIN_W  0
#define AAP_MARGIN_H  240
#define AAP_DPI       140
#define AAP_UI_MARGIN_BOTTOM 240
#define AAP_UI_MARGIN_RIGHT  0
#else
#define AAP_VIDEO_RES 1
#define AAP_VIDEO_W   800
#define AAP_VIDEO_H   480
#define AAP_MARGIN_W  80
#define AAP_MARGIN_H  120
#define AAP_DPI       140
#define AAP_UI_MARGIN_BOTTOM 120
#define AAP_UI_MARGIN_RIGHT  80
#endif
/* sx sy sw sh (crop in the 800x480 stream), dx dy dw dh (on the 1280x480 display).
 * x = 256 leaves the CIC's left arc/menu column visible and centres the picture. */
#define AAP_GEOM_NORMAL     {0, 0, 720, 360, 256, 0,  960, 480}   /* CIC menu/arcs visible on the left */
#define AAP_GEOM_CENTRED    {0, 0, 720, 360, 160, 0,  960, 480}   /* centred, CIC menu hidden, black sides */
#define AAP_GEOM_LEFT       {0, 0, 720, 360,   0, 0,  960, 480}   /* same size at the left edge */
#define AAP_GEOM_RIGHT      {0, 0, 720, 360, 320, 0,  960, 480}   /* same size at the right edge */
#define AAP_GEOM_STRETCHED  {0, 0, 720, 360,   0, 0, 1280, 480}   /* full width, distorted */
#define AAP_GEOM_FULL       {0, 0, 720, 270,   0, 0, 1280, 480}   /* 8:3 area asked from the phone (video.txt), full screen */
#define AAP_FULL_MARGINS    80, 210, 116                          /* -> 720 x 270 top-left, dpi 116 */
/* Video lead: PTS = arrival + lead. Car tests: 50 ms gives clearly the most direct
 * response; 150/300 ms only add latency (the DSP shows frames in its own clock anyway).
 * vlead_ms.txt can still raise it. */
#define AAP_VLEAD_MS  50
/* cicaa_input(kind, code, value) kinds (plugin -> libcicaa queue) */
#define CICAA_IN_KEY      1   /* code = Android keycode, value 1 down / 0 up */
#define CICAA_IN_REL      2   /* rotary: code 65536, value = signed steps */
#define CICAA_IN_BYEBYE   7   /* Disconnect button: end the AA session properly */
#define CICAA_IN_LOCATION 9   /* code = latitude, value = longitude, CIC units (2^32 = 360 deg) */
#define CICAA_IN_LOCATION_EX 10  /* only through cicaa_location(): with speed / course / altitude */
#define CICAA_LOC_SPEED   1   /* cicaa_location() flags: speed (cm/s), course (0.01 degree), altitude (m) are valid */
#define CICAA_LOC_COURSE  2
#define CICAA_LOC_ALT     4
/* FULL10 kill switches: an empty file switches that one feature off (all are on by default, on every build). The
 * installer sets them from the stick folder AAPSET/ and removes the ones that are not there. */
#define AAP_CAMGUARD_OFF AAP_DIR "/camguard.off"    /* camera / PDC guard */
#define AAP_TUIV_OFF     AAP_DIR "/tuiv.off"        /* TUI video guard */
#define AAP_GPSRAW_OFF   AAP_DIR "/gpsraw.off"      /* GPS speed, course, altitude */
#define AAP_ROLLER_OFF   AAP_DIR "/roller.off"      /* steering-wheel scroll wheel */
#define AAP_PTT_OFF      AAP_DIR "/ptt.off"         /* steering-wheel voice button -> Google Assistant */
#define AAP_FOCUS_OFF    AAP_DIR "/focus.off"       /* page shown / hidden events (2010 builds: MENU leaves AA) */
#define AAP_TUIKEYS_OFF  AAP_DIR "/tuikeys.off"     /* iDrive keys from the TerminalUI parcel (2010 builds but C13) */
/* FULL11 kill switches (same way) */
#define AAP_USBREC_OFF   AAP_DIR "/usbrec.off"      /* USB recovery: io-usb restart, phone reset, reconnect by itself */
#define AAP_AADSP_OFF    AAP_DIR "/aadsp.off"       /* AA Audio through the music DSP (off = FULL10's AA Audio) */
#define AAP_FASTCRYPTO_OFF AAP_DIR "/fastcrypto.off" /* FULL11d: faster AES-GCM for the phone link (off = FULL11c's) */
/* FULL11g kill switches (libcicaa, read at every connection) */
#define AAP_SH4CRYPTO_OFF AAP_DIR "/sh4crypto.off"  /* SH4 assembler AES-GCM receive kernel (off = FULL11f's C code) */
#define AAP_ZEROCOPY_OFF AAP_DIR "/zerocopy.off"    /* fewer copies of what the phone sends (off = FULL11f's way) */
#define AAP_HARDKEYS_ON  AAP_DIR "/hardkeys.on"     /* FULL11b, off by default: NAV / MEDIA / TEL work Android Auto */
#define AAP_AADSP        AAP_DIR "/aadsp"           /* music DSP (dra300) helper: PCM writer, AUX-in 0x80 -> decoder 3 */
/* AA Audio chosen under Switch Audio, and the DSP helper there and not switched off. Same test in plugin and libcicaa. */
#define AAP_DSP_AUDIO()  (access(AAP_AAUDIO_ON, 0) == 0 && access(AAP_AADSP_OFF, 0) != 0 && access(AAP_AADSP, 0) == 0)
#define AAP_GEOM_TXT  AAP_DIR "/geom.txt"           /* "sx sy sw sh dx dy dw dh": overrides the built-in geometry */
#define AAP_VIDEO_TXT AAP_DIR "/video.txt"          /* "margin_w margin_h [dpi]" asked from the phone */
#define AAP_MICVOICE_TXT AAP_DIR "/mic_voice.txt"   /* "N": fixed FACBMIC mic voice; "N auto": last auto-detected */
#define AAP_HMI_PROFILE AAP_DIR "/hmi_profile.txt"  /* written by the plugin: HmiMain profile name or UNKNOWN */
#define AAP_DRIVER_TXT AAP_DIR "/driver.txt"        /* "left" (default) or "right": driver seat */
#define AAP_GPS_TXT   AAP_DIR "/gps.txt"            /* "off": do not send the CIC position to the phone */
#endif
