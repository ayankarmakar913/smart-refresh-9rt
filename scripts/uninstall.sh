#!/system/bin/sh
MODDIR="${0%/*}"
DATA_DIR="/data/adb/smart_refresh_9rt"
DAEMON="$MODDIR/bin/smart_refreshd"

if [ -x "$DAEMON" ]; then
  "$DAEMON" --ctl STOP >/dev/null 2>&1 || true
fi

if [ -f "$DATA_DIR/daemon.pid" ]; then
  PID="$(cat "$DATA_DIR/daemon.pid" 2>/dev/null)"
  [ -n "$PID" ] && kill "$PID" 2>/dev/null || true
fi

if [ -f "$DATA_DIR/orig_oplus_rate" ]; then
  ORIG="$(cat "$DATA_DIR/orig_oplus_rate" 2>/dev/null)"
  case "$ORIG" in
    0|1|2|3) settings put secure oplus_customize_screen_refresh_rate "$ORIG" >/dev/null 2>&1 || true ;;
  esac
fi

rm -rf "$DATA_DIR"
