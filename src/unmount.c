/* MB_UnmountDevice adapted from DiskPart's proven UnmountDevice() pattern
 * (src/quickformat.c:287-326 in /home/john/Documents/Code/DiskPart),
 * stripped of DiskPart's locale-string error reporting -- this runs
 * unattended at boot, best-effort, no user-facing messages needed.
 *
 * Searches LDF_DEVICES | LDF_VOLUMES (not just LDF_DEVICES like DiskPart's
 * original, which targets raw device nodes): fs-uae/uaehf.device
 * registers both a DEVICE entry per hard_drive_N (e.g. "DH1") and a
 * separate VOLUME entry for its label (e.g. "WB32") -- confirmed by
 * dumping the live DOS list during testing.
 *
 * Only used internally now, to shadow DH0: during a partition switch
 * (switch_to() in main.c) -- NOT for the user-facing HIDE=/PROTECT=
 * mechanism, which uses MB_HideDevice() below instead. Real-hardware
 * testing (Amiberry) found ACTION_DIE genuinely, persistently declining
 * (not just fs-uae's always-busy emulation quirk) for a volume the user
 * only wanted hidden cosmetically, not truly unmounted -- retried 5x with
 * delays, declined identically every time, cause not identified. Since
 * hiding the Workbench icon was the actual requirement (not a true
 * unmount), MB_HideDevice()'s Inhibit()-based approach sidesteps
 * ACTION_DIE entirely and is lower-risk for that purpose anyway.
 */
#include "unmount.h"
#include <exec/types.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/dos.h>

#define MB_DOSLIST_CLASSES (LDF_DEVICES | LDF_VOLUMES)

BOOL MB_UnmountDevice(const char *name) {
	struct DosList *dl, *de;
	struct MsgPort *task = NULL;

	if (!name || !name[0])
		return FALSE;

	/* Is it mounted? Grab the handler port while we hold the list lock. */
	dl = LockDosList(MB_DOSLIST_CLASSES | LDF_READ);
	de = FindDosEntry(dl, (CONST_STRPTR)name, MB_DOSLIST_CLASSES);
	if (de) task = de->dol_Task;
	UnLockDosList(MB_DOSLIST_CLASSES | LDF_READ);
	if (!de)
		return TRUE; /* not mounted -- nothing to do */

	/* Ask the handler to flush and quit. ACTION_DIE returns DOSFALSE when
	 * the volume is in use (open files/locks), which keeps us from
	 * yanking a busy device out from under something. */
	if (task) {
		if (!DoPkt(task, ACTION_DIE, 0, 0, 0, 0, 0))
			return FALSE;
	}

	/* Remove the device node so the now-dead handler can't be restarted
	 * on stale (possibly re-allocated) state. */
	dl = LockDosList(MB_DOSLIST_CLASSES | LDF_WRITE);
	de = FindDosEntry(dl, (CONST_STRPTR)name, MB_DOSLIST_CLASSES);
	if (de)
		RemDosEntry(de);
	UnLockDosList(MB_DOSLIST_CLASSES | LDF_WRITE);

	return TRUE;
}

/* Inhibit() isn't in this SDK's auto-generated clib/dos_protos.h, but it
 * IS a real, callable macro in inline/dos.h (which <proto/dos.h> already
 * pulls in) -- confirmed present before using it. */

BOOL MB_HideDevice(const char *name) {
	char target[40]; /* plenty for any DOS device/volume name + ':' */
	int i = 0;

	if (!name || !name[0])
		return FALSE;

	while (name[i] && i < (int)sizeof(target) - 2) { target[i] = name[i]; i++; }
	target[i++] = ':';
	target[i] = '\0';

	return Inhibit((CONST_STRPTR)target, DOSTRUE);
}
