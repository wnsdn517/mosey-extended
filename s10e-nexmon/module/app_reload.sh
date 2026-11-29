#!/system/bin/sh
# Restarts MoseyApp so that it reads its flags again (run by tools/videoflag after a change). Left
# alone during a share session: it then reads them at its next start.
MODDIR=${0%/*}
[ "$($MODDIR/tools/wlmon get 107 | tail -n 1)" = -2147483648 ] || exit 0
pid=$(pidof com.google.android.mosey)
[ -z "$pid" ] || kill $pid
exit 0
