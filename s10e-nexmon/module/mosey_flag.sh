#!/system/bin/sh
# Enables GMS Nearby's external sharing providers (Quick Share -> MoseyApp ExternalSharingService):
# phenotype flag "45704091" (bool) in config package com.google.android.gms.nearby
# (FlagSnapshot.enableExternalProviders, GMS 26.45.x).
#
# FLAG_OVERRIDE broadcasts are ignored on release GMS, so the override is written into GMS's CE
# phenotype.db and linked to the committed experiment state; GMS then rebuilds
# files/phenotype/shared/com.google.android.gms.nearby.pb with the flag.
# GMS is stopped only to write the database, and once per committed experiment state: the .pb is
# GMS's own copy, rebuilt when GMS gets to it. While the override is already in place, a .pb that is
# late or missing is no reason to delete it and stop GMS again, which would repeat for ever and keep
# the rebuild from finishing. At most MAX_RESTARTS restarts per boot, whatever happens.
#
#   mosey_flag.sh <sqlite3> [log]      exit 0 = override in place, 1 = applied (GMS restarted),
#                                      2 = not possible (now)
SQ=$1
LOG=${2:-/dev/null}
FLAG=45704091
MAX_RESTARTS=3
PKG=com.google.android.gms.nearby
G=/data/data/com.google.android.gms
DB=$G/databases/phenotype.db
PB=$G/files/phenotype/shared/$PKG.pb

flog() { echo "$(date '+%H:%M:%S') [flag] $*" >> "$LOG"; }

[ -x "$SQ" ] || { flog "no sqlite3 ($SQ)"; exit 2; }
[ -f "$DB" ] || { flog "phenotype.db not available yet (CE locked?)"; exit 2; }

# waits up to 15 s for a lock held by GMS; stops at the first error
q() { "$SQ" -batch -bail -noheader -cmd ".timeout 15000" "$DB" "$1" 2>>"$LOG"; }

nid=$(q "SELECT config_package_id FROM config_packages WHERE name='$PKG';")
[ -n "$nid" ] || { flog "$PKG not registered in phenotype.db yet"; exit 2; }
oid=$(q "SELECT override_id FROM flag_overrides WHERE config_package_id=$nid AND account_id=0 AND name='$FLAG' AND value=1;")
es=$(q "SELECT committed_experiment_state_id FROM config_packages WHERE config_package_id=$nid;")
linked=""
[ -n "$oid" ] && [ -n "$es" ] && linked=$(q "SELECT 1 FROM experiment_states_to_overrides WHERE experiment_state_id=$es AND override_id=$oid;")

placed=""
[ -n "$oid" ] && { [ -z "$es" ] || [ -n "$linked" ]; } && placed=1
if [ -n "$placed" ] && [ -f "$PB" ] && grep -q "$FLAG" "$PB" 2>/dev/null; then
  exit 0
fi
STATE=${LOG%/*}
if [ -n "$placed" ] && [ "$(cat "$STATE/flag_state" 2>/dev/null)" = "${es:-none}" ]; then
  # GMS was already restarted for this state
  if [ "$(cat "$STATE/flag_quiet" 2>/dev/null)" != "${es:-none}" ]; then
    echo "${es:-none}" > "$STATE/flag_quiet"
    flog "override in place (es=${es:-none}), not shown in the .pb yet: leaving GMS alone"
  fi
  exit 0
fi
boot=$(cat "${BOOT_ID:-/proc/sys/kernel/random/boot_id}" 2>/dev/null)
read -r last count < "$STATE/gms_restarts" 2>/dev/null
[ "$last" = "$boot" ] || count=0
if [ "$count" -ge $MAX_RESTARTS ]; then
  [ "$count" -eq $MAX_RESTARTS ] &&
    { flog "GMS already restarted $count times since boot: no more until the next boot"; echo "$boot $((count + 1))" > "$STATE/gms_restarts"; }
  exit 2
fi
echo "$boot $((count + 1))" > "$STATE/gms_restarts"
flog "applying (nid=$nid oid=${oid:-none} es=${es:-none} linked=${linked:-no})"

own=$(stat -c %u:%g "$DB"); lbl=$(ls -Z "$DB" | awk '{print $1}')
cp -p "$DB" "/data/local/tmp/phenotype-backup-$(date +%Y%m%d).db" 2>/dev/null

mine="FROM flag_overrides WHERE config_package_id=$nid AND account_id=0 AND name='$FLAG'"
link=""
[ -n "$es" ] && link="INSERT OR IGNORE INTO experiment_states_to_overrides(experiment_state_id, override_id)
  SELECT $es, override_id $mine;"

# GMS comes back right after being stopped and may hold the database: wait for the lock, and stop
# GMS again before each further try. One transaction, so a failed try changes nothing.
ok="" try=0
while [ -z "$ok" ] && [ $try -lt 5 ]; do
  try=$((try + 1))
  am force-stop com.google.android.gms
  sleep 2
  q "PRAGMA foreign_keys=ON;
BEGIN IMMEDIATE;
INSERT OR IGNORE INTO accounts(account_id, name) SELECT 0, '' WHERE NOT EXISTS (SELECT 1 FROM accounts WHERE account_id=0);
INSERT OR IGNORE INTO flag_overrides(config_package_id, account_id, active, name, value, type, source)
  VALUES($nid, 0, 1, '$FLAG', 1, 2, 0);
UPDATE flag_overrides SET value=1, type=2 WHERE config_package_id=$nid AND account_id=0 AND active=1 AND name='$FLAG';
INSERT OR IGNORE INTO flag_overrides_to_commit(override_id, config_package_id, account_id)
  SELECT override_id, $nid, 0 $mine;
$link
COMMIT;" && ok=1
done
oid=$(q "SELECT override_id $mine;")

for f in "$DB" "$DB-wal" "$DB-shm" "$DB-journal"; do
  [ -e "$f" ] && { chown "$own" "$f"; [ -n "$lbl" ] && chcon "$lbl" "$f"; }
done
[ -n "$ok" ] && [ -n "$oid" ] || { flog "insert failed after $try tries"; exit 2; }
echo "${es:-none}" > "$STATE/flag_state"
rm -f "$PB"
am force-stop com.google.android.gms
am force-stop com.samsung.android.app.sharelive    # it may still hold the answer from before
flog "override_id=$oid linked to es=${es:-none} (try $try); GMS restarted, $PB will be rebuilt"
exit 1
