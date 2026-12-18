#!/system/bin/sh
MODDIR="${0%/*}"
RRCTL="$MODDIR/bin/rrctl"

sh "$RRCTL" cycle
echo ""
sh "$RRCTL" status
