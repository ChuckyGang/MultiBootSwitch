# MultiBoot Makefile
# AmigaOS project using the Bartman/Abyss ELF toolchain
# (m68k-amiga-elf-gcc, VS Code "amiga-debug" extension), ELF + elf2hunk.
# Cloned from the BartTemp template.
#
# Override paths from the command line if needed, e.g.:
#   make BARTMAN=/path/to/bartman/bin/linux

BARTMAN ?= /home/john/.vscode/extensions/bartmanabyss.amiga-debug-1.8.2/bin/linux

program = out/MultiBoot

CC       := $(BARTMAN)/opt/bin/m68k-amiga-elf-gcc
AS       := $(BARTMAN)/opt/bin/m68k-amiga-elf-as
OBJDUMP  := $(BARTMAN)/opt/bin/m68k-amiga-elf-objdump
ELF2HUNK := $(BARTMAN)/elf2hunk
SDKDIR   := $(BARTMAN)/opt/m68k-amiga-elf/sys-include

CCFLAGS = -g -MP -MMD -m68000 -O2 -nostdlib \
          -Wextra -Wno-unused-function -Wno-volatile-register-var \
          -DNO_INLINE_STDARG \
          -fomit-frame-pointer -fno-tree-loop-distribution \
          -fno-exceptions -ffunction-sections -fdata-sections \
          -Isrc -I$(SDKDIR)

ASFLAGS = -mcpu=68000 -g --register-prefix-optional -I$(SDKDIR)
LDFLAGS = -Wl,--emit-relocs,--gc-sections,-Ttext=0,-Map=$(program).map

$(shell mkdir -p obj out)

src_c   := $(wildcard src/*.c)
src_obj := $(addprefix obj/,$(patsubst src/%.c,%.o,$(src_c)))
support_obj := obj/gcc8_c_support.o obj/gcc8_a_support.o
objects := $(src_obj) $(support_obj)

.PHONY: all clean test-boot

all: $(program)

# Switch-logic integration test: boots test/master/ (a minimal skeleton
# with this project's compiled binary + MultiBoot.cfg) as DH0, alongside
# two minimal target skeletons test/targets/WB32 and test/targets/WB31, so
# the Assign-based partition switch + hide-other-partition logic can be
# verified end to end. See README.md and test/multiboot-switch.fs-uae.
test-boot: $(program)
	@mkdir -p test/master/c
	@cp $(program).exe test/master/c/MultiBoot
	fs-uae test/multiboot-switch.fs-uae

$(program): $(program).elf
	$(info Elf2Hunk $@)
	@$(ELF2HUNK) $(program).elf $(program)
	@cp $(program) $(program).exe

$(program).elf: $(objects)
	$(info Linking $@)
	@$(CC) $(CCFLAGS) $(LDFLAGS) $(objects) -o $@
	@$(OBJDUMP) --disassemble --no-show-raw-ins \
	    --visualize-jumps -S $@ >$(program).s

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
