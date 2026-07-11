#pragma once

#include <exec/types.h> /* BOOL */

#define MULTIBOOT_MAX_RULES 16
#define MULTIBOOT_NAME_LEN 32
#define MULTIBOOT_HIDE_MAX 4
#define MULTIBOOT_MAX_CONDITIONS 4

enum MB_Compare { MB_GE, MB_GT, MB_LE, MB_LT, MB_EQ };

struct MB_Condition {
	char check[MULTIBOOT_NAME_LEN];      /* e.g. "EXEC", "CPU", "DEVVER" */
	char param[MULTIBOOT_NAME_LEN];      /* optional; DEVICE/DEVVER use this for a device name */
	enum MB_Compare compare;             /* defaults to MB_EQ if omitted in the config */
	unsigned long value;                 /* defaults to 1 if omitted in the config */
	unsigned char valueDigits;           /* digit count of VALUE= as typed; see config.c's DEVVER auto-scale */
};

struct MB_Rule {
	struct MB_Condition conditions[MULTIBOOT_MAX_CONDITIONS];
	unsigned char conditionCount;        /* all conditions must match (AND) */
	char boot[MULTIBOOT_NAME_LEN];
	char hide[MULTIBOOT_HIDE_MAX][MULTIBOOT_NAME_LEN];
	unsigned char hideCount;
	unsigned char assignDH0;             /* ASSIGN=DH0 present on this RULE line? */
};

struct MB_Config {
	struct MB_Rule rules[MULTIBOOT_MAX_RULES];
	unsigned char ruleCount;
	char defaultBoot[MULTIBOOT_NAME_LEN];
	unsigned char hasDefault;
	char defaultHide[MULTIBOOT_HIDE_MAX][MULTIBOOT_NAME_LEN]; /* DEFAULT's own HIDE=, if any */
	unsigned char defaultHideCount;
	unsigned char defaultAssignDH0;      /* ASSIGN=DH0 present on the DEFAULT line? */
	char protect[MULTIBOOT_HIDE_MAX][MULTIBOOT_NAME_LEN]; /* never auto-hidden, regardless of which rule matches */
	unsigned char protectCount;
};

/* Reads and parses "SYS:S/MultiBoot.cfg". Leaves config->ruleCount==0 and
 * hasDefault==0 if the file is missing/empty -- caller must treat that as
 * "do nothing, chain straight through" per the fail-safe design (a config
 * problem must never break the boot). Returns FALSE if the file could not
 * be opened at all (as opposed to existing but being empty/unparseable),
 * so the caller can at least print a visible diagnostic. */
BOOL MB_LoadConfig(struct MB_Config *config);

/* Evaluates rules top-to-bottom; first match wins. A rule matches only if
 * ALL of its conditions match (AND). Returns the matching rule, or NULL if
 * none matched (caller falls back to config->defaultBoot if hasDefault,
 * else does nothing). */
const struct MB_Rule *MB_MatchRule(const struct MB_Config *config);
