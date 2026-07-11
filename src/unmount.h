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

/* Marks a device "not ready" via Inhibit() so Workbench doesn't show its
 * disk icon, WITHOUT unmounting it -- the device/filesystem is still
 * fully there, just not currently examinable, same mechanism used for an
 * empty floppy drive showing no icon. Much lower-risk than a real
 * unmount, and side-steps ACTION_DIE entirely (no "busy" refusal
 * possible). Reversible: Inhibit(name, DOSFALSE) would restore it, though
 * nothing currently calls that -- the hidden partition reappears on the
 * next real reboot regardless. */
BOOL MB_HideDevice(const char *name);
