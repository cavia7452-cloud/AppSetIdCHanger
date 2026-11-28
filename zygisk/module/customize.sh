#!/system/bin/sh
# EasySpoof Zygisk module installer hook.

ui_print "- EasySpoof (Zygisk): App Set ID spoofer only"

# Requires Zygisk
if [ "$(magisk --path 2>/dev/null)" = "" ] && [ ! -d /data/adb/magisk ]; then
  ui_print "! Magisk not detected"
fi
ui_print "- Make sure Zygisk is ENABLED in the Magisk app"

ABI=$(getprop ro.product.cpu.abi)
ui_print "- Device ABI: $ABI"
ui_print "- Bundled native libs: arm64-v8a, x86_64"

ui_print "- Config files (edit after install):"
ui_print "    $MODPATH/targets.txt   (one package per line, '*' = all)"

set_perm_recursive "$MODPATH" 0 0 0755 0644
ui_print "- Installed. Reboot, then add your target app to targets.txt."
