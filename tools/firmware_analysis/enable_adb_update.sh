#!/bin/sh

PROPERTY=/data/property/persist.sys.sony.icx.adb
BACKUP=/data/property/.copilot_adb_original
ABSENT=/data/property/.copilot_adb_was_absent
NEW=/data/property/.copilot_adb_new
REPORT=/contents/COPILOT_A40_ADB_ENABLE.TXT
MOUNTED_BY_SCRIPT=0

fail()
{
    echo "ADB diagnostic update failed: $1" > /dev/console
    echo "ADB diagnostic update failed: $1" >> /var/update.log
    printf 'error=%s\n' "$1" >> "$REPORT" 2>/dev/null
    nvpflag fur "$E_VAR"
    nvpflag fup -1
    if [ "$MOUNTED_BY_SCRIPT" = 1 ]; then
        umount /data
    fi
    sync
    exit 1
}

printf 'enable=started\n' > "$REPORT" || fail "cannot write report"
[ -d /data ] || mkdir -m 755 /data || fail "cannot create mount point"
if ! busybox grep -q ' /data ' /proc/mounts; then
    mount_partition usrdata || fail "cannot mount user data"
    MOUNTED_BY_SCRIPT=1
fi

[ -d /data/property ] && [ ! -L /data/property ] || fail "missing property directory"
[ ! -L "$PROPERTY" ] || fail "property is a symlink"
[ ! -L "$BACKUP" ] || fail "backup is a symlink"
[ ! -L "$ABSENT" ] || fail "absence marker is a symlink"
[ ! -L "$NEW" ] || fail "new property file is a symlink"

# Idempotent fast path: ADB is already enabled with its original state preserved.
if [ -f "$PROPERTY" ] && [ "$(cat "$PROPERTY" 2>/dev/null)" = 1 ] && { [ -f "$BACKUP" ] || [ -f "$ABSENT" ]; }; then
    printf 'enable=already_enabled\n' >> "$REPORT"
    sync
    if [ "$MOUNTED_BY_SCRIPT" = 1 ]; then
        umount /data || fail "cannot unmount user data"
        MOUNTED_BY_SCRIPT=0
    fi
    rm /contents/NW_WM_FW.UPG || fail "cannot remove installed update"
    sync
    exit 0
fi

[ ! -e "$BACKUP" ] || fail "backup already exists"

umask 077
if [ -e "$PROPERTY" ]; then
    [ ! -e "$ABSENT" ] || fail "absence marker already exists"
    [ ! -e "$NEW" ] || fail "new property file already exists"
    [ -f "$PROPERTY" ] || fail "property is not a regular file"
    busybox cp -p "$PROPERTY" "$BACKUP" || fail "cannot preserve existing property"
else
    if [ -e "$ABSENT" ]; then
        [ -f "$ABSENT" ] || fail "absence marker is not a regular file"
    else
        : > "$ABSENT" || fail "cannot save absence marker"
    fi
fi
printf 1 > "$NEW" || fail "cannot write property"
busybox chmod 600 "$NEW" && busybox chown 0:0 "$NEW" || fail "cannot set property ownership"
busybox mv -f "$NEW" "$PROPERTY" || fail "cannot replace property"
printf 'enable=complete\n' >> "$REPORT"
sync
if [ "$MOUNTED_BY_SCRIPT" = 1 ]; then
    umount /data || fail "cannot unmount user data"
    MOUNTED_BY_SCRIPT=0
fi

rm /contents/NW_WM_FW.UPG || fail "cannot remove installed update"
sync
exit 0
