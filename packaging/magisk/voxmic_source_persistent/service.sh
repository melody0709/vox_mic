#!/system/bin/sh
MODDIR=${0%/*}

i=0
while [ "$(getprop sys.boot_completed)" != "1" ] && [ "$i" -lt 45 ]; do
    sleep 2
    i=$((i + 1))
done

sleep 2

PKG="com.voxmic.source"
if pm path "$PKG" >/dev/null 2>&1; then
    pm grant "$PKG" android.permission.RECORD_AUDIO >/dev/null 2>&1 || true
    appops set "$PKG" RECORD_AUDIO allow >/dev/null 2>&1 || true
    appops set "$PKG" RUN_IN_BACKGROUND allow >/dev/null 2>&1 || true
    appops set "$PKG" RUN_ANY_IN_BACKGROUND allow >/dev/null 2>&1 || true
    appops set "$PKG" START_FOREGROUND allow >/dev/null 2>&1 || true
    appops set "$PKG" POST_NOTIFICATION allow >/dev/null 2>&1 || true
    appops set "$PKG" 10008 allow >/dev/null 2>&1 || true
    appops set "$PKG" 10020 allow >/dev/null 2>&1 || true
    appops set "$PKG" 10021 allow >/dev/null 2>&1 || true
    am set-standby-bucket "$PKG" active >/dev/null 2>&1 || true
    dumpsys deviceidle whitelist +"$PKG" >/dev/null 2>&1 || true
fi
