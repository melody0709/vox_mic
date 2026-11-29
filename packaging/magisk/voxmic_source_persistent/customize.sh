#!/system/bin/sh
ui_print "- Installing VoxMic Source Persistent"

if [ "$API" -lt 26 ]; then
    abort "! Android 8.0 (API 26) or higher is required"
fi

set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/uninstall.sh" 0 0 0755

if [ -x /system/bin/pm ]; then
    EXISTING_PATH=$(pm path com.voxmic.source 2>/dev/null | head -n 1)
    case "$EXISTING_PATH" in
        package:/data/app/*)
            ui_print "! Note: existing /data/app install detected:"
            ui_print "  $EXISTING_PATH"
            ui_print "! If signature differs from release keystore, run: pm uninstall com.voxmic.source"
            ;;
    esac
fi

ui_print "- Reboot to activate /system/priv-app/VoxMicSource (PERS -800)"
