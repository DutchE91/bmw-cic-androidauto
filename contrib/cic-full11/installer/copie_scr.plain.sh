#!/bin/ksh
# Android Auto only installer (FULL11g) for the BMW CIC HIGH: one stick for every supported HmiMain build (the plugin
# finds the build itself) and all 5 DM642 DSP images (AAVIDEO/install.sh picks the decoder that fits the car's image). Encoded as /fs/usb0/copie_scr.sh; the CIC runs it only during boot.
#
#  0. One splash for the whole run: AAP/aapsplash (the original Android Auto splash), fed through /tmp/aap_progress.
#  1. Android Auto part (when AAP/ is on the stick): logs -> AALOGS/, HDD files in /mnt/hbdebug/aap,
#     settings, kill switches (AAPSET/), plugin Plugins/AAP (+ alt HmiMain copies),
#     removal of the old Plugins/CMD demo. Uses its own helper AAP/dspload.
#  2. AA video part (when AAVIDEO/ is on the stick): AAVIDEO/install.sh. Android Auto's picture runs
#     through /mnt/hbdebug/cpl (cicaalive, dspload, h264blob.bin, DSP image dvd_dm642_cpl.bin, libcicplay.so,
#     auxsrc; that HDD path is fixed in AAPlugin.so and libcicaa.so), so only those and the AAVSET/ switches are
#     installed (logs -> AAVLOGS/<n>/, CICINFO.TXT). Uses its own helper AAVIDEO/dspload.
#     Before that, always: a CarPlay plugin on flash (Plugins/CPL, and /mnt/hbuser/*/ro/Plugins/CPL) is
#     removed (backed up to the stick's UNINSTALLED/CPL first), and the CarPlay-only HDD folders that Android
#     Auto never uses (/mnt/hbdebug/cpl/mfi, icons, state) are deleted. The video parts in /mnt/hbdebug/cpl stay.
#  FULL11: parts 1 and 2 are ONE installation (idea and most of the code from upstream beterFlowControl). Every file is
#     backed up on the HDD before it is replaced; if a part fails, everything goes back to what was on the car. If the
#     power goes during an installation, the next run with the stick first puts the old files back, then installs.
#     Settings and kill switches are not part of it. The old CarPlay plugin is only removed after a good installation.
#  3. Optional uninstall: an empty file UNINSTALL_AA in the stick's root removes Plugins/AAP from flash
#     (backed up to the stick first) instead of installing it.
#  4. Reboots the CIC once, only if something changed (so it never loops).
# Report: INSTALL.TXT on the stick (plus CICINFO.TXT from the AA video part, AASPLASH.TXT from the splash).
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/opt/bin:/mnt/EFS_RO/bin:/proc/boot
export PATH
umask 022
USB=/fs/usb0
# FULL10: some cars mount the stick elsewhere
for C in /fs/usb0 /fs/usb1 /fs/usb2 /mnt/usb0 /mnt/usb1 /fs/umass0 /mnt/umass0; do
 [ -d "$C/AAP" ] && { USB=$C; break; }
done
# FULL10: some CICs have no rmdir. Same meaning: only an empty directory goes.
if type rmdir >/dev/null 2>&1; then :; else
 rmdir() {
  for RD in "$@"; do
   for RF in "$RD"/* "$RD"/.[!.]*; do [ -e "$RF" ] && { echo "rmdir: $RD not empty"; return 1; }; done
   rm -r "$RD" || return 1
  done
 }
fi
LOG="$USB/INSTALL.TXT"
PLUG=/mnt/EFS_RO/Hmi/data/ro/Plugins
[ -d "$USB/AAP" ] || [ -d "$USB/AAVIDEO" ] || exit 0
VER=
[ -f "$USB/VERSION" ] && read VER <"$USB/VERSION"
echo "Android Auto (AA only) installer ${VER:-(no VERSION on the stick)}" >"$LOG" || exit 80
exec >>"$LOG" 2>&1
flush() { /bin/sync 2>/dev/null; sync 2>/dev/null; }
prog() { echo "$*" >/tmp/aap_progress; }
FAILED=
DIR=/mnt/hbdebug/aap
VDIR=/mnt/hbdebug/cpl
TARGET="$PLUG/AAP"
PREV="$DIR/.install-prev"
CPREV="$VDIR/.install-prev"
RW=0
TX=0
CHANGED=0
V=
flash_rw() {
 [ "$RW" = 1 ] && return 0
 mount -uw /mnt/EFS_RO || mount -u -w /dev/fs0p3 /mnt/EFS_RO || return 1
 RW=1
}
flash_ro() {
 [ "$RW" = 1 ] || return 0
 flush
 mount -ur /mnt/EFS_RO || mount -u -r /dev/fs0p3 /mnt/EFS_RO || { echo REMOUNT_RO_FAILED; return 1; }
 flush
 RW=0
}
finish() {
 RC=$1
 trap '' HUP INT TERM
 if [ "$TX" = 1 ]; then rollback || echo "ROLLBACK_FAILED (insert the stick again)"; fi
 flash_ro
 if [ "$RC" != 0 ]; then prog "ERR ERROR $RC - SEE INSTALL.TXT"; sleep 3; fi
 flush
}
trap 'finish $?' EXIT
trap 'exit 89' HUP INT TERM
date 2>/dev/null
prog "2 STARTING"
if [ -f "$USB/AAP/aapsplash" ]; then
 cp "$USB/AAP/aapsplash" /tmp/aapsplash && chmod 755 /tmp/aapsplash && { LD_LIBRARY_PATH=/usr/lib:/lib:/lib/dll:/proc/boot:$LD_LIBRARY_PATH /tmp/aapsplash </dev/null >/dev/null 2>&1 & echo "SPLASH_STARTED"; }
fi

# save_old FILE BACKUP_DIR: keep the car's file before it is replaced or removed (once per installation). A .missing
# marker: there was none. On the same file system as the file, the flash's on the HDD.
save_old() {
 SN=${1##*/}
 [ -d "$2" ] || { mkdir "$2" && chmod 700 "$2"; } || return 1
 { [ -f "$2/$SN" ] || [ -f "$2/$SN.missing" ]; } && return 0
 if [ -f "$1" ]; then
  cp "$1" "$2/$SN.part" && "$V" verify "$2/$SN.part" "$1" && mv -f "$2/$SN.part" "$2/$SN" || return 1
 else
  : > "$2/$SN.missing" || return 1
 fi
 flush
}
# apply_one SRC DST MODE BACKUP_DIR: copy only if different, verify, atomic rename. BACKUP_DIR "" = no backup.
apply_one() {
 if "$V" verify "$2" "$1"; then echo "SAME $2"; return 0; fi
 if [ -n "$4" ]; then save_old "$2" "$4" || { echo "BACKUP_FAILED $2"; return 1; }; fi
 cp "$1" "$2.new" || { echo "CP_FAIL $2"; rm -f "$2.new"; df -k "${2%/*}"; return 1; }
 "$V" verify "$2.new" "$1" || { echo "VERIFY_FAIL $2"; rm -f "$2.new"; return 1; }
 chmod "$3" "$2.new"
 mv -f "$2.new" "$2" || { echo "MV_FAIL $2"; rm -f "$2.new"; return 1; }
 "$V" verify "$2" "$1" || { echo "FINAL_FAIL $2"; return 1; }
 echo "INSTALLED $2"; CHANGED=1
}
# inst SRC DST MODE: with a backup (only names in backups() below); instset: a setting, without.
inst() { apply_one "$1" "$2" "$3" "${2%/*}/.install-prev"; }
instset() { apply_one "$1" "$2" "$3" ""; }
drop_file() { save_old "$1" "${1%/*}/.install-prev" && rm -f "$1"; }
# A stick pulled out early must take no setting off the car: then every file looks "not on the stick".
stick_here() { [ -f "$USB/VERSION" ] && [ -d "$USB/AAP" ]; }
# previous DEST_DIR BACKUP_DIR NAME MODE: put one file back (RESTORE=1) and forget its backup.
previous() {
 [ -f "$2/$3" ] || [ -f "$2/$3.missing" ] || [ -f "$2/$3.part" ] || return 0
 if [ "$RESTORE" = 1 ]; then
  rm -f "$1/$3.new"
  if [ -f "$2/$3" ]; then
   if [ "$1" = "$TARGET" ]; then apply_one "$2/$3" "$1/$3" "$4" "" || return 1
   else chmod "$4" "$2/$3"; mv -f "$2/$3" "$1/$3" && echo "RESTORED $1/$3" || return 1; fi
  elif [ -f "$2/$3.missing" ]; then
   rm -f "$1/$3" || return 1
   echo "REMOVED_NEW $1/$3"
  fi
 fi
 rm -f "$2/$3" "$2/$3.missing" "$2/$3.part"
}
# backups 1 = put everything back, 0 = forget the backups. Fixed lists: no path is ever read from the disk.
backups() {
 RESTORE=$1
 BAD=0
 if [ -d "$PREV/flash" ]; then
  if [ "$RESTORE" = 0 ] || flash_rw; then
   for X in so xml manifest; do previous "$TARGET" "$PREV/flash" "AAPlugin.$X" 555 || BAD=1; done
   rmdir "$PREV/flash" || BAD=1
   if [ "$RESTORE" = 1 ] && [ -d "$TARGET" ]; then
    rm -f "$TARGET"/.AAPlugin.*.new
    set -- "$TARGET"/*
    [ -e "$1" ] || rmdir "$TARGET"
   fi
  else BAD=1; fi
 fi
 for D in /mnt/hbuser/*/ro/Plugins/AAP; do
  [ -d "$D/.install-prev" ] || continue
  for X in xml manifest; do previous "$D" "$D/.install-prev" "AAPlugin.$X" 644 || BAD=1; done
  rmdir "$D/.install-prev" || BAD=1
 done
 for X in libcicaa.so cicaalive dspload aadsp hu.crt hu.key; do
  case "$X" in hu.*) MODE=600;; *.so) MODE=644;; *) MODE=755;; esac
  previous "$DIR" "$PREV" "$X" "$MODE" || BAD=1
 done
 if [ -d "$CPREV" ]; then
  for X in cicaalive dspload auxsrc libcicplay.so h264blob.bin dvd_dm642_cpl.bin; do
   case "$X" in *.so|*.bin) MODE=644;; *) MODE=755;; esac
   previous "$VDIR" "$CPREV" "$X" "$MODE" || BAD=1
  done
  rmdir "$CPREV" || BAD=1
 fi
 [ "$BAD" = 0 ]
}
rollback() {
 echo ROLLBACK_START
 backups 1 || { flash_ro; return 1; }
 flash_ro || return 1
 flush
 rm -f "$PREV/pending" || return 1
 rmdir "$PREV"
 TX=0
 echo "ROLLBACK_OK (the car has the files from before this installation)"
}
begin_install() {
 [ -d "$DIR" ] || mkdir "$DIR" || { echo NO_HDD_DIR; return 1; }
 if [ -f "$PREV/pending" ]; then
  echo "INTERRUPTED_INSTALL found: old files back first"
  rollback || { echo "ROLLBACK_FAILED"; return 1; }
  CHANGED=1
 fi
 [ -d "$PREV" ] || { mkdir "$PREV" && chmod 700 "$PREV"; } || { echo BACKUP_DIR_FAILED; return 1; }
 backups 0 && : > "$PREV/pending" || { echo BACKUP_DIR_FAILED; return 1; }
 TX=1
 flush
}
commit_install() {
 flush
 rm -f "$PREV/pending" || return 1
 TX=0
 flush
 backups 0 || echo WARNING_BACKUP_CLEANUP
 rmdir "$PREV"
 echo INSTALL_COMMITTED
}
# helper SRC DST: copy a dspload to /tmp and check it, then use it as $V
helper() {
 V=
 cp "$1" "$2" && chmod 755 "$2" || { echo "NO_HELPER $1"; return 1; }
 "$2" verify "$2" "$1" || { echo "HELPER_BAD $1"; return 1; }
 V=$2
}
# usbdir DIR...: make each directory level in turn (parents first), never "mkdir" with -p: on the CIC that
# also tries mkdir /fs, which fails with "Function not implemented" instead of "exists", and gives up.
usbdir() {
 for D in "$@"; do [ -d "$D" ] || mkdir "$D" || return 1; done
}
# unplug NAME DIR STEM: remove a plugin from flash (and the alt HmiMain copies), backup to the stick first
unplug() {
 if [ ! -d "$2" ]; then echo "UNINSTALL_$1 nothing on flash"; return 0; fi
 set -- "$1" "$2" "$3" "$2"/*
 if [ ! -e "$4" ]; then
  mount -uw /mnt/EFS_RO || mount -u -w /dev/fs0p3 /mnt/EFS_RO || { echo "UNINSTALL_$1 empty dir left (flash not writable)"; return 0; }
  rmdir "$2" && echo "UNINSTALL_$1 empty dir removed $2"
  flush; mount -ur /mnt/EFS_RO || mount -u -r /dev/fs0p3 /mnt/EFS_RO; flush
  return 0
 fi
 set -- "$1" "$2" "$3"
 usbdir "$USB/UNINSTALLED" "$USB/UNINSTALLED/$1" && cp "$2"/* "$USB/UNINSTALLED/$1/" || { echo "UNINSTALL_$1 BACKUP_FAILED_NO_CHANGE"; return 1; }
 flush
 mount -uw /mnt/EFS_RO || mount -u -w /dev/fs0p3 /mnt/EFS_RO || { echo "UNINSTALL_$1 REMOUNT_RW_FAIL_NO_CHANGE"; return 1; }
 rm -f "$2"/* && rmdir "$2" && echo "UNINSTALLED_$1 $2" || echo "UNINSTALL_$1 REMOVE_FAILED"
 flush; mount -ur /mnt/EFS_RO || mount -u -r /dev/fs0p3 /mnt/EFS_RO; flush
 for ALT in /mnt/hbuser/*/ro/Plugins/$3; do
  [ -d "$ALT" ] || continue
  rm -f "$ALT"/* && rmdir "$ALT" && echo "UNINSTALLED_$1 $ALT"
 done
 echo "UNINSTALL_$1 done: HDD files are left in place (inert without the plugin)"
 CHANGED=1
}

# =====================================================================================================
# 1. Android Auto (AAPlugin installer 1.4; FULL10: kill switches, no DSP image of its own)
# =====================================================================================================
aa_install() {
 PAY="$USB/AAP"
 LEGACY="$PLUG/CMD"
 [ -d "$PAY" ] || { echo "AA_NO_PAYLOAD"; return 0; }
 echo "==== ANDROID AUTO (AAPlugin 1.4) ===="

 # ---- 1. logs CIC -> stick ----
 prog "5 AA: SAVING LOGS"
 if [ -d "$DIR/logs" ]; then
  usbdir "$USB/AALOGS"
  for F in "$DIR"/logs/*; do
   [ -f "$F" ] || continue
   B=${F##*/}
   cp "$F" "$USB/AALOGS/$B" && "$V" verify "$USB/AALOGS/$B" "$F" && rm -f "$F" && echo "LOG_COPIED aap/$B"
  done
 fi

 prog "10 AA: CHECKING FILES"

 # ---- 2a. HDD files ----
 [ -d "$DIR" ] || mkdir "$DIR" || { echo NO_HDD_DIR; return 82; }
 prog "15 AA: INSTALLING LIBCICAA"
 inst "$PAY/libcicaa.so" "$DIR/libcicaa.so" 644 || return 82
 prog "20 AA: INSTALLING CICAALIVE"
 inst "$PAY/cicaalive" "$DIR/cicaalive" 755 || return 82
 inst "$PAY/dspload" "$DIR/dspload" 755 || return 82
 inst "$PAY/aadsp" "$DIR/aadsp" 755 || return 82
 if [ -f "$USB/AAHU.CRT" ] && [ -f "$USB/AAHU.KEY" ]; then
  inst "$USB/AAHU.CRT" "$DIR/hu.crt" 600 || return 82
  inst "$USB/AAHU.KEY" "$DIR/hu.key" 600 || return 82
 elif [ ! -f "$DIR/hu.crt" ]; then
  echo "WARNING no AAHU.CRT/AAHU.KEY on the stick and none installed: Android Auto will not connect"
 fi
 # Optional AA settings from the stick root (geom.txt, keymap.txt, vlead_ms.txt, resync.txt, idrfocus.txt,
 # video.txt, driver.txt, gps.txt, any letter case). On the stick -> installed; not on the stick (or first
 # word "default") -> the copy on the CIC is removed and the built-in default applies. Never a reboot.
 for N in geom keymap vlead_ms freshstart resync idrfocus video driver gps dra300_ms; do
  stick_here || { echo "STICK_GONE: settings left as they are"; break; }
  typeset -u U=$N
  F=
  for S in "$USB/$N.txt" "$USB/$N.TXT" "$USB/$U.TXT"; do
   [ -f "$S" ] && { F=$S; break; }
  done
  if [ -z "$F" ]; then
   [ -f "$DIR/$N.txt" ] && { rm -f "$DIR/$N.txt"; echo "SETTING_REMOVED $N.txt (not on stick -> built-in default)"; }
   continue
  fi
  read W < "$F"
  case "$W" in
  default*) rm -f "$DIR/$N.txt"; echo "SETTING_REMOVED $N.txt"; continue;;
  esac
  if "$V" verify "$DIR/$N.txt" "$F"; then echo "SETTING_SAME $N.txt"
  else cp "$F" "$DIR/$N.txt" && echo "SETTING_INSTALLED $N.txt: $W"; fi
 done
 # Audio mode (FULL7): BT Audio is the default and the installer never switches to AA Audio by itself.
 # AA Audio = empty aaaudio.on present (the plugin's "Switch Audio" button toggles the same file, and that
 # choice is kept on every later insert). Once per car (marker audio_bt.default) an aaaudio.on that an older
 # installer created is removed. AAAUDIO.ON / AAAUDIO.OFF (any case) on the stick force the mode.
 # Read at each AA start: never a reboot.
 if [ -f "$USB/AAAUDIO.OFF" ] || [ -f "$USB/aaaudio.off" ]; then
  if [ -f "$DIR/aaaudio.on" ]; then rm -f "$DIR/aaaudio.on"; echo "AUDIO_MODE BT (aaaudio.on removed, AAAUDIO.OFF on stick)"
  else echo "AUDIO_MODE_SAME BT"; fi
 elif [ -f "$USB/AAAUDIO.ON" ] || [ -f "$USB/aaaudio.on" ]; then
  if [ -f "$DIR/aaaudio.on" ]; then echo "AUDIO_MODE_SAME AA"
  else : > "$DIR/aaaudio.on" && echo "AUDIO_MODE AA (aaaudio.on created, AAAUDIO.ON on stick)" || echo "AUDIO_MODE_FAILED"; fi
 elif [ ! -f "$DIR/audio_bt.default" ]; then
  [ -f "$DIR/aaaudio.on" ] && rm -f "$DIR/aaaudio.on"
  : > "$DIR/audio_bt.default"
  echo "AUDIO_MODE BT (FULL7 default, set once; Switch Audio still toggles)"
 elif [ -f "$DIR/aaaudio.on" ]; then
  echo "AUDIO_MODE_SAME AA (chosen with Switch Audio)"
 else
  echo "AUDIO_MODE_SAME BT"
 fi
 for N in geomzoom geomwide; do
  [ -f "$DIR/$N.txt" ] && { rm -f "$DIR/$N.txt"; echo "SETTING_REMOVED $N.txt (geometry is built in)"; }
 done
 # FULL10 kill switches: every extra is on; an empty file AAPSET/<name>.off on the stick switches that one off,
 # and without the file it is on again. The plugin reads them once per boot, so a change restarts the CIC.
 for N in camguard tuiv gpsraw roller ptt focus tuikeys usbrec aadsp fastcrypto sh4crypto zerocopy; do
  stick_here || { echo "STICK_GONE: switches left as they are"; break; }
  typeset -u U=$N
  F=
  for S in "$USB/AAPSET/$N.off" "$USB/AAPSET/$N.OFF" "$USB/AAPSET/$U.OFF"; do
   [ -f "$S" ] && { F=$S; break; }
  done
  if [ -n "$F" ]; then
   if [ -f "$DIR/$N.off" ]; then echo "FEATURE_OFF_SAME $N"
   else : > "$DIR/$N.off" && { echo "FEATURE_OFF $N"; CHANGED=1; }; fi
  elif [ -f "$DIR/$N.off" ]; then
   rm -f "$DIR/$N.off" && { echo "FEATURE_ON $N"; CHANGED=1; }
  fi
 done
 # FULL11b: hardkeys.on (NAV / MEDIA / TEL work Android Auto) is off by default; hardkeys.off and autocalm.off of FULL11
 # mean nothing any more.
 for N in autocalm hardkeys; do [ -f "$DIR/$N.off" ] && { rm -f "$DIR/$N.off"; echo "OLD_SWITCH_REMOVED $N.off"; }; done
 if stick_here; then
  if [ -f "$USB/AAPSET/hardkeys.on" ] || [ -f "$USB/AAPSET/hardkeys.ON" ] || [ -f "$USB/AAPSET/HARDKEYS.ON" ]; then
   if [ -f "$DIR/hardkeys.on" ]; then echo "OPTION_ON_SAME hardkeys"
   else : > "$DIR/hardkeys.on" && { echo "OPTION_ON hardkeys"; CHANGED=1; }; fi
  elif [ -f "$DIR/hardkeys.on" ]; then
   rm -f "$DIR/hardkeys.on" && { echo "OPTION_OFF hardkeys"; CHANGED=1; }
  fi
 fi
 # No DSP image here (before FULL10: dvd_dm642_aa.bin, from an E9x image on the stick): the picture uses only
 # /mnt/hbdebug/cpl/dvd_dm642_cpl.bin, which AAVIDEO/install.sh makes from this car's own image.

 # ---- 2b. plugin on flash ----
 prog "40 AA: INSTALLING PLUGIN"
 # FULL10: connector.txt in the stick root (a number) replaces the connector id in the manifest. HmiMain
 # B1003-500-0947B (Build 51) only shows the menu entry with 124. Without the file: as always.
 # FULL11: without that file 124 is taken by itself on that HmiMain: the plugin's hmi_profile.txt names it, or (the plugin
 # never ran, as the entry is not there) the car has DSP image 2026684, which only goes with it. connector.txt always wins.
 PPAY=$PAY
 CAUTO=
 HP=
 [ -f "$DIR/hmi_profile.txt" ] && read HP < "$DIR/hmi_profile.txt"
 echo "HMI_PROFILE ${HP:-(not known yet)}"
 case "$HP" in
 "B1003-500-0947B"*) CAUTO=124;;
 ''|UNKNOWN) cp "$USB/AAVIDEO/dspload" /tmp/aap_imgtool && chmod 755 /tmp/aap_imgtool && /tmp/aap_imgtool image 2026684 && CAUTO=124;;
 esac
 rm -f /tmp/aap_connector
 [ -n "$CAUTO" ] && echo "$CAUTO" > /tmp/aap_connector
 for S in "$USB/connector.txt" "$USB/CONNECTOR.TXT" /tmp/aap_connector; do
  [ -f "$S" ] || continue
  [ "$S" = /tmp/aap_connector ] && echo "CONNECTOR_AUTO $CAUTO (HmiMain B1003-500-0947B)"
  CN=
  read CN < "$S"
  CR=$(printf '\r')
  CN=${CN%"$CR"}
  case "$CN" in
  ''|*[!0-9]*) echo "CONNECTOR_IGNORED (digits only)";;
  *)
   [ -d /tmp/aap_pay ] || mkdir /tmp/aap_pay
   while IFS= read -r L || [ -n "$L" ]; do
    case "$L" in *"<id>"*) echo "<id>$CN</id>";; *) echo "$L";; esac
   done < "$PAY/AAPlugin.manifest" > /tmp/aap_pay/AAPlugin.manifest
   cp "$PAY/AAPlugin.so" "$PAY/AAPlugin.xml" /tmp/aap_pay/ && "$V" verify /tmp/aap_pay/AAPlugin.so "$PAY/AAPlugin.so" && { PPAY=/tmp/aap_pay; echo "CONNECTOR $CN"; } || echo "CONNECTOR_FAILED (default manifest used)";;
  esac
  break
 done
 PCHG=0
 for S in so xml manifest; do "$V" verify "$TARGET/AAPlugin.$S" "$PPAY/AAPlugin.$S" || PCHG=1; done
 LCHG=0
 [ -f "$LEGACY/CicMenuDemo.so" ] && LCHG=1
 if [ "$PCHG" = 1 ] || [ "$LCHG" = 1 ]; then
  if [ "$LCHG" = 1 ]; then
   usbdir "$USB/AALEGACY"
   cp "$LEGACY"/* "$USB/AALEGACY/" || { echo LEGACY_BACKUP_FAILED_NO_CHANGE; return 84; }
   echo "LEGACY_BACKED_UP"
  fi
  flush
  flash_rw || { echo REMOUNT_RW_FAIL_NO_CHANGE; return 85; }
  # after the remount: without it the flash is untouched and there is nothing to put back
  if [ "$PCHG" = 1 ]; then
   for S in so xml manifest; do
    save_old "$TARGET/AAPlugin.$S" "$PREV/flash" || { echo "BACKUP_FAILED AAPlugin.$S"; flash_ro; return 84; }
   done
  fi
  OK=1
  if [ "$PCHG" = 1 ]; then
   [ -d "$TARGET" ] || mkdir "$TARGET" || OK=0
   for S in so xml manifest; do
    [ "$OK" = 1 ] || break
    cp "$PPAY/AAPlugin.$S" "$TARGET/.AAPlugin.$S.new" && "$V" verify "$TARGET/.AAPlugin.$S.new" "$PPAY/AAPlugin.$S" || OK=0
   done
   if [ "$OK" = 1 ]; then
    for S in so xml manifest; do
     chmod 555 "$TARGET/.AAPlugin.$S.new"
     mv -f "$TARGET/.AAPlugin.$S.new" "$TARGET/AAPlugin.$S" && "$V" verify "$TARGET/AAPlugin.$S" "$PPAY/AAPlugin.$S" || OK=0
    done
   fi
   rm -f "$TARGET"/.AAPlugin.*.new
  fi
  if [ "$OK" = 1 ] && [ "$LCHG" = 1 ]; then
   rm -f "$LEGACY"/* && rmdir "$LEGACY" && echo "LEGACY_REMOVED" || echo "LEGACY_REMOVE_FAILED"
  fi
  flash_ro || return 86
  if [ "$OK" != 1 ]; then echo "PLUGIN_WRITE_FAILED"; ls -l "$TARGET"; return 86; fi
  echo PLUGIN_INSTALLED; CHANGED=1
 else
  echo PLUGIN_SAME
 fi
 # ---- 2c. alternative HmiMain from /mnt/hbuser (e.g. F30 Rev 76617, run with -ro=/mnt/hbuser/f30/ro) ----
 for ALT in /mnt/hbuser/*/ro/Plugins; do
  [ -d "$ALT" ] || continue
  [ -d "$ALT/AAP" ] || mkdir "$ALT/AAP" || { echo "ALT_DIR_FAIL $ALT"; continue; }
  for S in xml manifest; do inst "$PPAY/AAPlugin.$S" "$ALT/AAP/AAPlugin.$S" 644 || return 86; done
  ls -l "$ALT/AAP"
 done
 ls -l "$TARGET" "$DIR"
 return 0
}

for REQUIRED in AAP/dspload AAP/libcicaa.so AAP/cicaalive AAP/aadsp AAP/AAPlugin.so AAP/AAPlugin.xml AAP/AAPlugin.manifest AAVIDEO/dspload AAVIDEO/install.sh AAVIDEO/cicaalive AAVIDEO/libcicplay.so AAVIDEO/auxsrc; do
 [ -s "$USB/$REQUIRED" ] || { echo "PAYLOAD_MISSING $REQUIRED (stick not complete, nothing changed)"; exit 81; }
done
helper "$USB/AAP/dspload" /tmp/aap_dspload || exit 81
begin_install || exit 88
KEEP=$CHANGED
if [ -f "$USB/UNINSTALL_AA" ]; then
 prog "20 AA: UNINSTALLING"
 echo "==== ANDROID AUTO: UNINSTALL ===="
 unplug AA "$PLUG/AAP" AAP || FAILED="$FAILED AA"
 KEEP=$CHANGED
else
 aa_install
 RC=$?
 [ "$RC" = 0 ] || { echo "AA_INSTALL_STOPPED rc=$RC (everything goes back below)"; FAILED="$FAILED AA"; }
fi
flush

# =====================================================================================================
# 2. AA video (AAVIDEO/install.sh, sourced: it uses $USB $PLUG $V inst flush prog CHANGED)
# =====================================================================================================
if [ -f "$USB/AAVIDEO/install.sh" ]; then
 echo "==== AA VIDEO (video parts ${VER}) ===="
 prog "50 AA VIDEO: CHECKING FILES"
 if helper "$USB/AAVIDEO/dspload" /tmp/aav_dspload; then
  AAV_OK=1
  . "$USB/AAVIDEO/install.sh"
  [ "$AAV_OK" = 1 ] || FAILED="$FAILED AA_VIDEO"
 else
  FAILED="$FAILED AA_VIDEO"
 fi
else
 echo "AA_VIDEO_NO_PAYLOAD"
 FAILED="$FAILED AA_VIDEO"
fi
flush
if [ "$TX" = 1 ]; then
 if [ -n "$FAILED" ]; then
  prog "93 ERROR - OLD VERSION BACK"
  if rollback; then CHANGED=$KEEP; else echo "ROLLBACK_FAILED (insert the stick again)"; TX=0; fi
 else
  commit_install || FAILED="$FAILED COMMIT"
 fi
fi

# Pure AA: a CarPlay plugin on flash goes (backup to the stick first; nothing changed if the backup fails),
# and so do the HDD folders only CarPlay uses. The MFi key files are deleted, never copied.
# FULL11: only after a good installation.
if [ -z "$FAILED" ]; then
prog "95 REMOVING OLD PLUGIN"
echo "==== OLD PLUGIN CLEAN-UP ===="
# FULL7: an EMPTY Plugins/CPL (CarPlay files already gone) is not an error: only the empty directory is
# removed, quietly (no FAILED, no CHANGED, so no reboot). "cp DIR/*" fails on an empty directory.
CPL_EMPTY=0
if [ -d "$PLUG/CPL" ]; then set -- "$PLUG/CPL"/*; [ -e "$1" ] || CPL_EMPTY=1; fi
if [ "$CPL_EMPTY" = 1 ]; then
 if mount -uw /mnt/EFS_RO || mount -u -w /dev/fs0p3 /mnt/EFS_RO; then
  rmdir "$PLUG/CPL" && echo "CARPLAY_PLUGIN_EMPTY_DIR_REMOVED $PLUG/CPL" || echo "CARPLAY_PLUGIN_EMPTY_DIR_LEFT $PLUG/CPL"
  flush; mount -ur /mnt/EFS_RO || mount -u -r /dev/fs0p3 /mnt/EFS_RO; flush
 else
  echo "CARPLAY_PLUGIN_EMPTY_DIR_LEFT $PLUG/CPL (flash not writable, harmless)"
 fi
elif [ -d "$PLUG/CPL" ]; then
 if usbdir "$USB/UNINSTALLED" "$USB/UNINSTALLED/CPL" && cp "$PLUG/CPL"/* "$USB/UNINSTALLED/CPL/"; then
  flush
  if mount -uw /mnt/EFS_RO || mount -u -w /dev/fs0p3 /mnt/EFS_RO; then
   rm -f "$PLUG/CPL"/* && rmdir "$PLUG/CPL" && { echo "CARPLAY_PLUGIN_REMOVED $PLUG/CPL (backup UNINSTALLED/CPL)"; CHANGED=1; } || { echo "CARPLAY_PLUGIN_REMOVE_FAILED"; FAILED="$FAILED PLUGIN_CLEANUP"; }
   flush; mount -ur /mnt/EFS_RO || mount -u -r /dev/fs0p3 /mnt/EFS_RO; flush
  else
   echo "CARPLAY_PLUGIN_REMOUNT_RW_FAIL_NO_CHANGE"; FAILED="$FAILED PLUGIN_CLEANUP"
  fi
 else
  echo "CARPLAY_PLUGIN_BACKUP_FAILED_NO_CHANGE"; FAILED="$FAILED PLUGIN_CLEANUP"
 fi
else
 echo "CARPLAY_PLUGIN_NONE"
fi
for ALT in /mnt/hbuser/*/ro/Plugins/CPL; do
 [ -d "$ALT" ] || continue
 set -- "$ALT"/*
 if [ -e "$1" ]; then rm -f "$ALT"/* && rmdir "$ALT" && { echo "CARPLAY_PLUGIN_REMOVED $ALT"; CHANGED=1; }
 else rmdir "$ALT" && echo "CARPLAY_PLUGIN_EMPTY_DIR_REMOVED $ALT"; fi
done
for D in /mnt/hbdebug/cpl/mfi /mnt/hbdebug/cpl/icons /mnt/hbdebug/cpl/state; do
 [ -d "$D" ] || continue
 rm -rf "$D" && echo "CARPLAY_ONLY_DIR_REMOVED $D" || echo "CARPLAY_ONLY_DIR_REMOVE_FAILED $D"
done
flush
fi

# =====================================================================================================
# 3. One reboot, only when something changed
# =====================================================================================================
[ -n "$FAILED" ] && echo "PARTS_WITH_ERRORS:$FAILED"
if [ "$CHANGED" = 1 ]; then
 echo "INSTALLED_REBOOTING"
 if [ -n "$FAILED" ]; then prog "100 ERRORS:$FAILED - SEE INSTALL.TXT"; sleep 6
 else prog "100 DONE - RESTARTING CIC"; sleep 4; fi
 flush
 R=
 for H in /tmp/aav_dspload /tmp/aap_dspload /mnt/hbdebug/cpl/dspload /mnt/hbdebug/aap/dspload; do
  [ -x "$H" ] && { R=$H; break; }
 done
 [ -n "$R" ] && "$R" sysreboot || echo "NO_REBOOT_HELPER (restart the CIC yourself)"
else
 echo "UP_TO_DATE_NO_REBOOT"
 if [ -n "$FAILED" ]; then prog "ERR NOT INSTALLED:$FAILED - SEE INSTALL.TXT"
 else prog "100 ALREADY UP TO DATE"; fi
fi
flush
exit 0
