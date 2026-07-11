/* Adapted from DiskPart's proven UnmountDevice() pattern
 * (src/quickformat.c:287-326 in /home/john/Documents/Code/DiskPart),
 * stripped of DiskPart's locale-string error reporting -- this runs
 * unattended at boot, best-effort, no user-facing messages needed.
 *
 * Searches LDF_DEVICES | LDF_VOLUMES (not just LDF_DEVICES like DiskPart's
 * original, which targets raw device nodes): a mounted partition's
 * Workbench icon corresponds to a *volume*-class DOS list entry (its own
 * disk label), a separate entry from the device-class node (e.g. "DH1")
 * fs-uae/uaehf.device also registers -- confirmed by dumping the live DOS
 * list during testing. Hiding the icon requires removing the volume entry.
 *
 * Note on testing: fs-uae's directory-mounted uaehf.device volumes (used
 * for this project's own test/ fixtures) don't appear to honor ACTION_DIE
 * correctly -- it reports busy unconditionally, confirmed by temporarily
 * bypassing the check, which then let the unmount succeed cleanly. Real
 * RDB-partition filesystem handlers (FastFileSystem, PFS3, etc. -- the
 * actual target environment) implement ACTION_DIE properly, matching
 * DiskPart's own field-tested experience, so the safety check stays here
 * as-is; it just can't be fully exercised via this project's own fs-uae
 * test fixture. Verify against a real/RDB-based setup if in doubt.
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
	BOOL diePkt = TRUE;

	if (!name || !name[0])
		return FALSE;

	/* Is it mounted? Grab the handler port while we hold the list lock. */
	dl = LockDosList(MB_DOSLIST_CLASSES | LDF_READ);
	de = FindDosEntry(dl, (CONST_STRPTR)name, MB_DOSLIST_CLASSES);
	if (de) task = de->dol_Task;
	UnLockDosList(MB_DOSLIST_CLASSES | LDF_READ);

	/* TEMPORARY diagnostic -- remove once the real-hardware HIDE= failure
	 * is diagnosed. Prints directly to the CLI screen. Uses VPrintf (an
	 * explicit argument array), not vararg Printf(fmt, ...) -- this
	 * project builds with -DNO_INLINE_STDARG, so a real vararg call
	 * wouldn't marshal correctly into dos.library's calling convention. */
	{
		ULONG args[3];
		args[0] = (ULONG)name;
		args[1] = (ULONG)(de != 0);
		args[2] = (ULONG)(task != 0);
		VPrintf((CONST_STRPTR)"MB_UnmountDevice(%s): found=%ld task=%ld\n", args);
	}

	if (!de)
		return TRUE; /* not mounted -- nothing to do */

	/* Ask the handler to flush and quit. ACTION_DIE returns DOSFALSE when
	 * the volume is in use (open files/locks), which keeps us from
	 * yanking a busy device out from under something. */
	if (task) {
		ULONG args[2];
		diePkt = DoPkt(task, ACTION_DIE, 0, 0, 0, 0, 0);
		args[0] = (ULONG)name;
		args[1] = (ULONG)diePkt;
		VPrintf((CONST_STRPTR)"MB_UnmountDevice(%s): DoPkt ACTION_DIE=%ld\n", args);
		if (!diePkt)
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
