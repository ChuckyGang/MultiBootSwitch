# MultiBootSwitch Makefile
# AmigaOS project using the Bartman/Abyss ELF toolchain
# (m68k-amiga-elf-gcc, VS Code "amiga-debug" extension), ELF + elf2hunk.
#
# Override paths from the command line if needed, e.g.:
#   make BARTMAN=/path/to/bartman/bin/linux

BARTMAN ?= $(lastword $(sort $(wildcard $(HOME)/.vscode/extensions/bartmanabyss.amiga-debug-*/bin/linux)))

program = out/MultiBootSwitch

CC       := $(BARTMAN)/opt/bin/m68k-amiga-elf-gcc
AS       := $(BARTMAN)/opt/bin/m68k-amiga-elf-as
OBJDUMP  := $(BARTMAN)/opt/bin/m68k-amiga-elf-objdump
ELF2HUNK := $(BARTMAN)/elf2hunk
SDKDIR   := $(BARTMAN)/opt/m68k-amiga-elf/sys-include

CCFLAGS = -g -MP -MMD -m68000 -O2 -nostdlib \
          -Wextra -Wno-unused-function -Wno-volatile-register-var \
          -DNO_INLINE_STDARG \
          -fomit-frame-pointer -fno-tree-loop-distribute-patterns -fno-builtin \
          -fno-exceptions -ffunction-sections -fdata-sections \
          -Isrc -I$(SDKDIR)

ASFLAGS = -mcpu=68000 -g --register-prefix-optional -I$(SDKDIR)
LDFLAGS = -Wl,--emit-relocs,--gc-sections,-Ttext=0,-Map=$(program).map

$(shell mkdir -p obj out)

src_c   := $(wildcard src/*.c)
src_obj := $(addprefix obj/,$(patsubst src/%.c,%.o,$(src_c)))
support_obj := obj/gcc8_c_support.o obj/gcc8_a_support.o
objects := $(src_obj) $(support_obj)

# Kickstart ROM for the fs-uae test boots; override with make KICKSTART=...
KICKSTART ?= $(HOME)/amiga/roms/kick31.rom

.PHONY: all clean test-boot test-selftarget

all: $(program)

# Switch-logic integration test: boots test/master/ (a minimal skeleton
# with this project's compiled binary + MultiBootSwitch.cfg) as DH0, alongside
# two minimal target skeletons test/targets/WB32 and test/targets/WB31, so
# the Assign-based partition switch + hide-other-partition logic can be
# verified end to end. See README.md and test/multibootswitch-switch.fs-uae.
# The Workbench files are not in git: README.md says what to supply.
test-boot: $(program)
	@mkdir -p test/master/c
	@cp $(program).exe test/master/c/MultiBootSwitch
	fs-uae test/multibootswitch-switch.fs-uae --kickstart_file="$(KICKSTART)" \
		--hard_drive_0="$(CURDIR)/test/master" \
		--hard_drive_1="$(CURDIR)/test/targets/WB32" \
		--hard_drive_2="$(CURDIR)/test/targets/WB31"

# Self-target regression test (see README.md and test/multibootswitch-selftarget.fs-uae).
test-selftarget:
	fs-uae test/multibootswitch-selftarget.fs-uae --kickstart_file="$(KICKSTART)" \
		--hard_drive_0="$(CURDIR)/test/selftarget"

$(program): $(program).elf
	$(info Elf2Hunk $@)
	@$(ELF2HUNK) $(program).elf $(program)
	@cp $(program) $(program).exe

$(program).elf: $(objects)
	$(info Linking $@)
	@$(CC) $(CCFLAGS) $(LDFLAGS) $(objects) -o $@
	@$(OBJDUMP) --disassemble --no-show-raw-ins \
	    --visualize-jumps -S $@ >$(program).s

LHA ?= out/MultiBootSwitch.lha
lha: all
	@python3 support/make_lha.py $(LHA) MultiBootSwitch/MultiBootSwitch:$(program) \
		MultiBootSwitch/MultiBootSwitch.cfg.example:support/MultiBootSwitch.cfg.example MultiBootSwitch/README.md:README.md

# Both files for Aminet.
aminet:
	@mkdir -p out/aminet
	@$(MAKE) --no-print-directory lha LHA=out/aminet/MultiBootSwitch.lha
	@v=$$(sed -n 's/^#define MB_VERSION *"\(.*\)".*/\1/p' src/main.c); \
	  test -n "$$v" && sed "s/@VERSION@/$$v/" support/aminet/MultiBootSwitch.readme >out/aminet/MultiBootSwitch.readme

.PHONY: lha aminet

clean:
	$(info Cleaning...)
	@find obj out -mindepth 1 -maxdepth 1 -type f -delete 2>/dev/null || true

-include $(src_obj:.o=.d)
-include obj/gcc8_c_support.d obj/gcc8_a_support.d

$(src_obj) : obj/%.o : src/%.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

obj/gcc8_c_support.o : support/gcc8_c_support.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

obj/gcc8_a_support.o : support/gcc8_a_support.s
	$(info Assembling $<)
	@$(AS) $(ASFLAGS) --MD obj/gcc8_a_support.d -o $@ $<
