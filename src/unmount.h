#pragma once
#include <exec/types.h>
#include <exec/ports.h>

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

/* Finds the handler of a partition by device name (WB31), or by volume name
 * (Workbench3.1) if there is no such device. Two names with the same handler
 * are the same partition. Returns 0 if not found or not started. */
struct MsgPort *MB_FindHandler(const char *name);

/* Removes a partition's volume from the DOS list to hide it from Workbench
 * (name as for MB_FindHandler; the device entry always stays),
 * deliberately WITHOUT asking via ACTION_DIE first (unlike
 * MB_UnmountDevice above) -- this runs so early in boot that nothing
 * should legitimately have it open yet, and ACTION_DIE was observed
 * persistently declining on real hardware for unknown reasons anyway.
 * (Inhibit() was tried first instead of removal -- confirmed on real
 * hardware it backfires for a hard-drive partition: something still
 * tries to access an inhibited volume and triggers a blocking "Please
 * replace volume" requester, worse than doing nothing.) Reappears on the
 * next real reboot. Returns FALSE if there was no such partition, or it
 * had no volume to hide. */
BOOL MB_HideDevice(const char *name);
