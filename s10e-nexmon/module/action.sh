#!/system/bin/sh
# Root manager "Action" button: save a diagnostic report to Download.
MODDIR=${0%/*}
echo "Collecting report..."
if out=$(sh $MODDIR/report.sh manual); then
  echo "Saved: $out"
  echo "It holds report.txt, the module's logs and the Wi-Fi firmware."
  echo "Attach the whole file to a GitHub issue (issues are public)."
else
  echo "Failed (unlock the phone and retry)"
fi
