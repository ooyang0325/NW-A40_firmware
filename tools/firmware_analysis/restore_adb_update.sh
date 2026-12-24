#!/bin/sh

PROPERTY=/data/property/persist.sys.sony.icx.adb
BACKUP=/data/property/.copilot_adb_original
ABSENT=/data/property/.copilot_adb_was_absent
MOUNTED_BY_SCRIPT=0

fail()
{
    echo "ADB diagnostic restore failed: $1" > /dev/console
    echo "ADB diagnostic restore failed: $1" >> /var/update.log
    nvpflag fur "$E_VAR"
    nvpflag fup -1
    if [ "$MOUNTED_BY_SCRIPT" = 1 ]; then
        umount /data
    fi
    sync
    exit 1
}

[ -d /data ] || mkdir -m 755 /data || fail "cannot create mount point"
if ! busybox grep -q ' /data ' /proc/mounts; then
    mount_partition usrdata || fail "cannot mount user data"
    MOUNTED_BY_SCRIPT=1
fi

[ -d /data/property ] && [ ! -L /data/property ] || fail "missing property directory"
[ -f "$PROPERTY" ] && [ ! -L "$PROPERTY" ] || fail "diagnostic property is missing"
[ "$(cat "$PROPERTY")" = 1 ] || fail "diagnostic property has changed"
if [ -f "$BACKUP" ] && [ ! -L "$BACKUP" ] && [ ! -e "$ABSENT" ] && [ ! -L "$ABSENT" ]; then
    mv -f "$BACKUP" "$PROPERTY" || fail "cannot restore original property"
elif [ -f "$ABSENT" ] && [ ! -L "$ABSENT" ] && [ ! -e "$BACKUP" ] && [ ! -L "$BACKUP" ]; then
    rm "$PROPERTY" || fail "cannot remove diagnostic property"
    rm "$ABSENT" || fail "cannot remove absence marker"
else
    fail "original property state is ambiguous"
fi

sync
if [ "$MOUNTED_BY_SCRIPT" = 1 ]; then
    umount /data || fail "cannot unmount user data"
    MOUNTED_BY_SCRIPT=0
fi
rm /contents/NW_WM_FW.UPG || fail "cannot remove installed update"
sync
exit 0
