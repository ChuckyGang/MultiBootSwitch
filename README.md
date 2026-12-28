# MultiBootSwitch

> *"Vibecoded software might be argued with, but this is an experiment in
> what AI-assisted development can produce when given a clear goal and a
> demanding user."*

**Director:** John Hertell — john(at)hertell.nu
**Code:** Claude Code (Anthropic)

---

Config-driven AmigaOS partition switcher. Built with the Bartman/Abyss ELF
toolchain (`m68k-amiga-elf-gcc`, `-nostdlib`, ELF + elf2hunk).

Replaces a hand-written boot-time script technique (checking
`exec.library` version, then `Assign`-ing `SYS:`/`C:`/`S:`/`Libs:`/`Devs:`/
`Fonts:`/`L:`/`DH0:` to redirect the boot onto a different partition) with
a compiled tool driven by an editable config file — supports any number of
named boot targets and conditions (not just one hardcoded check), and adds
a feature the hand-written version didn't have: hiding the partition(s)
*not* chosen from the DOS device list for that session, so they don't
clutter Workbench.

## Usage

Running `MultiBootSwitch ?` from a CLI prints copyright info and the build
date/time, then exits immediately — no config is loaded, nothing is
switched or hidden. Useful for checking which build is actually installed
on a given machine.

Running `MultiBootSwitch debug` (in place of a plain `MultiBootSwitch` line in
`Startup-Sequence`) does the normal full switch/hide, but also prints
diagnostic output at each step — what `SYS:`/`S:` actually resolve to
before and after the assign, and (only if the `Execute()` fallback path
is taken — see below) its return value. Silent by default; only useful
when tracking down a similar assign/chaining issue on a different setup.

### Skipping it for one boot

Hold down any mouse button (left, right or middle) while the Amiga boots,
until `MultiBootSwitch: mouse button held -- boot switch skipped` appears.
MultiBootSwitch then does nothing at all: the config file is not read, no
rule or `DEFAULT` is used, nothing is assigned or hidden, and the partition
the Amiga booted from goes on with the rest of its own
`Startup-Sequence`. This is also the way out if a rule sends you to a
partition that does not boot.

- Hold only **one** button. Both together at power-on opens the Kickstart
  early startup menu, as always.
- The button must be down at the moment MultiBootSwitch runs; a short
  click earlier does not count. Let go once the text is shown, since a held
  button can pause output in the Shell window.
- The boot partition needs a normal `Startup-Sequence` after the
  MultiBootSwitch line. On a partition that holds only MultiBootSwitch
  there is nothing to go on with, and you end up in a Shell.

## How it works

`SYS:C/MultiBootSwitch` needs to be a line in the boot partition's
`S:Startup-Sequence` — either the *only* line (a dedicated dispatcher
partition with nothing else on it), **or the first line of a real OS
partition's own Startup-Sequence**, with normal boot content (SetPatch,
LoadWB, etc.) continuing right after it. At startup it:

1. Reads `SYS:S/MultiBootSwitch.cfg` (always resolvable — `SYS:` is established by
   Kickstart's own RDB boot-priority scan before any Startup-Sequence
   runs).
2. Evaluates rules top-to-bottom; first match wins.
3. Checks whether the matched (or `DEFAULT`) target is the partition
   *already running* (via `NameFromLock` on `SYS:`, before any changes).
   If so, **skips the `SYS:`/`C:`/`S:`/etc reassign and the chaining
   `Execute` below** — letting the calling Startup-Sequence continue with
   its own next lines, exactly like the original hand-written "stay put"
   case (a plain fallthrough, no re-`Execute`). This is what makes the
   first form above safe: without it, a real-OS partition whose own
   Startup-Sequence starts with `SYS:C/MultiBootSwitch` would recurse into
   itself forever the moment a rule resolved to "stay here." `HIDE=` and
   `ASSIGN=DH0` still apply even in this case, though (see below) — they
   aren't things Kickstart's own boot process sets up on its own just
   because you're already on the right partition.
4. Otherwise: `AssignLock()`-switches `SYS:`/`C:`/`S:`/`Libs:`/`Devs:`/
   `Fonts:`/`L:` to the target partition, establishes `T: RAM:T` (see
   below), then **swaps the calling CLI's own script input directly** to
   `S:Startup-Sequence` (now the target's own), so the *same*
   process/screen just keeps going, reading the target's script, instead
   of spawning a separate one (see below for why).
5. Regardless of step 3/4: reassigns `DH0:` to the target if the matched
   rule/`DEFAULT` has `ASSIGN=DH0` (see the config section below), and
   removes any partitions listed in that rule's `HIDE=` from the DOS
   device list for this session (reappears on the next real reboot).

Three real bugs found on real hardware while getting step 4 right, all
fixed:
- **`AssignLock()` was silently failing on every reassign.** `SYS:`/`C:`/
  `S:`/etc are never blank when `switch_to()` runs — Kickstart's own
  RDB boot-priority process already assigned them to whatever partition
  actually booted, before MultiBootSwitch's own line ever ran, and
  `AssignLock()` can fail outright against a name that's already
  assigned (there's a separate `AssignAdd()` specifically for the
  multi-assign case). The return value was never checked, so every
  assign silently no-op'd, leaving `SYS:`/`S:`/etc still pointing at the
  *original* boot partition the whole time. Fixed by clearing the
  existing assign first (`AssignLock(name, 0)`, the standard removal
  idiom) before setting the new one.
- **The *calling* Startup-Sequence kept running after a successful
  switch.** `SYS:C/MultiBootSwitch` is one line inside a larger script (either
  the dedicated dispatcher's, or — more importantly — a real OS's own
  Startup-Sequence). The first fix attempt called `Execute()` on the
  *target's* Startup-Sequence, which genuinely ran the right content
  (verified via a deliberately blank target file plus `Execute()`
  returning `DOSTRUE`) — but `Execute()` spawns a **separate, nested CLI**
  to interpret it, and once that call returned, control went back to
  whichever script invoked MultiBootSwitch, which just continued to its own
  next line, exactly like any command in a script finishing and the
  script moving on — so WB31's own later lines kept running too, it
  just wasn't the *only* thing that ran.
- **A leftover boot screen needing cleanup, with no clean way to close
  it.** The `Execute()`-based nested CLI above meant the *original* boot
  screen (a full screen, not a small window — AmigaOS boot consoles open
  this way when no other screen exists yet) was left behind once the
  target's own boot (including `LoadWB`, on its *own*, separate screen)
  finished. Every attempted cleanup (seeking the calling CLI's script
  input to EOF, running `EndCLI`/`Quit` via `SystemTagList()`, with and
  without `NIL:`-redirected I/O) either left the old screen open or
  flashed it briefly back to the front on real hardware, since the
  cleanup could only run *after* `Execute()` returned — i.e. after the
  entire target boot, including `LoadWB`, had already finished.

  **Root fix:** stop using `Execute()` to chain at all. Instead, open the
  target's `S:Startup-Sequence` directly and swap it straight into the
  calling CLI's own `cli_CurrentInput` (`FindTask(NULL)` → `pr_CLI` →
  `BADDR()` → `struct CommandLineInterface`) — so the *same* CLI
  process/screen just keeps going, now reading the target's script,
  exactly as if it had always been doing so. No separate nested CLI or
  screen is ever created, so there's nothing left over to clean up: the
  target's own `LoadWB`/`EndCLI` (if present) run on the original screen
  like a normal, non-MultiBootSwitch boot would. `Execute()` is kept only as a
  fallback if opening the target's Startup-Sequence directly fails, so
  the calling CLI is never left with nothing to read at all.

If the config is missing/unparseable or nothing matches (and there's no
`DEFAULT`), no Assign/switch/hide happens and nothing is chained to — a
config problem must never break the boot. But it's also never *silent*:
- If `SYS:S/MultiBootSwitch.cfg` couldn't be opened at all (as opposed to
  existing but being empty), it prints
  `MultiBootSwitch: SYS:S/MultiBootSwitch.cfg not found -- no boot switch applied`.
- Any parse problem *within* the file prints
  `MultiBootSwitch: SYS:S/MultiBootSwitch.cfg line N: <what's wrong>` — an unknown
  top-level keyword, a `RULE` missing `CHECK=`/`BOOT=`, an unrecognized
  `CHECK=` name (so a typo like `CHECK=EXE` instead of `CHECK=EXEC` is
  caught immediately instead of just silently never matching), a
  `DEFAULT` missing `BOOT=`, or any unrecognized token/key on a line. The
  offending rule/line is skipped (not fatal to the rest of the config),
  but you'll always know exactly where and what.

## Config file: `SYS:S/MultiBootSwitch.cfg`

Start from `MultiBootSwitch.cfg.example`: it lists every option with a
comment and an example you can switch on by removing the `;`.

```
; MultiBootSwitch.cfg - rules evaluated top-to-bottom, first match wins
RULE CHECK=CPU COMPARE=GE VALUE=30 AND CHECK=DEVVER PARAM=scsi.device COMPARE=GT VALUE=40012 BOOT=FastSCSI HIDE=Old
RULE CHECK=EXEC COMPARE=GE VALUE=47 BOOT=WB32 HIDE=WB31 ASSIGN=DH0
RULE CHECK=EXEC COMPARE=LT VALUE=47 BOOT=WB31 HIDE=WB32 ASSIGN=DH0
DEFAULT BOOT=WB32

PROTECT=WB32,MASTER
```

- A `RULE` can have multiple `CHECK=`/`COMPARE=`/`VALUE=`/`PARAM=` groups
  joined by a bare `AND` token — **all** conditions must match (AND-only;
  no OR/parentheses, not asked for and real added complexity). `BOOT=`
  and `HIDE=` apply to the rule as a whole, not to any one condition.
- `COMPARE` is one of `GE`/`GT`/`LE`/`LT`/`EQ`, defaulting to `EQ VALUE=1`
  if omitted — so a boolean-style check reads naturally as just
  `CHECK=DEVICE PARAM=gvpscsi.device` ("is this present").
- Checks (`src/config.c`'s `checkTable[]` — adding a new one is one
  function + one table entry, not a rewrite):
  - `CHECK=EXEC` — `exec.library` version (`SysBase->lib_Version`).
  - `CHECK=CPU` — CPU type as an ordinal 0/10/20/30/40/60 for
    68000/010/020/030/040/060 (from `SysBase->AttnFlags`), so
    `VALUE=30` reads as "68030".
  - `CHECK=RAM` — total (not just currently-available) chip+fast RAM, in
    **KB**.
  - `CHECK=DEVICE PARAM=<name>` — 1 if the named device (any driver, not
    hardcoded to SCSI — e.g. `gvpscsi.device`, `ncr.device`) opens
    successfully, else 0. For detecting specific hardware/controllers,
    including kickstart-switch/multi-controller setups.
  - `CHECK=DEVVER PARAM=<name>` — the named device's version as
    `major*1000+revision` if it opens, else 0 (e.g. a device reporting
    40.12 gives `40012`) — **not the same scale as `CHECK=EXEC`/`CHECK=CPU`**,
    which are plain major-version ordinals. This finer scale matters
    because a driver update (e.g. a newer scsi.device) commonly only
    bumps the revision, not the major version — collapsing to the major
    version alone would make "upgraded" and "stock" indistinguishable.
    Generalizes "scsi.device version" to any device.
    - A 1-2 digit `VALUE=` (e.g. `VALUE=41`) is auto-scaled to
      `major*1000` (revision 0) as a convenience for whole-major-version
      comparisons, e.g. "is this a 41.x device or newer" (a different
      chipset/driver generation entirely). A 3+ digit `VALUE=` is always
      taken literally, never reinterpreted — there's no digit-count rule
      that could safely guess intent past that point. **This does not
      help pin an exact revision threshold**: `COMPARE=GT VALUE=40`
      auto-scales to `40000`, which a stock 40.12 device (`40012`) still
      satisfies. To detect "newer than my specific stock revision", type
      the full combined number (e.g. `VALUE=40012`), not the bare major
      version.
- `HIDE=` is a comma-separated list of partitions to hide from Workbench
  after switching (optional, per-rule), given by **device name** (`WB31`,
  `DH1`; `Info` lists them under "Unit"), whatever their volumes are called.
  A volume name works too, if no device has that name. `BOOT=` and
  `PROTECT=` take the same names. Only the volume is taken out of the DOS
  list, never the device. It reappears on the
  next real reboot, or with `DiskChange` (see below). Deliberately does
  **not** ask permission via `ACTION_DIE` first (unlike the internal `DH0:` shadow-assign) — this
  runs so early in boot (right after the Kickstart banner, before even
  `SetPatch`) that nothing should legitimately have the volume open yet,
  and real-hardware testing found `ACTION_DIE` persistently declining for
  reasons never identified regardless. (`Inhibit()` — marking the device
  "not ready" without removing it, same mechanism an empty floppy drive
  uses to show no icon — was tried first as a lower-risk alternative, but
  confirmed on real hardware to backfire for a hard-drive partition:
  something still tries to access an inhibited volume and triggers a
  blocking "Please replace volume" requester, worse than doing nothing.)
  - **To get a hidden partition back without rebooting**, type
    `DiskChange WB32:` in a Shell. Its icon returns to the desktop until
    the next reboot; `SYS:` does not change.
  - Use the *device* name here, which can differ from the volume name:
    `DiskChange DH1:` if the partition is called that. `Info` lists both.
  - Hiding removes only the volume's name; the partition stays mounted. So
    its files can be used from the Shell all the time, by device name:
    `List WB32:`.
- `PROTECT=name1,name2` (top-level, not per-rule) — these are **never**
  auto-hidden by any rule's `HIDE=`, regardless of which rule matches. A
  persistent safety net independent of any single rule's config, so a
  future config edit can't accidentally hide something critical.
- `DEFAULT BOOT=...` is the fallback if no rule matches. It can carry its
  own `HIDE=` too (`DEFAULT BOOT=WB31 HIDE=WB32`) — the default-fallback
  path isn't second-class, it hides just like a matched `RULE` does.
- `ASSIGN=DH0` (optional, per-`RULE`/`DEFAULT`) — also reassigns `DH0:` to
  the target partition, matching the original hand-written technique's
  `Assign DH0: SYS:` line. **Opt-in, not automatic** — a rule/`DEFAULT`
  without `ASSIGN=DH0` leaves `DH0:` untouched. Only `DH0` is recognized
  right now (any other `ASSIGN=` value is a config error, same
  line-numbered reporting as everything else).

No GUI config editor yet — out of scope for now (per explicit decision);
edit the text file directly, or build a small standalone editor as a
separate project later if it turns out to be worth it.

## Known limitations

- **`CHECK=DEVICE`/`CHECK=DEVVER` are hard to verify meaningfully under
  fs-uae** — there's no real varying SCSI/other controller to detect in
  this emulated setup. Confirmed they compile and run without crashing
  (opens `scsi.device` successfully under fs-uae's emulated SCSI), but
  real hardware-varying scenarios (kickstart-switch, swapping controllers)
  need the user's own multi-machine/Amiberry testing to fully confirm.
- **The `DH0:` shadow-assign (internal, used during a partition switch,
  not the user-facing `HIDE=`) still relies on `ACTION_DIE`** (via
  `DoPkt`) declining gracefully if busy (adapted from DiskPart's proven
  `UnmountDevice()`, DiskPart/AmiPart `src/quickformat.c:287-326`).
  Confirmed on real Amiberry hardware that a *different* volume's
  `ACTION_DIE` can persistently decline for reasons never identified (not
  just fs-uae's always-busy emulation quirk) — retried 5x with delays,
  declined identically every time. `HIDE=`/`PROTECT=` no longer go through
  this path at all (see `MB_HideDevice()` above, force-removal without
  `ACTION_DIE`), but `DH0:` shadowing still does, so it could in
  principle hit the same issue —
  not yet observed in practice, but worth knowing if `DH0:` reassignment
  ever silently fails on a real system.
- **Kickstart 3.2 and newer: `workbench.library` and `icon.library`.**
  Up to 3.1 these are in ROM. From 3.2 on, the ROM only has small stubs
  that load both from `LIBS:` of the partition the Amiga *booted from*,
  before its `Startup-Sequence` runs. If that partition has older ones, the
  target's `LoadWB` fails with `invalid resident library` and the boot ends
  at an empty Workbench screen. MultiBootSwitch therefore takes both out of
  the system's module table before it goes on to the target, which then
  loads its own. The memory they use is not given back until the next
  reboot. Libraries made resident with `LoadModule` are left alone.
- Assign set matches the proven hand-written technique
  (`SYS/C/S/Libs/Devs/Fonts/L`, plus `DH0` when `ASSIGN=DH0` opts in — see
  `ASSIGN=` above) — not extended to `Locale:`/`Classes:`/`Prefs:` etc,
  per explicit decision.
- **`T:` is given a temporary assign during a switch, if it isn't already
  set to something.** AmigaDOS's `Execute()` (used both by our own
  chaining call and by any nested `Execute` line inside the target's own
  Startup-Sequence) needs `T:` to exist to build its internal temp command
  file. A normal Startup-Sequence's own early lines (typically
  `MakeDir RAM:T` + `Assign T: RAM:T`) would establish this before
  anything needs it, but MultiBootSwitch *is* that early part of the chain now,
  so nothing else does yet. Confirmed on real hardware: booting a simple
  baseline target (no nested `Execute` of its own) never exercised this,
  but switching into a real AmigaOS 3.9 install did, failing with
  `EXECUTE: Can't open T:Command-N-TM ... object not found` partway
  through its own (more elaborate) Startup-Sequence.
  Deliberately points at a **private scratch directory**
  (`RAM:T-MultiBootSwitch`), not `RAM:T` itself — an earlier version created
  `RAM:T` directly, which is exactly the path the target's own
  Startup-Sequence wants to create for itself; its own `MakeDir RAM:T`
  line then found it already there and complained (harmless, but
  confirmed on real hardware: real, avoidable noise on every single
  switch). Once the target's own `Assign T: RAM:T` line (if present) runs,
  it simply takes over from this placeholder. Only `T:` is handled this
  way for now — no other gap like this has been observed, so nothing else
  (e.g. `ENV:`) is preemptively "fixed" without a concrete case showing
  it's needed.

## Testing

**The tests need your own Workbench 3.1.** Its files are copyrighted and not
part of this repository. Before running them, put these in place (git
ignores all of them):

- `test/targets/WB31/` and `test/targets/WB32/`: a Workbench 3.1
  installation in each.
- `test/selftarget/`: one more, with `MultiBootSwitch` in `C/`,
  `SYS:C/MultiBootSwitch` as line 1 of `S/Startup-Sequence`, and
  `DEFAULT BOOT=WB32` in `S/MultiBootSwitch.cfg`.
- `test/master/c/Protect`: the `Protect` command from Workbench's `C/`.

`make test-boot` boots `test/master/` (a minimal skeleton containing just
the compiled `MultiBootSwitch` binary + `MultiBootSwitch.cfg`) as DH0, alongside two
full real-WB3.1 targets `test/targets/WB32/` and `test/targets/WB31/`
(each a full real-WB3.1 install, with a distinguishing marker in
`S:User-Startup` — real environments, not lightweight synthetic fixtures,
because the synthetic approach hit a wall: `Execute()` needs `C:Execute`
itself to be present in whichever `C:` is active to interpret a script,
which minimal fixtures don't have without copying in most of a real
install anyway).

Config file lives at `test/master/s/MultiBootSwitch.cfg` — exercises a
multi-condition `AND` rule (`CHECK=CPU COMPARE=GE VALUE=20 AND
CHECK=EXEC COMPARE=GE VALUE=47`, confirmed matching in both directions:
correctly rejected with `kick31.rom` since only the CPU half is true, and
correctly matched with the 3.2 ROM since both halves are), plus a
`PROTECT=MASTER` line (parses cleanly; not independently visually
verifiable in this test environment beyond that — see Known limitations,
same `ACTION_DIE` caveat that applies to `HIDE=` itself). To test both
branches, both ROM versions are needed:
```
make test-boot                                      # kick31.rom (exec<47) -> should land in WB31, hide WB32
make test-boot KICKSTART=/path/to/A1200.47.115.rom  # exec=47, cpu=20 -> should land in WB32, hide WB31
```
Note: real Kickstart 3.2 genuinely doesn't include `icon.library` or
`workbench.library` in ROM (unlike 3.1, where both are ROM-resident) — a
3.2 system needs them from disk (`LIBS:`) instead. This project's
`test/targets/WB32/` is just a duplicate copy of the same WB3.1-oriented
`baseline/` as `WB31/`, so it doesn't have those files on disk either
(it never needed to, on 3.1). Booting the `exec>=47` rule with a real 3.2
ROM will hit "Please insert a volume containing LIBS/icon.library" at
`LoadWB` for exactly this reason — which, read the other way, actually
*confirms* the rule-matching and assign-switch logic worked correctly far
enough to reach that disk library lookup. A properly-populated 3.2-ready
target `Libs:` (with real `icon.library`/`workbench.library` copied in)
would be needed to see this branch reach a clean Workbench too.

**Self-target regression test** (`test/multibootswitch-selftarget.fs-uae` +
`test/selftarget/`): a single real WB3.1 environment whose own label
(`WB32`) matches its own `MultiBootSwitch.cfg`'s `DEFAULT BOOT=WB32`, with
`SYS:C/MultiBootSwitch` inserted as line 1 of its *real* Startup-Sequence
(SetPatch etc. still follow, unlike the dedicated-dispatcher `test/master/`
fixture). Confirms the "already there" detection: boots cleanly to a
normal single-partition Workbench desktop with no recursion/hang — proving
`MultiBootSwitch` can be dropped into an existing real OS partition directly, not
just a separate dedicated dispatcher partition.
```
make test-selftarget
```

## Layout

- `src/main.c` — orchestration: load config, match rule, switch, hide,
  chain (or do nothing safely if nothing matched).
- `src/config.c`/`.h` — config file parser + rule matching + check
  dispatch table. Self-contained (no stdlib), matching this project's
  `-nostdlib` toolchain.
- `src/unmount.c`/`.h` — `MB_UnmountDevice()`, adapted from DiskPart's
  proven pattern (see Known limitations above for the one real change:
  searches `LDF_DEVICES | LDF_VOLUMES`, not just `LDF_DEVICES`, since a
  mounted partition's Workbench icon is a *volume*-class DOS list entry,
  confirmed by dumping the live DOS list during development).
- `support/`, `.vscode/`, `.github/workflows/build.yml` — toolchain setup
  and CI/build config for the Bartman/Abyss ELF toolchain, including the
  machine-wide Bartman `bin/dh0` merge that makes F5 debugging work
  against a real environment.

## A Note on Vibecoding

This project was developed through AI-assisted ("vibecoded")
collaboration — the architecture, decisions, and direction came from a
human; the implementation was written by an AI. Whether that makes the
software more or less trustworthy is a fair question. The answer offered
here is: judge it by what it does, read the source if you want, and always
keep a backup before letting anything touch your boot partitions.

---

## License

MIT License
