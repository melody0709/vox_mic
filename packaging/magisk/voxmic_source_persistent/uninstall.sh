#!/system/bin/sh
dumpsys deviceidle whitelist -com.voxmic.source >/dev/null 2>&1 || true
