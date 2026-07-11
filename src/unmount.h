#pragma once
#include <exec/types.h>

/* Removes a mounted DOS device/volume from the active device list for this
 * session (it will reappear on the next real reboot). Gracefully declines
 * if the volume is in use (open files/locks) rather than force-removing a
 * busy device. Returns TRUE if removed (or if it wasn't mounted to begin
 * with -- nothing to do), FALSE if in use. Used internally to shadow DH0:
 * during a partition switch -- NOT used for the user-facing HIDE=/PROTECT=
 * mechanism (see MB_HideDevice below), since a real, persistently busy
 * handler (confirmed on real hardware, cause unknown) can make this
 * decline forever even when hiding is all that's actually wanted. */
BOOL MB_UnmountDevice(const char *name);

/* Removes a device/volume from the DOS list to hide it from Workbench,
 * deliberately WITHOUT asking via ACTION_DIE first (unlike
 * MB_UnmountDevice above) -- this runs so early in boot that nothing
 * should legitimately have it open yet, and ACTION_DIE was observed
 * persistently declining on real hardware for unknown reasons anyway.
 * (Inhibit() was tried first instead of removal -- confirmed on real
 * hardware it backfires for a hard-drive partition: something still
 * tries to access an inhibited volume and triggers a blocking "Please
 * replace volume" requester, worse than doing nothing.) Reappears on the
 * next real reboot. Always returns TRUE (removal isn't gated on
 * anything that could fail in a way worth reporting). */
BOOL MB_HideDevice(const char *name);
