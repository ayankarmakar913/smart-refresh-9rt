#!/system/bin/sh
MODDIR="${0%/*}"

# Wait for boot completion
i=0
while [ "$(getprop sys.boot_completed)" != "1" ] && [ "$i" -lt 120 ]; do
  sleep 1
  i=$((i + 1))
done

# Wait until SurfaceFlinger binder service is registered
i=0
while ! service check SurfaceFlinger 2>/dev/null | grep -q "found"; do
  [ "$i" -ge 30 ] && break
  sleep 1
  i=$((i + 1))
done

sleep 1
exec sh "$MODDIR/bin/rrctl" start
