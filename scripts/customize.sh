#!/system/bin/sh
SKIPUNZIP=0

ui_print "- Checking device architecture..."
if [ "$ARCH" != "arm64" ]; then
  abort "! Unsupported architecture: $ARCH (arm64 required)"
fi

ui_print "- Verifying native hardware display modes (60 Hz / 120 Hz)..."
MODES_OUT="$(dumpsys SurfaceFlinger 2>/dev/null | grep -E "vsyncRate=" | head -n 10)"
echo "$MODES_OUT" | grep -qE "vsyncRate=(59|60)\." || abort "! Hardware 60 Hz mode not found in SurfaceFlinger"
echo "$MODES_OUT" | grep -qE "vsyncRate=(119|120)\." || abort "! Hardware 120 Hz mode not found in SurfaceFlinger"
ui_print "  Verified native 60 Hz and 120 Hz panel modes."

DATA_DIR="/data/adb/smart_refresh_9rt"
mkdir -p "$DATA_DIR"
chmod 700 "$DATA_DIR"

if [ ! -f "$DATA_DIR/config.conf" ]; then
  cat <<'EOF' > "$DATA_DIR/config.conf"
enabled=1
universal_mode=auto
idle_timeout_ms=2500
screen_on_boost_ms=2000
low_brightness_guard=0
brightness_threshold=600
low_brightness_rate=60
low_brightness_override_apps=0
reapply_on_policy_drift=1
EOF
  chmod 600 "$DATA_DIR/config.conf"
  ui_print "- Created default config at $DATA_DIR/config.conf"
else
  ui_print "- Preserved existing config at $DATA_DIR/config.conf"
fi

if [ ! -f "$DATA_DIR/apps.conf" ]; then
  cat <<'EOF' > "$DATA_DIR/apps.conf"
# Per-app overrides: package_name=mode (120 | 60 | auto)
EOF
  chmod 600 "$DATA_DIR/apps.conf"
fi

set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/bin/smart_refreshd" 0 0 0755
set_perm "$MODPATH/bin/rrctl" 0 0 0755
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/action.sh" 0 0 0755
set_perm "$MODPATH/uninstall.sh" 0 0 0755

ui_print "- Installation complete! Open WebUI or tap Action to manage modes."
