/* MB_UnmountDevice adapted from DiskPart's proven UnmountDevice() pattern
 * (src/quickformat.c:287-326 in DiskPart/AmiPart),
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

/* First tried Inhibit() here (marks a device "not ready" without
 * unmounting, same mechanism an empty floppy drive uses to show no icon)
 * -- confirmed on real hardware this backfires for a hard-drive partition:
 * something (an automatic device poll, not Workbench's icon display
 * specifically) still tries to access an inhibited volume and triggers
 * the classic "Please replace volume X in device X" requester, which
 * BLOCKS the boot until Retry/Cancel is clicked -- worse than just
 * leaving the icon visible. Switched to true removal instead, but
 * deliberately skips ACTION_DIE (unlike MB_UnmountDevice above): this
 * runs so early in boot (right after the Kickstart banner, before even
 * SetPatch) that nothing should legitimately have open files on the
 * volume yet, and ACTION_DIE was observed persistently declining for
 * unknown reasons anyway (5 retries, identical refusal every time --
 * see the RemDosEntry note in MB_UnmountDevice above). Once the entry is
 * fully gone, nothing can poll it and trigger the requester either.
 *
 * The name in the config is normally the DEVICE name (WB31), but the icon
 * belongs to the VOLUME, which can be called something else (Workbench3.1).
 * Both entries point to the same handler, so that is how the volume is
 * found. The device entry must stay: removing it does not hide anything,
 * and DiskChange needs it to bring the volume back. */
struct MsgPort *MB_FindHandler(const char *name) {
	struct DosList *dl, *de;
	struct MsgPort *task = NULL;

	if (!name || !name[0])
		return NULL;

	dl = LockDosList(MB_DOSLIST_CLASSES | LDF_READ);
	de = FindDosEntry(dl, (CONST_STRPTR)name, LDF_DEVICES);
	if (!de)
		de = FindDosEntry(dl, (CONST_STRPTR)name, LDF_VOLUMES);
	if (de)
		task = de->dol_Task;
	UnLockDosList(MB_DOSLIST_CLASSES | LDF_READ);
	return task;
}

/* Removes every volume entry that belongs to this handler. */
static BOOL remove_volumes(struct MsgPort *task) {
	struct DosList *dl, *de;
	BOOL removed = FALSE;

	dl = LockDosList(LDF_VOLUMES | LDF_WRITE);
	de = NextDosEntry(dl, LDF_VOLUMES);
	while (de) {
		/* Step on first: a removed entry has no next one. */
		struct DosList *next = NextDosEntry(de, LDF_VOLUMES);
		if (de->dol_Task == task) {
			RemDosEntry(de);
			removed = TRUE;
		}
		de = next;
	}
	UnLockDosList(LDF_VOLUMES | LDF_WRITE);
	return removed;
}

BOOL MB_HideDevice(const char *name) {
	/* The packet carries a BCPL pointer, so this must be long aligned. */
	static struct InfoData info __attribute__((aligned(4)));
	struct MsgPort *task = MB_FindHandler(name);

	if (!task)
		return FALSE;
	if (remove_volumes(task))
		return TRUE;

	/* No volume yet: the handler may still be starting. It answers this
	 * harmless question (the one Info asks) only when it is up, so look
	 * once more after that. */
	DoPkt(task, ACTION_DISK_INFO, MKBADDR(&info), 0, 0, 0, 0);
	return remove_volumes(task);
}
