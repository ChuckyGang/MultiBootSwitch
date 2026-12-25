/* Config file parser for MultiBootSwitch.cfg -- self-contained (no stdlib) to
 * match this project's -nostdlib toolchain, small/simple enough not to
 * need reusing DiskPart's heavier script.c parsing machinery.
 */
#include "config.h"
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/libraries.h>
#include <exec/memory.h>
#include <exec/io.h>
#include <exec/ports.h>
#include <exec/devices.h>
#include <dos/dos.h>
#include <proto/dos.h>
#include <proto/exec.h>

extern struct ExecBase *SysBase;

#define MB_LINE_MAX 256
#define MB_BUF_MAX 16384 /* the commented example alone is over 4 KB */
#define MB_TOKEN_MAX (MULTIBOOTSWITCH_NAME_LEN * 5)

static int ci_eq(const char *a, const char *b) {
	while (*a && *b) {
		char ca = *a, cb = *b;
		if (ca >= 'a' && ca <= 'z') ca -= 32;
		if (cb >= 'a' && cb <= 'z') cb -= 32;
		if (ca != cb) return 0;
		a++; b++;
	}
	return *a == *b;
}

static unsigned long parse_ulong(const char *s) {
	unsigned long v = 0;
	while (*s >= '0' && *s <= '9') {
		v = v * 10 + (unsigned long)(*s - '0');
		s++;
	}
	return v;
}

static void copy_field(char *dst, int dstsize, const char *value) {
	int i = 0;
	while (value[i] && i < dstsize - 1) { dst[i] = value[i]; i++; }
	dst[i] = '\0';
}

/* Copies the next whitespace-separated token from p into dst. Returns a
 * pointer to resume parsing from, or NULL once the line is exhausted (a
 * comment ';' also ends the line). */
static const char *next_token(const char *p, char *dst, int dstsize) {
	int i = 0;
	while (*p == ' ' || *p == '\t') p++;
	if (*p == '\0' || *p == ';') {
		dst[0] = '\0';
		return 0;
	}
	while (*p && *p != ' ' && *p != '\t' && *p != ';') {
		if (i < dstsize - 1) dst[i++] = *p;
		p++;
	}
	dst[i] = '\0';
	return p;
}

static enum MB_Compare parse_compare(const char *s) {
	if (ci_eq(s, "GE")) return MB_GE;
	if (ci_eq(s, "GT")) return MB_GT;
	if (ci_eq(s, "LE")) return MB_LE;
	if (ci_eq(s, "LT")) return MB_LT;
	return MB_EQ;
}

static char *find_eq(char *kv) {
	while (*kv) {
		if (*kv == '=') return kv;
		kv++;
	}
	return 0;
}

/* Shared comma-list parser, used by both a rule's HIDE= and the top-level
 * PROTECT= line -- same shape, different destination arrays. */
static void parse_comma_list(char list[][MULTIBOOTSWITCH_NAME_LEN], unsigned char *count,
                              unsigned char max, const char *value) {
	const char *p = value;
	*count = 0;
	while (*p && *count < max) {
		int i = 0;
		while (*p && *p != ',' && i < MULTIBOOTSWITCH_NAME_LEN - 1)
			list[*count][i++] = *p++;
		list[*count][i] = '\0';
		(*count)++;
		if (*p == ',') p++;
		else break;
	}
}

/* Error reporting -- printed directly to the CLI screen so a config
 * mistake is visible with enough detail to actually find it, instead of
 * silently doing nothing (which is how a real hidden bug -- DEFAULT never
 * supporting HIDE= -- went unnoticed for a while). Uses VPrintf (an
 * explicit argument array), not vararg Printf(fmt, ...): this project
 * builds with -DNO_INLINE_STDARG, so a real vararg call wouldn't marshal
 * correctly into dos.library's calling convention. */
static void mb_error(int lineNum, const char *msg) {
	ULONG args[2];
	args[0] = (ULONG)lineNum;
	args[1] = (ULONG)msg;
	VPrintf((CONST_STRPTR)"MultiBootSwitch: SYS:S/MultiBootSwitch.cfg line %ld: %s\n", args);
}

/* Check dispatch table: name -> detector function. Adding a new kind of
 * check later is one new function + one new table entry here, nothing
 * else needs to change. Every check takes an (optional, may be unused)
 * string param, since some checks (DEVICE/DEVVER) need one and others
 * (EXEC/CPU/RAM) don't. Declared before the parsing functions below so
 * they can validate a CHECK= name against it immediately at load time. */
typedef unsigned long (*MB_CheckFn)(const char *param);

static unsigned long check_exec_version(const char *param) {
	(void)param;
	return ((struct Library *)SysBase)->lib_Version;
}

/* Ordinal 0/10/20/30/40/60 for 68000/010/020/030/040/060 -- lets
 * VALUE=30 read naturally as "68030" in a config file. */
static unsigned long check_cpu(const char *param) {
	ULONG flags = SysBase->AttnFlags;
	(void)param;
	if (flags & AFF_68060) return 60;
	if (flags & AFF_68040) return 40;
	if (flags & AFF_68030) return 30;
	if (flags & AFF_68020) return 20;
	if (flags & AFF_68010) return 10;
	return 0;
}

/* Total (not just currently-available) chip+fast RAM, in KB. */
static unsigned long check_ram(const char *param) {
	unsigned long total;
	(void)param;
	total = AvailMem(MEMF_CHIP | MEMF_TOTAL) + AvailMem(MEMF_FAST | MEMF_TOTAL);
	return total / 1024;
}

/* Shared by CHECK=DEVICE and CHECK=DEVVER: opens the named device just
 * long enough to read its library version, then closes it again.
 *
 * *outVersion (when requested) is major*1000 + minor, e.g. a device
 * reporting 40.12 (lib_Version=40, lib_Revision=12) yields 40012 -- NOT
 * the same scale as CHECK=EXEC/CHECK=CPU, which are plain major-version
 * ordinals (40, 47, ...). Real-world device version bumps (e.g. an
 * updated scsi.device shipped as a driver patch, no Kickstart change)
 * routinely only move the revision, not the major version -- collapsing
 * to lib_Version alone (as this used to do) would make "installed a
 * newer scsi.device" and "same stock scsi.device" indistinguishable
 * whenever the major version didn't also change. Revisions are always
 * well under 1000 in practice, so this never overflows into the next
 * major version's range. */
static BOOL open_device_get_version(const char *name, unsigned long *outVersion) {
	struct MsgPort *port;
	struct IOStdReq *req;
	BOOL ok = FALSE;

	port = CreateMsgPort();
	if (!port)
		return FALSE;

	req = (struct IOStdReq *)CreateIORequest(port, sizeof(struct IOStdReq));
	if (req) {
		if (OpenDevice((CONST_STRPTR)name, 0, (struct IORequest *)req, 0) == 0) {
			if (outVersion) {
				struct Library *lib = &req->io_Device->dd_Library;
				*outVersion = (unsigned long)lib->lib_Version * 1000
				            + (unsigned long)lib->lib_Revision;
			}
			CloseDevice((struct IORequest *)req);
			ok = TRUE;
		}
		DeleteIORequest((APTR)req);
	}
	DeleteMsgPort(port);
	return ok;
}

/* 1 if the named device (PARAM=) opens successfully, else 0 -- presence
 * of a specific driver/controller, e.g. "PARAM=gvpscsi.device". */
static unsigned long check_device_present(const char *param) {
	return open_device_get_version(param, 0) ? 1 : 0;
}

/* The named device's (PARAM=) version as major*1000+revision, or 0 if it
 * doesn't open -- generalizes "scsi.device version" to any device by
 * name. See open_device_get_version() above for the value scale. */
static unsigned long check_device_version(const char *param) {
	unsigned long v = 0;
	open_device_get_version(param, &v);
	return v;
}

struct MB_CheckEntry {
	const char *name;
	MB_CheckFn fn;
};

static const struct MB_CheckEntry checkTable[] = {
	{ "EXEC",   check_exec_version },
	{ "CPU",    check_cpu },
	{ "RAM",    check_ram },
	{ "DEVICE", check_device_present },
	{ "DEVVER", check_device_version },
};
#define CHECK_TABLE_COUNT (sizeof(checkTable) / sizeof(checkTable[0]))

static int run_check(const struct MB_Condition *cond, unsigned long *outValue) {
	unsigned int i;
	for (i = 0; i < CHECK_TABLE_COUNT; i++) {
		if (ci_eq(checkTable[i].name, cond->check)) {
			*outValue = checkTable[i].fn(cond->param);
			return 1;
		}
	}
	return 0; /* unknown check name -- rule can never match, not a crash */
}

static int is_known_check(const char *name) {
	unsigned int i;
	for (i = 0; i < CHECK_TABLE_COUNT; i++)
		if (ci_eq(checkTable[i].name, name))
			return 1;
	return 0;
}

static void reset_condition(struct MB_Condition *c) {
	c->check[0] = '\0';
	c->param[0] = '\0';
	c->compare = MB_EQ;  /* boolean-style checks (DEVICE) read naturally without spelling out COMPARE=EQ VALUE=1 */
	c->value = 1;
	c->valueDigits = 0;
}

static int digit_count(const char *s) {
	int n = 0;
	while (s[n] >= '0' && s[n] <= '9') n++;
	return n;
}

/* CHECK=DEVVER's value scale is major*1000+revision (see
 * check_device_version()), not the plain major-version ordinal used by
 * every other CHECK=. Typing the full 5-digit combined number (e.g.
 * 40012 for 40.12) is precise but easy to get wrong by a digit. As a
 * convenience -- but ONLY when unambiguous -- a VALUE= typed with 1-2
 * digits is a bare major version with no revision opinion, so it's
 * auto-scaled to major*1000 (e.g. VALUE=41 means "any 41.x", not
 * "video-revision 41"). 3+ digits is always taken literally as the full
 * combined number, never reinterpreted -- there is no length-based rule
 * that could disambiguate a 3+ digit value, so guessing there would risk
 * silently comparing against the wrong threshold instead of the
 * explicit number the user actually typed. */
static void apply_devver_scale(struct MB_Condition *cond) {
	if (ci_eq(cond->check, "DEVVER") && cond->valueDigits >= 1 && cond->valueDigits <= 2)
		cond->value *= 1000;
}

static void parse_rule_line(struct MB_Config *config, const char *p, int lineNum) {
	struct MB_Rule *rule;
	struct MB_Condition *cond;
	unsigned char c;

	if (config->ruleCount >= MULTIBOOTSWITCH_MAX_RULES) {
		mb_error(lineNum, "too many RULE lines, ignoring this one");
		return;
	}
	rule = &config->rules[config->ruleCount];
	rule->conditionCount = 0;
	rule->hideCount = 0;
	rule->boot[0] = '\0';
	rule->assignDH0 = 0;

	cond = &rule->conditions[0];
	reset_condition(cond);

	for (;;) {
		char kv[MB_TOKEN_MAX];
		char *eq;

		p = next_token(p, kv, sizeof(kv));
		if (!kv[0])
			break;

		if (ci_eq(kv, "AND")) {
			/* Commit the condition built so far and start a fresh one,
			 * as long as there's room for at least one more slot. */
			if (cond->check[0] && (unsigned)(rule->conditionCount + 1) < MULTIBOOTSWITCH_MAX_CONDITIONS) {
				rule->conditionCount++;
				cond = &rule->conditions[rule->conditionCount];
				reset_condition(cond);
			}
			if (!p)
				break;
			continue;
		}

		eq = find_eq(kv);
		if (!eq) {
			mb_error(lineNum, "unrecognized token (expected KEY=VALUE or AND)");
			if (!p) break;
			continue;
		}
		*eq = '\0';

		if (ci_eq(kv, "CHECK")) copy_field(cond->check, sizeof(cond->check), eq + 1);
		else if (ci_eq(kv, "COMPARE")) cond->compare = parse_compare(eq + 1);
		else if (ci_eq(kv, "VALUE")) { cond->value = parse_ulong(eq + 1); cond->valueDigits = (unsigned char)digit_count(eq + 1); }
		else if (ci_eq(kv, "PARAM")) copy_field(cond->param, sizeof(cond->param), eq + 1);
		else if (ci_eq(kv, "BOOT")) copy_field(rule->boot, sizeof(rule->boot), eq + 1);
		else if (ci_eq(kv, "HIDE")) parse_comma_list(rule->hide, &rule->hideCount, MULTIBOOTSWITCH_HIDE_MAX, eq + 1);
		else if (ci_eq(kv, "ASSIGN")) {
			if (ci_eq(eq + 1, "DH0")) rule->assignDH0 = 1;
			else mb_error(lineNum, "unknown ASSIGN= target (only DH0 is supported)");
		}
		else mb_error(lineNum, "unknown key (expected CHECK/COMPARE/VALUE/PARAM/BOOT/HIDE/ASSIGN)");

		if (!p)
			break;
	}

	/* Commit whichever condition was last being built. */
	if (cond->check[0] && rule->conditionCount < MULTIBOOTSWITCH_MAX_CONDITIONS)
		rule->conditionCount++;

	if (rule->conditionCount == 0) {
		mb_error(lineNum, "RULE has no CHECK= condition, ignoring");
		return;
	}
	if (!rule->boot[0]) {
		mb_error(lineNum, "RULE missing BOOT=, ignoring");
		return;
	}
	for (c = 0; c < rule->conditionCount; c++) {
		if (!is_known_check(rule->conditions[c].check))
			mb_error(lineNum, "unknown CHECK= name (this condition can never match)");
		apply_devver_scale(&rule->conditions[c]);
	}

	config->ruleCount++;
}

static void parse_default_line(struct MB_Config *config, const char *p, int lineNum) {
	for (;;) {
		char kv[MB_TOKEN_MAX];
		char *eq;

		p = next_token(p, kv, sizeof(kv));
		if (!kv[0])
			break;

		eq = find_eq(kv);
		if (!eq) {
			mb_error(lineNum, "unrecognized token (expected KEY=VALUE)");
			if (!p) break;
			continue;
		}
		*eq = '\0';
		if (ci_eq(kv, "BOOT")) {
			copy_field(config->defaultBoot, sizeof(config->defaultBoot), eq + 1);
			config->hasDefault = 1;
		} else if (ci_eq(kv, "HIDE")) {
			parse_comma_list(config->defaultHide, &config->defaultHideCount, MULTIBOOTSWITCH_HIDE_MAX, eq + 1);
		} else if (ci_eq(kv, "ASSIGN")) {
			if (ci_eq(eq + 1, "DH0")) config->defaultAssignDH0 = 1;
			else mb_error(lineNum, "unknown ASSIGN= target (only DH0 is supported)");
		} else {
			mb_error(lineNum, "unknown key (expected BOOT/HIDE/ASSIGN)");
		}

		if (!p)
			break;
	}

	if (!config->hasDefault)
		mb_error(lineNum, "DEFAULT missing BOOT=, ignoring");
}

static void parse_line(struct MB_Config *config, char *line, int lineNum) {
	char token[MB_TOKEN_MAX];
	const char *p;
	char *eq;

	p = next_token(line, token, sizeof(token));
	if (!token[0])
		return; /* blank or comment-only line */

	/* PROTECT=name1,name2 is a top-level "keyword=value" line, unlike
	 * RULE/DEFAULT which are "keyword <space> key=value ...". Detect it
	 * by checking whether the very first token itself contains '='. */
	eq = find_eq(token);
	if (eq) {
		*eq = '\0';
		if (ci_eq(token, "PROTECT"))
			parse_comma_list(config->protect, &config->protectCount, MULTIBOOTSWITCH_HIDE_MAX, eq + 1);
		else
			mb_error(lineNum, "unknown keyword (expected RULE/DEFAULT/PROTECT=)");
		return;
	}

	if (ci_eq(token, "RULE"))
		parse_rule_line(config, p, lineNum);
	else if (ci_eq(token, "DEFAULT"))
		parse_default_line(config, p, lineNum);
	else
		mb_error(lineNum, "unknown keyword (expected RULE/DEFAULT/PROTECT=)");
}

/* Static, not stack-local: see the comment on the caller's "config" in
 * main.c -- same reasoning, this must not risk overflowing AmigaOS's tiny
 * default CLI stack. */
static char mb_readbuf[MB_BUF_MAX];

BOOL MB_LoadConfig(struct MB_Config *config) {
	BPTR fh;
	char *buf = mb_readbuf;
	LONG n;
	char *p;
	int lineNum;

	config->ruleCount = 0;
	config->hasDefault = 0;
	config->defaultBoot[0] = '\0';
	config->defaultHideCount = 0;
	config->defaultAssignDH0 = 0;
	config->protectCount = 0;

	fh = Open((CONST_STRPTR)"SYS:S/MultiBootSwitch.cfg", MODE_OLDFILE);
	if (!fh)
		return FALSE;

	n = Read(fh, buf, MB_BUF_MAX - 1);
	Close(fh);
	if (n <= 0)
		return TRUE; /* file exists but is empty -- not "missing" */
	buf[n] = '\0';
	if (n == MB_BUF_MAX - 1)
		Printf("MultiBootSwitch: SYS:S/MultiBootSwitch.cfg is over 16 KB, the end is not read\n");

	p = buf;
	lineNum = 0;
	while (*p) {
		static char line[MB_LINE_MAX];
		int i = 0;
		lineNum++;
		while (*p && *p != '\n' && i < MB_LINE_MAX - 1) {
			if (*p != '\r') line[i++] = *p;
			p++;
		}
		line[i] = '\0';
		if (*p && *p != '\n') {
			/* Drop the rest, or it would be read as a line of its own. */
			mb_error(lineNum, "line is too long, the end is not read");
			while (*p && *p != '\n') p++;
		}
		if (*p == '\n') p++;
		parse_line(config, line, lineNum);
	}

	return TRUE;
}

static int condition_matches(const struct MB_Condition *cond) {
	unsigned long actual;

	if (!run_check(cond, &actual))
		return 0;

	switch (cond->compare) {
		case MB_GE: return actual >= cond->value;
		case MB_GT: return actual >  cond->value;
		case MB_LE: return actual <= cond->value;
		case MB_LT: return actual <  cond->value;
		case MB_EQ: return actual == cond->value;
	}
	return 0;
}

const struct MB_Rule *MB_MatchRule(const struct MB_Config *config) {
	unsigned char i;

	for (i = 0; i < config->ruleCount; i++) {
		const struct MB_Rule *rule = &config->rules[i];
		unsigned char c;
		int allMatch = 1;

		for (c = 0; c < rule->conditionCount; c++) {
			if (!condition_matches(&rule->conditions[c])) {
				allMatch = 0;
				break;
			}
		}

		if (allMatch)
			return rule;
	}
	return 0;
}
