# AA video installer of the Android Auto only stick, sourced by the stick's copie_scr.sh. It shares that
# script's shell: $USB, $PLUG, $V (this part's own dspload, for byte compares and the DSP image), inst (copy if
# different, verify, atomic rename), flush, prog (splash) and CHANGED (1 when anything was installed; copie_scr.sh
# then reboots once). AAV_OK=0 marks a failed part. An error stops the rest of this part (AAV_INSTALL_STOPPED);
# copie_scr.sh then puts everything back (FULL11). instset: a setting, no backup; drop_file: remove with a backup.
#
# Android Auto's picture runs through the video parts in /mnt/hbdebug/cpl (AAPlugin.so starts its cicaalive,
# libcicaa.so loads its libcicplay.so; the HDD path is fixed in those binaries and stays):
#   HDD   /mnt/hbdebug/cpl          : cicaalive, dspload, h264blob.bin and dvd_dm642_cpl.bin (aav_dsp below),
#                                     libcicplay.so, auxsrc
#   logs  /mnt/hbdebug/cpl/logs/*   -> stick AAVLOGS/<n>/ (then deleted from the CIC), with sloginfo and a
#         copy of /mnt/hbdebug/core (aav_logs below)
#   HDD   /mnt/hbdebug/cpl/<switch> : the files of $USB/AAVSET/ named in AAV_SWITCHES (below), as the stick says:
#         one that is not on the stick is removed. Files not in the list are never touched.
# Nothing else: no MFi identity, no icons, no plugin on flash. The state folder /mnt/hbdebug/cpl/state is never touched.

type prog >/dev/null 2>&1 || prog() { :; }

# Switch files the stick sets. logs.on, name.txt and drive.txt are only ever set from the stick, never removed
# (drive.txt: 0 LHD, 1 RHD; without one on the stick the car keeps the one it has).
AAV_SET_ONLY="logs.on name.txt drive.txt"
# Per-image settings: AAVSET/<DSP image>/, taken when dspload matches that image ($V image), after the ones above
# (so a car's own wins). Set only. 2356132-20100420 is for C13 (dspload's image name).
AAV_CAR_IMAGE="2356132-20100420"
AAV_CAR_ONLY="name.txt drive.txt"
AAV_SWITCHES="dra300.push dra300_ms.txt dbglvl.txt delack.on ackevery.txt txsync.on txbatch.on dspflags.txt early.on dump.on procs.on"
[ -f "$USB/AAVSET/switches.list" ] && AAV_SWITCHES="$AAV_SWITCHES $(cat "$USB/AAVSET/switches.list")"

aav_car() {
    for I in $AAV_CAR_IMAGE; do
        [ -d "$USB/AAVSET/$I" ] || continue
        if "$V" image "$I"; then
            echo "CAR_SETTINGS $I"
            for N in $AAV_CAR_ONLY; do
                [ -f "$USB/AAVSET/$I/$N" ] || continue
                instset "$USB/AAVSET/$I/$N" "$VDIR/$N" 644 && echo "SWITCH_SET $N ($I)"
            done
        fi
    done
}

aav_switches() {
    for N in $AAV_SET_ONLY; do
        [ -f "$USB/AAVSET/$N" ] || continue
        instset "$USB/AAVSET/$N" "$VDIR/$N" 644 && echo "SWITCH_SET $N"
    done
    for N in $AAV_SWITCHES; do
        stick_here || {
            echo "STICK_GONE: switches left as they are"
            break
        }
        case "$N" in */* | .* | -*)
            echo "SWITCH_REFUSED $N"
            continue
            ;;
        esac
        if [ -f "$USB/AAVSET/$N" ]; then
            instset "$USB/AAVSET/$N" "$VDIR/$N" 644 || echo "SWITCH_FAILED $N"
            echo "SWITCH_SET $N"
        elif [ -f "$VDIR/$N" ]; then
            rm -f "$VDIR/$N" && echo "SWITCH_REMOVED $N (not on stick)"
        fi
    done
}

# The DSP pieces. The blob first: dspload patch puts $VDIR/h264blob.bin into the image, so a changed blob gives
# a new image (and the one reboot). The stick decides: AAVIDEO/h264blob.bin checked, then installed; not on the
# stick (or bad) -> the CIC's copy is removed. h264blob.bin is for DSP image 2356132-20100420 (C13); other images
# take AAVIDEO/h264blob_<image>.bin (2363004, 2362340, 2362232, 2026684; this dspload knows all five). A blob dspload
# refuses for this image (rc 6) is removed and the image built without it (no picture).
# The image is always rebuilt from the car's own copy and installed only if different.
aav_dsp() {
    inst "$VPAY/cicaalive" "$VDIR/cicaalive" 755 || return 1
    inst "$VPAY/dspload" "$VDIR/dspload" 755 || return 1
    BLOB="$VDIR/h264blob.bin"
    SB="$VPAY/h264blob.bin"
    "$V" image 2363004 && SB="$VPAY/h264blob_2363004.bin"
    "$V" image 2362340 && SB="$VPAY/h264blob_2362340.bin"
    "$V" image 2362232 && SB="$VPAY/h264blob_2362232.bin"
    "$V" image 2026684 && SB="$VPAY/h264blob_2026684.bin"
    # FULL11g: AAVSET/p3bblob.on on the stick -> the decoder of FULL7..FULL11f (P3b) from AAVIDEO/alt_p3b/.
    if [ -f "$USB/AAVSET/p3bblob.on" ] && [ -f "$VPAY/alt_p3b/${SB##*/}" ]; then
        SB="$VPAY/alt_p3b/${SB##*/}"; echo "DSP_BLOB_ALT P3B (AAVSET/p3bblob.on)"
    fi
    # FULL7: AAVSET/oldblob.on on the stick -> the FULL4L decoder from AAVIDEO/alt_full4l/ (same file names),
    # to go back to the old decoder alone. Remove the file and insert again to return to the new one.
    if [ -f "$USB/AAVSET/oldblob.on" ] && [ -f "$VPAY/alt_full4l/${SB##*/}" ]; then
        SB="$VPAY/alt_full4l/${SB##*/}"; echo "DSP_BLOB_ALT FULL4L (AAVSET/oldblob.on)"
    fi
    IMG=unknown
    for I in 2356132-20100420 2363004 2362340 2362232 2026684; do
        "$V" image "$I" && { IMG=$I; break; }
    done
    echo "DSP_IMAGE $IMG"
    echo "DSP_BLOB_FILE $SB"
    if [ -f "$SB" ]; then
        if "$V" blob "$SB"; then
            inst "$SB" "$BLOB" 644 || return 1
        else
            echo "DSP_BLOB_BAD_ON_STICK (not installed)"
            return 1
        fi
    elif [ -f "$BLOB" ]; then
        drop_file "$BLOB" && echo "DSP_BLOB_REMOVED (not on the stick)"
    fi
    "$V" patch /tmp/aav_dsp.bin
    RC=$?
    if [ "$RC" = 6 ]; then
        echo "DSP_BLOB_REJECTED (see the lines above): removed, image built without it"
        drop_file "$BLOB" || return 1
        "$V" patch /tmp/aav_dsp.bin
        RC=$?
    fi
    [ "$RC" = 0 ] || {
        echo "DSP_PATCH_FAILED_UNKNOWN_DSP_IMAGE rc=$RC"
        rm -f /tmp/aav_dsp.bin
        return 1
    }
    inst /tmp/aav_dsp.bin "$VDIR/dvd_dm642_cpl.bin" 644 || {
        rm -f /tmp/aav_dsp.bin
        return 1
    }
    rm -f /tmp/aav_dsp.bin
}

aav_install() {
    VPAY="$USB/AAVIDEO"
    VDIR=/mnt/hbdebug/cpl
    [ -d "$VPAY" ] || {
        echo "AAV_NO_PAYLOAD"
        return 1
    }
    prog "52 AA VIDEO: SAVING LOGS"
    aav_logs
    [ -d "$VDIR" ] || mkdir "$VDIR" || {
        echo "AAV_NO_HDD_DIR $VDIR"
        return 1
    }
    prog "60 AA VIDEO: PATCHING DSP"
    aav_dsp || return 1
    prog "70 AA VIDEO: INSTALLING FILES"
    inst "$VPAY/libcicplay.so" "$VDIR/libcicplay.so" 644 || return 1
    inst "$VPAY/auxsrc" "$VDIR/auxsrc" 755 || return 1
    aav_switches
    aav_car
    echo AAV_PARTS_INSTALLED
    ls -l "$VDIR"
    return 0
}

# Logs of the video parts since the last install, each collection in its own folder AAVLOGS/<n>/, the first
# free of 1..30. In it: the system log first (it keeps only the last minutes), a copy of BMW's crash dumps
# and reset logs (/mnt/hbdebug/core, left on the car), then the video logs, moved (deleted from the car).
# No arithmetic (the CIC has no expr): n from a fixed list.
aav_logs() {
    [ -d "$USB/AAVLOGS" ] || mkdir "$USB/AAVLOGS" || {
        echo "AAV_LOGS_NO_DIR AAVLOGS (logs left on the car)"
        return 0
    }
    L=
    for N in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30; do
        [ -d "$USB/AAVLOGS/$N" ] && continue
        L="$USB/AAVLOGS/$N"
        break
    done
    if [ -z "$L" ] || ! mkdir "$L"; then
        echo "AAV_LOGS_NO_DIR (AAVLOGS holds 30 folders: copy it off the stick and delete it; logs left on the car)"
        return 0
    fi
    echo "LOGS -> AAVLOGS/${L##*/}"
    sloginfo >"$L/slog.txt" 2>&1 && echo "LOG_SLOG" || echo "LOG_SLOG_FAILED"
    if [ -d /mnt/hbdebug/core ] && mkdir "$L/core"; then
        ls -l /mnt/hbdebug/core >"$L/core/ls.txt" 2>&1
        for F in /mnt/hbdebug/core/*; do
            [ -f "$F" ] || continue
            cp "$F" "$L/core/" && echo "LOG_CORE_COPIED ${F##*/}" || echo "LOG_CORE_COPY_FAILED ${F##*/}"
        done
    fi
    for F in "$VDIR"/logs/*; do
        [ -f "$F" ] || continue
        B=${F##*/}
        cp "$F" "$L/$B" && rm -f "$F" && echo "LOG_COPIED video/$B" || echo "LOG_COPY_FAILED video/$B"
    done
    flush
}

# What the head unit has room for (free flash and HDD, RAM, CPU, running
# processes, network and USB drivers): read-only commands, output to the
# stick's CICINFO.TXT only. A command missing on this CIC just logs an error.
aav_info() {
    I="$USB/CICINFO.TXT"
    {
        echo "== uname"
        uname -a
        echo "== df"
        df -k
        echo "== pidin info"
        pidin info
        echo "== pidin mem (HmiMain)"
        pidin -p HmiMain mem
        echo "== pidin"
        pidin -f nab
        echo "== ifconfig"
        ifconfig -a
        echo "== /proc/boot"
        ls -l /proc/boot
        for D in /lib/dll /usr/lib/dll /mnt/EFS_RO/lib/dll /mnt/EFS_RO/usr/lib/dll; do
            [ -d "$D" ] && {
                echo "== $D"
                ls -l "$D"
            }
        done
        echo "== plugins"
        ls -lR "$PLUG"
        echo "== hbdebug"
        ls -l /mnt/hbdebug /mnt/hbdebug/aap /mnt/hbdebug/cpl
        # QNX 6.3.2 has no /proc/<pid>/exefile: the path comes from pidin's name column (without its leading /).
        echo "== HmiMain path (from pidin)"
        HM=
        for X in $(pidin -f n 2>/dev/null); do
            case "$X" in *HmiMain*)
                HM=/${X#/}
                break
                ;;
            esac
        done
        echo "${HM:-(HmiMain not in pidin)}"
        echo "== Hmi folders"
        ls -l /usr/Hmi /usr/Hmi/bin /mnt/EFS_RO/Hmi /mnt/EFS_RO/Hmi/bin
    } >"$I" 2>&1
    # A copy of this car's HmiMain, once, for finding addresses on a build without a profile.
    if [ ! -f "$USB/CICINFO/HmiMain" ]; then
        for H in "$HM" /mnt/EFS_RO/Hmi/bin/HmiMain /usr/Hmi/bin/HmiMain /mnt/EFS_RO/bin/HmiMain; do
            [ -f "$H" ] || continue
            { [ -d "$USB/CICINFO" ] || mkdir "$USB/CICINFO"; } && cp "$H" "$USB/CICINFO/HmiMain" && echo "HMIMAIN_COPIED $H" >>"$I"
            break
        done
        [ -f "$USB/CICINFO/HmiMain" ] || echo "HMIMAIN_NOT_COPIED (only needed for an HMI build without a profile; see the Hmi folders above)" >>"$I"
    fi
    echo "CICINFO_WRITTEN"
}

aav_install || {
    echo "AAV_INSTALL_STOPPED (copie_scr.sh puts everything back)"
    AAV_OK=0
}
prog "92 AA VIDEO: CICINFO"
aav_info
flush
