/* MultiBootSwitch - config-driven partition switcher
 *
 * Can run either as the sole line of a dedicated dispatcher partition's
 * S:Startup-Sequence ("SYS:C/MultiBootSwitch"), OR as the first line of a real
 * OS partition's own Startup-Sequence (with normal boot content, e.g.
 * SetPatch/LoadWB, continuing after it) -- if the matched rule's target
 * turns out to be the partition already running, MultiBootSwitch does nothing
 * and returns immediately rather than re-chaining into itself, so the
 * calling Startup-Sequence's own remaining lines just continue normally.
 * This matches the original hand-written technique's "stay put" case
 * (a plain fallthrough, no re-Execute).
 *
 * Reads SYS:S/MultiBootSwitch.cfg, evaluates its rules against detected system
 * properties (currently just exec.library version -- see
 * src/config.c's check dispatch table for adding more later). If the
 * matched (or DEFAULT) target is a *different* partition than the one
 * currently running: re-Assigns SYS:/C:/S:/Libs:/Devs:/Fonts:/L:/DH0: to
 * it, removes any partitions in that rule's HIDE= list from the DOS
 * device list for this session (see src/unmount.c), then chains to
 * S:Startup-Sequence (now the target's own) to continue booting.
 *
 * Fail-safe: if the config is missing/unparseable or nothing matches (and
 * there's no DEFAULT), nothing happens at all. A config problem must
 * never break the boot, and must never recurse.
 */
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/lists.h>
#include <exec/memory.h>
#include <exec/resident.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <workbench/startup.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/input.h>
#include <devices/inputevent.h>
#include <hardware/cia.h>

#include "config.h"
#include "unmount.h"

struct ExecBase *SysBase;
struct DosLibrary *DOSBase;
struct Device *InputBase;

/* Referenced (but never actually set, since this always runs from a CLI
 * Startup-Sequence context) by _start() in support/gcc8_c_support.c --
 * the symbol still needs to exist for the link to succeed. */
struct WBStartup *WBStartupMsg;

/* Compares two volume-ish names case-insensitively, ignoring any trailing
 * ':' on either side (so "WB32" and "WB32:" are considered equal). */
static int name_len(const char *s) {
	int n = 0;
	while (s[n] && s[n] != ':') n++;
	return n;
}
static int names_match(const char *a, const char *b) {
	int la = name_len(a), lb = name_len(b);
	int i;
	if (la != lb)
		return 0;
	for (i = 0; i < la; i++) {
		char ca = a[i], cb = b[i];
		if (ca >= 'a' && ca <= 'z') ca -= 32;
		if (cb >= 'a' && cb <= 'z') cb -= 32;
		if (ca != cb)
			return 0;
	}
	return 1;
}

/* Static, not stack-local: this struct (~3.3KB: 16 rules x ~200 bytes) plus
 * MB_LoadConfig's own large line buffers would otherwise overflow
 * AmigaOS's small default CLI stack (often just 4096 bytes) -- this must
 * run reliably from an unattended Startup-Sequence, not depend on the
 * boot environment remembering to run "Stack NNNN" first. */
static struct MB_Config config;

/* Compares handlers as well as names: one line may give the device name and
 * the other the volume name of the same partition. */
static BOOL is_protected(const char *name) {
	struct MsgPort *task = MB_FindHandler(name);
	unsigned char i;
	for (i = 0; i < config.protectCount; i++)
		if (names_match(name, config.protect[i])
		    || (task && task == MB_FindHandler(config.protect[i])))
			return TRUE;
	return FALSE;
}

/* Build date/time baked in at compile time via string literal
 * concatenation -- kept as a single zero-argument Printf() call (see
 * print_version() below), not a %s substitution, since vararg Printf()
 * calls with actual arguments were found to not marshal correctly under
 * this toolchain's -DNO_INLINE_STDARG build (see README/memory notes);
 * zero-arg Printf() of a plain string is unaffected and was already used
 * elsewhere in this file (the missing-config message below). */
#define MB_VERSION "0.4"
#define MB_VERDATE "28.12.2026"
#define MB_VERSION_LINE "MultiBootSwitch " MB_VERSION " -- built " __DATE__ " " __TIME__ "\n"
__attribute__((used)) static const char verstag[] = "$VER: MultiBootSwitch " MB_VERSION " (" MB_VERDATE ")";

/* GetArgStr() isn't in this SDK's auto-generated clib/dos_protos.h, but
 * it IS a real, callable macro in inline/dos.h (which <proto/dos.h>
 * already pulls in) -- confirmed present before using it, same pattern
 * as Inhibit() elsewhere in this project. Returns the raw text typed
 * after the command name at the CLI (empty string if none, e.g. when
 * run unattended from a Startup-Sequence). */
static BOOL wants_version(void) {
	STRPTR args = GetArgStr();
	while (*args == ' ' || *args == '\t')
		args++;
	return args[0] == '?';
}

/* "MultiBootSwitch debug" enables the diagnostic prints scattered through
 * switch_to()/main() (what SYS:/S: resolve to at each step, Execute()'s
 * return value, etc) -- added while chasing a real assign/Execute bug on
 * real hardware; kept as an opt-in flag rather than deleted outright,
 * since it's genuinely useful for diagnosing a similar issue again on a
 * different setup, but silent by default so normal boots aren't noisy. */
static BOOL debugMode = FALSE;

static BOOL wants_debug(const char *args) {
	while (*args == ' ' || *args == '\t')
		args++;
	return (args[0] == 'd' || args[0] == 'D')
	    && (args[1] == 'e' || args[1] == 'E')
	    && (args[2] == 'b' || args[2] == 'B')
	    && (args[3] == 'u' || args[3] == 'U')
	    && (args[4] == 'g' || args[4] == 'G');
}

static void print_version(void) {
	(void)*(const volatile char *)verstag;      /* or the linker drops it */
	Printf(MB_VERSION_LINE);
	Printf("Config-driven AmigaOS partition switcher\n");
	Printf("Copyright (c) 2026 John Hertell -- MIT License\n");
	Printf("Code by Claude (Anthropic) -- github.com/ChuckyGang/MultiBootSwitch\n");
}

/* AssignLock() can fail outright against a name that's already assigned
 * to something -- and SYS:/C:/S:/Libs:/Devs:/Fonts:/L: are NOT blank
 * slates when switch_to() runs: Kickstart's own RDB boot-priority process
 * already assigned SYS: (and everything relative to it) to whichever
 * partition actually booted, before MultiBootSwitch's own Startup-Sequence line
 * ever ran. Clearing the old assign first (AssignLock(name, 0), the
 * standard AmigaOS removal idiom) is required for AssignLock() to
 * actually replace it -- without this, every assign_to() call here was
 * silently failing (return value was never checked), leaving SYS:/S:/etc
 * still pointing at the ORIGINAL boot partition the whole time. Confirmed
 * on real hardware: switching to a different partition still ran the
 * ORIGINAL partition's own S:Startup-Sequence, not the target's. */
static BOOL assign_to(const char *name, const char *target) {
	BPTR lock = Lock((CONST_STRPTR)target, ACCESS_READ);
	if (!lock)
		return FALSE;
	AssignLock((CONST_STRPTR)name, (BPTR)0);
	if (!AssignLock((CONST_STRPTR)name, lock)) {
		UnLock(lock);
		return FALSE;
	}
	return TRUE;
}

/* Establishes SOME valid T: assign, needed before chaining -- but
 * deliberately NOT pointed at "RAM:T" itself. A normal Startup-Sequence's
 * own early lines (typically "MakeDir RAM:T" + "Assign T: RAM:T" near the
 * top) would establish the "real" T: before anything needs it -- but
 * MultiBootSwitch IS that early part of the chain now (either the whole content
 * of a dedicated dispatcher partition, or line 1 before the target's own
 * such lines would run), so nothing else does yet, and AmigaDOS's
 * Execute() mechanism (used both by our own chaining Execute() call below
 * and by any nested "Execute" line inside the target's own
 * Startup-Sequence) needs T: to exist to build its internal temp command
 * file. Confirmed on real hardware this is a real requirement: without
 * any T:, chaining into AmigaOS 3.9 failed with "EXECUTE: Can't open
 * T:Command-N-TM ... object not found" partway through its own (more
 * elaborate than a simple baseline target's) Startup-Sequence.
 *
 * Originally this created/assigned "RAM:T" directly -- but that IS the
 * exact path the target's own Startup-Sequence wants to create for
 * itself, so its own "MakeDir RAM:T" line then found it already there
 * and complained (harmless, but confirmed on real hardware: real,
 * confusing, avoidable noise on every single switch, not what a normal
 * boot would ever show). Using a private scratch dir instead means the
 * target's own "MakeDir RAM:T" succeeds exactly as it would if MultiBootSwitch
 * had never touched T: at all, and its own later "Assign T: RAM:T" line
 * (if present) simply takes over from this placeholder.
 *
 * Deliberately does NOT check "is T: already assigned?" via Lock("T:")
 * first -- confirmed on real hardware that this backfires badly: if T:
 * has NEVER been assigned to anything, Lock() on a name AmigaDOS doesn't
 * recognize at all triggers the classic "Please insert volume T in any
 * drive" requester, which BLOCKS the boot until Retry/Cancel is clicked.
 * Unconditionally clearing any existing assign first (AssignLock(name,
 * 0) -- a DOS-list operation, not path resolution, so it has no such
 * side effect) and reassigning is simpler and safer than trying to
 * "check first". */
static void ensure_ram_t(void) {
	BPTR lock = CreateDir((CONST_STRPTR)"RAM:T-MultiBootSwitch");
	if (!lock)
		lock = Lock((CONST_STRPTR)"RAM:T-MultiBootSwitch", ACCESS_READ); /* already exists */
	if (lock) {
		AssignLock((CONST_STRPTR)"T", (BPTR)0);
		AssignLock((CONST_STRPTR)"T", lock);
	}
}

/* Diagnostic -- prints what a logical name actually resolves to right
 * now. Only active under "MultiBootSwitch debug" (see wants_debug() above). */
static void debug_name(const char *label, const char *logicalName) {
	char resolved[MULTIBOOTSWITCH_NAME_LEN + 2];
	BPTR lock;
	ULONG args[2];

	if (!debugMode)
		return;

	resolved[0] = '\0';
	lock = Lock((CONST_STRPTR)logicalName, ACCESS_READ);
	if (lock) {
		NameFromLock(lock, (STRPTR)resolved, sizeof(resolved) - 1);
		UnLock(lock);
	} else {
		int j = 0;
		const char *msg = "<Lock failed>";
		while (msg[j] && j < (int)sizeof(resolved) - 1) { resolved[j] = msg[j]; j++; }
		resolved[j] = '\0';
	}
	args[0] = (ULONG)label;
	args[1] = (ULONG)resolved;
	VPrintf((CONST_STRPTR)"MultiBootSwitch DEBUG: %s -> '%s'\n", args);
}

/* Finds a module in one of exec's module tables (ResModules, KickTagPtr):
 * pointers to Resident structures, ended by 0, where an entry with bit 31
 * set is the address at which the table goes on. Returns the entry, or 0. */
static ULONG *find_module_entry(APTR table, const struct Resident *res) {
	ULONG *p = (ULONG *)table;

	while (p && *p) {
		if (*p & 0x80000000UL)
			p = (ULONG *)(*p & 0x7fffffffUL);
		else if (*p == (ULONG)res)
			return p;
		else
			p++;
	}
	return 0;
}

/* Takes the boot partition's workbench.library and icon.library out of the
 * system, so that the target gets its own.
 *
 * Up to 3.1 both are in ROM. From Kickstart 3.2 (exec 47) the ROM only has
 * small stubs, which load the real files from LIBS: of the partition the
 * Amiga booted from -- before its Startup-Sequence, so before we run -- and
 * put them in the stubs' place in ResModules. The first OpenLibrary() then
 * starts them from there, without looking in LIBS: again. If they are older
 * than what the target wants, its LoadWB stops with "invalid resident
 * library", the EndCLI after it closes the window, and all that is left is
 * an empty Workbench screen.
 *
 * At boot neither has been started yet, so it is enough to take them out of
 * ResModules: the entry is turned into a link to the one after it, which is
 * how exec's tables skip something. One that was started already is also
 * taken out of the library list. It is unlinked, not freed: whoever uses it
 * can go on doing so. Such nodes go into a list of their own that is never
 * freed, because a later expunge would Remove() them once more, and that
 * must hit valid links. */
static void drop_boot_libraries(void) {
	static const char *const names[2] = { "workbench.library", "icon.library" };
	struct Library *lib[2];
	ULONG *entry[2];
	struct List *parked;
	int i;

	if (SysBase->LibNode.lib_Version < 47)
		return;
	parked = (struct List *)AllocMem(sizeof(struct List), MEMF_PUBLIC | MEMF_CLEAR);
	if (!parked)
		return;
	parked->lh_Head = (struct Node *)&parked->lh_Tail;
	parked->lh_TailPred = (struct Node *)&parked->lh_Head;

	Forbid();
	for (i = 0; i < 2; i++) {
		struct Resident *res = FindResident((CONST_STRPTR)names[i]);

		lib[i] = (struct Library *)FindName(&SysBase->LibList, (CONST_STRPTR)names[i]);
		entry[i] = 0;
		if (res && find_module_entry(SysBase->KickTagPtr, res)) {
			/* Made resident on purpose (LoadModule): leave it. */
			lib[i] = 0;
			continue;
		}
		/* Only what came from disk, never what is in ROM. */
		if (lib[i] && !TypeOfMem(lib[i]->lib_IdString))
			lib[i] = 0;
		if (res && TypeOfMem(res))
			entry[i] = find_module_entry(SysBase->ResModules, res);
	}
	/* Workbench already running (started by hand, not at boot)? Then
	 * leave both alone. */
	if (lib[0] && lib[0]->lib_OpenCnt) {
		lib[0] = lib[1] = 0;
		entry[0] = entry[1] = 0;
	}
	for (i = 0; i < 2; i++) {
		if (entry[i])
			*entry[i] = 0x80000000UL | (ULONG)(entry[i] + 1);
		if (lib[i]) {
			Remove(&lib[i]->lib_Node);
			AddTail(parked, &lib[i]->lib_Node);
		}
	}
	Permit();

	if (debugMode) {
		for (i = 0; i < 2; i++) {
			ULONG args[3];
			args[0] = (ULONG)names[i];
			args[1] = (ULONG)(entry[i] ? "dropped" : "kept");
			args[2] = (ULONG)(lib[i] ? "dropped" : "none to drop");
			VPrintf((CONST_STRPTR)"MultiBootSwitch DEBUG: boot partition's %s: module %s, library %s\n", args);
		}
	}
	if (!lib[0] && !lib[1])
		FreeMem(parked, sizeof(struct List));
}

static void switch_to(const char *boot) {
	char target[MULTIBOOTSWITCH_NAME_LEN + 1];
	int i = 0;
	ULONG dbgArgs[2];

	while (boot[i] && i < MULTIBOOTSWITCH_NAME_LEN - 1) { target[i] = boot[i]; i++; }
	target[i++] = ':';
	target[i] = '\0';

	if (debugMode) {
		dbgArgs[0] = (ULONG)boot;
		dbgArgs[1] = (ULONG)target;
		VPrintf((CONST_STRPTR)"MultiBootSwitch DEBUG: boot='%s' target='%s'\n", dbgArgs);
	}
	debug_name("SYS: before switch", "SYS:");

	assign_to("SYS", target);
	debug_name("SYS: after assign", "SYS:");
	assign_to("C", "SYS:C");
	assign_to("S", "SYS:S");
	debug_name("S: after assign", "S:");
	assign_to("Libs", "SYS:Libs");
	assign_to("Devs", "SYS:Devs");
	assign_to("Fonts", "SYS:Fonts");
	assign_to("L", "SYS:L");
	ensure_ram_t();
	drop_boot_libraries();

	/* Move our own current directory to RAM: before trying to shadow/hide
	 * the old partition below -- our own CLI process still holding a
	 * directory lock on it is one real, legitimate reason a handler would
	 * consider it busy. RAM: is never something we'd need to hide, so
	 * there's no equivalent concern moving there.
	 *
	 * CurrentDir() returns the PREVIOUS lock, transferring ownership to
	 * us -- discarding that return value (as this code used to) leaks a
	 * real outstanding lock on whatever partition we just left, which is
	 * likely the actual reason HIDE= was failing on real hardware even
	 * after this same fix was tried against the wrong target. Must
	 * UnLock() it explicitly. */
	{
		BPTR ramdir = Lock((CONST_STRPTR)"RAM:", ACCESS_READ);
		if (ramdir) {
			BPTR olddir = CurrentDir(ramdir);
			if (olddir)
				UnLock(olddir);
		}
	}

}

/* Unlike the other names in switch_to() (which were already plain
 * logical assigns, freely reassignable), "DH0" is a real device-class DOS
 * entry -- AssignLock() refuses to silently shadow that (confirmed via a
 * live DOS-list dump during testing: fs-uae/uaehf.device registers both a
 * DEVICE entry per hard_drive_N, e.g. "DH1", and a separate VOLUME entry
 * for its label, e.g. "WB32" -- Workbench's icons come from the
 * volume-class entry, matching what MB_UnmountDevice searches). Remove
 * the conflicting device entry first (declines gracefully if busy, same
 * as any other MB_UnmountDevice call), matching the proven hand-written
 * "Assign DH0: SYS:" technique this project replaces.
 *
 * Opt-in per rule/DEFAULT via ASSIGN=DH0 -- this used to happen
 * unconditionally for every switch, but not every deployment wants DH0:
 * pointed at the boot target, so it's config-driven now.
 *
 * Deliberately NOT part of switch_to(): switch_to() is skipped entirely
 * when we're already on the matched/DEFAULT target (nothing to
 * reassign), but DH0: isn't something Kickstart's own RDB boot-priority
 * process sets up on its own the way SYS: is -- it needs this to run
 * every time ASSIGN=DH0 applies, whether or not switch_to() ran. */
static void assign_dh0(void) {
	MB_UnmountDevice("DH0");
	assign_to("DH0", "SYS:");
}

/* Is any mouse button held down right now? Then the user wants a plain
 * boot, whatever the rules say.
 *
 * input.device knows all three buttons (and USB mice whose driver feeds
 * it). The left button is also read straight from CIA-A: that works even
 * if input.device missed the press because the button was already down at
 * reset, and the line has a real pull-up, so it cannot float. The other
 * two are deliberately NOT read from POTGOR: they depend on how POTGO is
 * set up, and a false "pressed" would turn every switch off. */
static BOOL mouse_button_held(void) {
	volatile struct CIA *ciaa = (volatile struct CIA *)0xbfe001UL;
	struct MsgPort *port;
	struct IOStdReq *req;
	BOOL held = FALSE;

	if (!(ciaa->ciapra & CIAF_GAMEPORT0))
		return TRUE;

	port = CreateMsgPort();
	if (!port)
		return FALSE;
	req = (struct IOStdReq *)CreateIORequest(port, sizeof(struct IOStdReq));
	if (req) {
		if (OpenDevice((CONST_STRPTR)"input.device", 0, (struct IORequest *)req, 0) == 0) {
			InputBase = req->io_Device;
			held = (PeekQualifier() & (IEQUALIFIER_LEFTBUTTON
			        | IEQUALIFIER_RBUTTON | IEQUALIFIER_MIDBUTTON)) != 0;
			CloseDevice((struct IORequest *)req);
		}
		DeleteIORequest((APTR)req);
	}
	DeleteMsgPort(port);
	return held;
}

int main(void) {
	const struct MB_Rule *rule;
	const char *targetBoot = 0;
	const char *hideList[MULTIBOOTSWITCH_HIDE_MAX];
	unsigned char hideCount = 0;
	BOOL assignDH0 = FALSE;
	char curVolume[MULTIBOOTSWITCH_NAME_LEN + 2];
	struct MsgPort *curHandler = 0;
	unsigned char h;

	SysBase = *(struct ExecBase **)4UL;

	DOSBase = (struct DosLibrary *)OpenLibrary("dos.library", 37);
	if (!DOSBase)
		return RETURN_FAIL;

	/* "MultiBootSwitch ?" prints copyright/build info and does nothing else --
	 * no config load, no switching, no side effects at all. Checked
	 * before anything else in main() specifically to guarantee that. */
	if (wants_version()) {
		print_version();
		CloseLibrary((struct Library *)DOSBase);
		return RETURN_OK;
	}
	debugMode = wants_debug((const char *)GetArgStr());

	/* Before the config is even read, so it is also a way out of a bad
	 * config. Nothing is assigned or hidden: the calling
	 * Startup-Sequence just goes on with its next line. */
	if (mouse_button_held()) {
		Printf("MultiBootSwitch: mouse button held -- boot switch skipped\n");
		CloseLibrary((struct Library *)DOSBase);
		return RETURN_OK;
	}

	/* What partition are we actually running from right now? Needed to
	 * detect "the matched target is where we already are" before doing
	 * anything else. */
	curVolume[0] = '\0';
	{
		BPTR curLock = Lock((CONST_STRPTR)"SYS:", ACCESS_READ);
		if (curLock) {
			NameFromLock(curLock, (STRPTR)curVolume, sizeof(curVolume) - 1);
			curHandler = ((struct FileLock *)BADDR(curLock))->fl_Task;
			UnLock(curLock);
		}
	}

	if (!MB_LoadConfig(&config)) {
		/* Missing config is a setup mistake, not a normal "stay put" case
		 * -- make it visible rather than silently doing nothing, so it
		 * doesn't look like the tool just isn't working. */
		Printf("MultiBootSwitch: SYS:S/MultiBootSwitch.cfg not found -- no boot switch applied\n");
	}
	rule = MB_MatchRule(&config);

	if (rule) {
		targetBoot = rule->boot;
		for (h = 0; h < rule->hideCount; h++)
			hideList[hideCount++] = rule->hide[h];
		assignDH0 = rule->assignDH0;
	} else if (config.hasDefault) {
		targetBoot = config.defaultBoot;
		for (h = 0; h < config.defaultHideCount; h++)
			hideList[hideCount++] = config.defaultHide[h];
		assignDH0 = config.defaultAssignDH0;
	}
	/* else: no config / no match / no default -- nothing to do. */

	if (targetBoot) {
		/* BOOT= can be a device name (WB31) while SYS: gives the volume
		 * name (Workbench3.1), so compare the handlers too. Missing this
		 * would start our own Startup-Sequence over and over. */
		BOOL alreadyThere = (curVolume[0] && names_match(curVolume, targetBoot))
			|| (curHandler && curHandler == MB_FindHandler(targetBoot));

		if (debugMode) {
			ULONG args[2];
			args[0] = (ULONG)(rule ? "RULE" : "DEFAULT");
			args[1] = (ULONG)targetBoot;
			VPrintf((CONST_STRPTR)"MultiBootSwitch DEBUG: using %s with BOOT=%s\n", args);
		}

		if (!alreadyThere)
			switch_to(targetBoot);

		if (assignDH0)
			assign_dh0();

		for (h = 0; h < hideCount; h++) {
			const char *result = "protected, not hidden";

			if (!is_protected(hideList[h]))
				result = MB_HideDevice(hideList[h]) ? "hidden" : "not found";
			if (debugMode) {
				ULONG args[2];
				args[0] = (ULONG)hideList[h];
				args[1] = (ULONG)result;
				VPrintf((CONST_STRPTR)"MultiBootSwitch DEBUG: HIDE %s: %s\n", args);
			}
		}

		if (!alreadyThere) {
			BPTR newInput;

			/* The script-reading loop (whether Execute() or the CLI's own
			 * native one below) requires the script protection bit --
			 * set it defensively rather than assuming whatever created the
			 * target's Startup-Sequence already did. */
			debug_name("S: right before chaining", "S:");
			SetProtection((CONST_STRPTR)"S:Startup-Sequence", FIBF_SCRIPT);

			/* Swap the CALLING CLI's own script input directly to the
			 * target's Startup-Sequence, so the SAME process/screen just
			 * keeps going -- as if it had always been reading the target's
			 * script -- instead of Execute() spawning a SEPARATE nested CLI
			 * (which is its own, separate screen once LoadWB runs inside
			 * it). That separate-screen approach worked functionally (the
			 * earlier assign/EOF-seek fixes are proven correct: the right
			 * content really did run), but left the ORIGINAL boot screen
			 * needing its own cleanup afterward -- which could only run
			 * AFTER the entire target boot (including LoadWB) had already
			 * finished, since Execute() is synchronous. Every cleanup
			 * attempt (EndCLI, Quit, NIL:-redirected combinations of both)
			 * either left that old screen open or flashed it briefly on
			 * real hardware. Replacing cli_CurrentInput avoids the separate
			 * screen ever being created in the first place, so there's
			 * nothing left over to clean up: the target's own
			 * Startup-Sequence (including its own EndCLI/LoadWB, exactly
			 * like a normal, non-MultiBootSwitch boot) runs to completion in the
			 * ORIGINAL screen. */
			newInput = Open((CONST_STRPTR)"S:Startup-Sequence", MODE_OLDFILE);
			if (newInput) {
				struct Process *me = (struct Process *)FindTask(NULL);
				struct CommandLineInterface *cli =
					(struct CommandLineInterface *)BADDR(me->pr_CLI);
				if (cli) {
					/* Typed by hand in a Shell there is no script: the
					 * current input is then the Shell's own console,
					 * which it still needs. Closing that crashed it. */
					if (cli->cli_CurrentInput
					    && cli->cli_CurrentInput != cli->cli_StandardInput)
						Close(cli->cli_CurrentInput);
					cli->cli_CurrentInput = newInput;
				} else {
					Close(newInput); /* shouldn't happen, but don't leak if it does */
				}
			} else {
				/* Couldn't open the target's Startup-Sequence directly --
				 * fall back to the old Execute()-based chaining (proven to
				 * at least run the right content, even if it leaves the
				 * original screen needing cleanup) rather than leaving the
				 * calling CLI with nothing to do at all. */
				LONG execResult = Execute((CONST_STRPTR)"S:Startup-Sequence", 0, 0);
				if (debugMode) {
					ULONG dbgArgs[1];
					dbgArgs[0] = (ULONG)execResult;
					VPrintf((CONST_STRPTR)"MultiBootSwitch DEBUG: Execute() fallback returned %ld\n", dbgArgs);
				}
				{
					struct Process *me = (struct Process *)FindTask(NULL);
					struct CommandLineInterface *cli =
						(struct CommandLineInterface *)BADDR(me->pr_CLI);
					if (cli && cli->cli_CurrentInput)
						Seek(cli->cli_CurrentInput, 0, OFFSET_END);
				}
			}
		}
		/* else: already on the target partition -- return and let
		 * whatever Startup-Sequence invoked us continue with its own
		 * next lines, instead of re-chaining into ourselves. */
	}

	CloseLibrary((struct Library *)DOSBase);
	return RETURN_OK;
}
