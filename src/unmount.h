#pragma once
#include <exec/types.h>

/* Removes a mounted DOS device/volume from the active device list for this
 * session (it will reappear on the next real reboot). Gracefully declines
 * if the volume is in use (open files/locks) rather than force-removing a
 * busy device. Returns TRUE if removed (or if it wasn't mounted to begin
 * with -- nothing to do), FALSE if in use. */
BOOL MB_UnmountDevice(const char *name);
