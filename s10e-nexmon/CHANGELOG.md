## Unreleased

- Sending (experiment, off by default, never tried against a real device): with the file `tx_ampdu`
  data goes through the firmware's transmit path so that it can aggregate (A-MPDU); needs the new
  firmware

## 0.10

- Receiving: Apple devices can now send aggregated frames (A-MPDU) to the phone; needs the new
  firmware. Set up only while data comes in, as it would otherwise stall sending
- Receiving: larger capture buffer, so bursts are no longer lost
- Receiving: fewer one-second slowdowns when the phone is short of memory
- Less work per frame: the start-up check stops as soon as the radio is known to work, and the log is
  much shorter
- Sending: the daemon no longer reads back, and logs an error for, the data frames it sends
- A session in which the radio hears nothing is started again
- New switch `no_bootloop_guard` in the module folder turns off all boot protection
- The bug report also holds the module's logs in full, and masks IPv6 addresses
- A stopped installation says that it is saving a bug report and where to send it, and saves it in
  `/data/local/tmp` if `Download` cannot be written
- Stability: Google Play services is no longer stopped again and again while it has not yet rebuilt
  its flag file; it is stopped only to write the flag, and at most three times per boot
- Back on Wi-Fi after sharing: the last network is joined again directly, a few seconds after the
  session so that a following session is not disturbed
- Large iPhone videos no longer fail at 100 %: MoseyApp's full rewrite of received videos is
  switched off, and the location is added in place in the form Android reads

## 0.9
- ROMs with their own MoseyApp: it is hidden while the module is active, so the bundled app gets its Wi-Fi permissions
- If the app still cannot take the phone off Wi-Fi, the module does it for the session
- Google Play services flag: waits for the database and retries
- Boot protection: a watchdog for boots that never complete, and the app hiding is undone after an unfinished boot
- Files mounted at boot are copied to memory first, so `/data` is not held at shutdown
- Report and logs now show what the radio received and why a session could fail; automatic reports run at low priority

## 0.8
- Updates show up in the root manager
- Report is now `mosey-report.tar.gz` and includes the Wi-Fi firmware and driver details, to help support other models
- Better on other custom ROMs: the SELinux service list is rebuilt at every boot, and an unexpected SoC name only warns (the firmware check stays)

## 0.7
- No kernel module any more: fast transfer is no longer tied to one kernel build
- Uninstall script undoes the changes made outside the module
- README explains how the module works
