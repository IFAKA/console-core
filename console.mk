# console.mk - the build rules every game of the console shares (include it from the game's Makefile).
#
# A game's Makefile:
#   CONSOLE ?= <path of this folder>          (lanes live deeper, so look in both places, see the games' Makefiles)
#   [GAMEINC = -Isrc ...]  [XROOT = ../other-game]  [FINGER_X := knobs]  [OSUF = -flavour]     (all before the include)
#   include $(CONSOLE)/console.mk
#   V_name := flags ...                       one flag set per variant; then:  $(call variants,name name ...)
#   $(call tool,NAME,VARIANT,SOURCES,LIBS)    build/NAME, compiled in that variant
#   $(call game,NAME,VARIANT,SOURCES,LIBS)    the same, then `NAME --ram-check`: over the budget the binary is deleted
#   $(call bins,NAME ...)                     `make NAME` builds build/NAME on every core
#   $(call armvar,SOURCES,FLAGS,DEPS)         `make armvar OUT=x.elf ARMX=...`: an Arm image with extra flags
#   $(call hostvar,SOURCES,FLAGS)             `make hostvar SRC=hal/x.c OUT=x DVF=...`: a host tool with extra flags
#   in a recipe: $(call ARMIMAGE,flags)       an Arm image of the prerequisites (QEMU / pico-play model)
# Sources of this folder are written $(CP)core/gfx.c (CP is empty inside this folder), sources of XROOT $(XROOT)/src/x.c.
#
# Every binary goes to build/ (git-ignored; a link to build.noindex/, which Spotlight skips). Each source is compiled once
# per flag set (a variant) into build/obj/<tree>/<variant>/ (sources of CONSOLE under @console/, of XROOT under @x/), with its
# header dependencies, so after an edit only what changed is rebuilt. Every compile goes through ccache (~/.cache/ccache-lk,
# shared by all lanes and all games; NOCCACHE=1 turns it off). Linking is never cached.

CONSOLE ?= .
CP      := $(if $(filter .,$(CONSOLE)),,$(CONSOLE)/)
CC      ?= cc
CFLAGS  ?= -O2 -std=c11 -Wall -Wextra -fno-common
INC     = -I$(CP)include -I$(CP)core -I$(CP)hal $(GAMEINC)
CORE    := $(CP)core/gfx.c $(CP)core/budget.c $(CP)core/runner.c

# The board's clock (pico/CMakeLists.txt CPU_MHZ): pico-play's default --mhz follows it.
BOARD_MHZ := 250
# The frame governor (render.c, PICO.md) is on for the board and its models: its budget follows the clock.
GOV     := -DLK_GOV=1 -DLK_MHZ=$(BOARD_MHZ)

B       := build
# One object folder per source tree (NNN = cksum of the CONSOLE and XROOT paths). One build folder serves several trees (a
# lane's `make check` builds the demos with CONSOLE=<lane>), and each .d file names its tree's sources: read by another
# tree after a `lane drop`, it names a file that is gone ("No rule to make target .../.lanes/...").
OROOT   := $(B)/obj$(OSUF)
O       := $(OROOT)/t$(shell printf '%s' '$(abspath $(CONSOLE)) $(abspath $(XROOT))' | cksum | cut -d' ' -f1)
# The files live in build.noindex, a folder Spotlight never indexes (by its name), and build links to it; a tree
# that already has a plain build/ keeps it until `make clean`. A link whose folder was removed gets the folder back.
$(shell [ -e $(B) ] || { mkdir -p $(B).noindex && { [ -L $(B) ] || ln -s $(B).noindex $(B); }; })
NPROC   := $(shell sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)
SDLC    := $(shell sdl2-config --cflags 2>/dev/null)
SDLL    := $(shell sdl2-config --libs 2>/dev/null)

# ccache (when it is installed and runs): every compile (host objects, and the Arm objects) goes through one cache shared
# by all lanes, outside the worktrees, so a new lane compiles only what no lane has compiled yet.
# The compiler's version text is part of the key (the cc shim's file never changes when Xcode does).
CCACHE  := $(if $(NOCCACHE),,$(shell command -v ccache >/dev/null 2>&1 && ccache --version >/dev/null 2>&1 && echo ccache))
export CCACHE_DIR ?= $(HOME)/.cache/ccache-lk
export CCACHE_MAXSIZE ?= 20G
export CCACHE_COMPILERCHECK ?= string:$(shell $(CC) --version 2>&1 | tr '\n' ' ')

# A change of compiler, knobs (CC, CFLAGS, FINGER_X) or tree rebuilds everything: every object depends on this stamp,
# one for all trees, so after a switch the objects are compiled again (ccache) and the binaries linked from this tree's.
STAMP   := $(OROOT)/flags
FINGER  := $(CC) $(CFLAGS) | $(FINGER_X) | $(O)
$(shell mkdir -p $(O); echo '$(FINGER)' | cmp -s - $(STAMP) || echo '$(FINGER)' > $(STAMP))

# $(call variants,a b c): the compile rule of each variant (its flags are V_a, V_b, V_c): a source of the game, of CONSOLE or of XROOT
define VARIANT_RULE
$(O)/$(1)/$(2)%.o: $(3)%.c $(STAMP)
	@mkdir -p $$(@D)
	$$(CCACHE) $$(CC) $$(CFLAGS) $$(V_$(1)) $$(INC) -MMD -MP -c $$< -o $$@
endef
variants = $(foreach v,$(1),$(eval $(call VARIANT_RULE,$(v),,))$(if $(CP),$(eval $(call VARIANT_RULE,$(v),@console/,$(CP))))$(if $(XROOT),$(eval $(call VARIANT_RULE,$(v),@x/,$(XROOT)/))))
-include $(shell find $(O) -name '*.d' 2>/dev/null)

# objects of sources $(2) in variant $(1)
o1 = $(if $(and $(CP),$(filter $(CP)%,$(2))),$(O)/$(1)/@console/$(2:$(CP)%.c=%.o),$(if $(and $(XROOT),$(filter $(XROOT)/%,$(2))),$(O)/$(1)/@x/$(2:$(XROOT)/%.c=%.o),$(O)/$(1)/$(2:.c=.o)))
o  = $(foreach s,$(2),$(call o1,$(1),$(s)))

# A tool: $(call TOOL,name,variant,sources,extra libs)
define TOOL
$(B)/$(1): $(call o,$(2),$(3))
	$$(CC) $$^ -o $$@ -lm $(4)
endef
# A game build: the same, then over the RAM budget the binary is deleted and make fails.
define GAME
$(B)/$(1): $(call o,$(2),$(3))
	$$(CC) $$^ -o $$@ -lm $(4)
	$$@ --ram-check || { rm -f $$@; exit 1; }
endef
tool = $(eval $(call TOOL,$(1),$(2),$(3),$(4)))
game = $(eval $(call GAME,$(1),$(2),$(3),$(4)))

# make NAME builds build/NAME on every core (make 3.81 cannot turn on -j from inside a Makefile).
define BINS_RULE
.PHONY: $(1)
$(1):
	@$$(MAKE) -s -j$$(NPROC) $$(B)/$$@
endef
bins = $(eval $(call BINS_RULE,$(1)))

# ---------- the Pico 2 model (PICO.md): Arm images, QEMU, pico-play ----------
# brew install qemu arm-none-eabi-gcc     (see hal/hal_qemu.c for what is measured)
# Homebrew's arm-none-eabi-gcc has no libc; the Arm GNU toolchain in ~/.local/armgnu is used when it is there.
# Override: make ... ARMCC=/path/to/arm-none-eabi-gcc
ARMGNU  := $(firstword $(wildcard $(HOME)/.local/armgnu/*/bin/arm-none-eabi-gcc))
ARMCC   := $(if $(ARMGNU),$(ARMGNU),arm-none-eabi-gcc)
ARMFLAGS := -O2 -std=c11 -Wall -Wextra -mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16 \
            -ffreestanding -fno-math-errno -fno-tree-loop-distribute-patterns -nostdlib -nostartfiles \
            -I$(CP)hal/qemu/include -T $(CP)hal/qemu/link.ld
# An Arm image: each source is compiled to its own object (in parallel, through ccache), then linked in source order.
# $(1): extra flags. Use in a recipe whose prerequisites hold the sources; $@ is the image. Same flags as one gcc call
# over all the sources, so the image is the same bytes (checked: cmp against the one-call build).
# (-T is a link option; ccache takes the linker script for a second input file and gives up, so compiles go without it)
ARMCFLAGS := $(subst -T $(CP)hal/qemu/link.ld,,$(ARMFLAGS))
ARMOBJ   = $(O)/arm/$(basename $(notdir $@))
ARMOBJS  = $(foreach s,$(filter %.c,$^),$(ARMOBJ)/$(subst /,_,$(s)).o)
define ARMIMAGE
@rm -rf $(ARMOBJ); mkdir -p $(ARMOBJ)
@printf '%s\n' $(filter %.c,$^) | xargs -n1 -P$(NPROC) sh -c '$(CCACHE) $(ARMCC) $(ARMCFLAGS) $(1) $(INC) -c $$1 -o $(ARMOBJ)/$$(echo $$1 | tr / _).o' _ || { rm -rf $(ARMOBJ); exit 1; }
$(ARMCC) $(ARMFLAGS) $(ARMOBJS) -o $@ -lm -lgcc
endef
sq       = '$(subst ','\'',$(1))'

# make armvar OUT=path.elf [ARMX='-g -DPP_PHOTOS ...'] [ARMLD=linker script] [GOV=]: the picoplay-auto image with extra flags, into OUT (prof.sh, scenes.sh: a flag variant
# of the model's image). ARMX reaches every compile (and so is part of the object's key): each flag set has its own object directory
# (build/obj/arm/fNNN, NNN = cksum of the flags; ccache makes a repeat free), so variants never share an object, and variants run side by side.
# $(call armvar,SOURCES,FLAGS,DEPS): SOURCES are the image's sources, FLAGS what every compile gets besides ARMX, DEPS headers it depends on.
define ARMVAR_RULE
ARMVSRC := $(1)
ARMVF   := $(2) $$(ARMX)
ARMVDIR := $$(O)/arm/f$$(shell printf '%s' $$(call sq,$$(ARMVF)) | cksum | cut -d' ' -f1)
.PHONY: armvar
armvar: $$(ARMVSRC) $(3)
	@test -n '$$(OUT)' || { echo 'make armvar OUT=path.elf [ARMX=flags]'; exit 1; }
	@mkdir -p $$(ARMVDIR) $$(dir $$(OUT))
	@printf '%s\n' $$(ARMVSRC) | ARMVF_X=$$(call sq,$$(ARMVF)) xargs -n1 -P$$(NPROC) sh -c 'o=$$(ARMVDIR)/$$$$(echo $$$$1 | tr / _).o; eval "$$(CCACHE) $$(ARMCC) $$(ARMCFLAGS) $$$$ARMVF_X $$(INC) -c $$$$1 -o $$$$o.$$$$$$$$.tmp" && mv $$$$o.$$$$$$$$.tmp $$$$o' _ || { rm -f $$(ARMVDIR)/*.tmp; exit 1; }
	@$$(ARMCC) $$(subst $$(CP)hal/qemu/link.ld,$$(or $$(ARMLD),$$(CP)hal/qemu/link.ld),$$(ARMFLAGS)) $$(foreach s,$$(ARMVSRC),$$(ARMVDIR)/$$(subst /,_,$$(s)).o) -o $$(OUT).$$$$$$$$.tmp -lm -lgcc && mv $$(OUT).$$$$$$$$.tmp $$(OUT)
endef
armvar = $(eval $(call ARMVAR_RULE,$(1),$(2),$(3)))

# make hostvar SRC=hal/hal_x.c OUT=path DVF='-DLK_FAR=0 ...': a developer-build tool with extra compile flags, objects in a directory keyed by the flags
# (build/obj/host/fNNN; ccache makes a repeat free), for measuring one knob at several settings (hal/distance.sh).
# $(call hostvar,SOURCES,FLAGS): SOURCES are linked with SRC, FLAGS (the game's tool variant) come before DVF.
define HOSTVAR_RULE
DVSRC   = $(1) $$(SRC)
DVF2    = $(2) $$(DVF)
DVDIR   = $$(O)/host/f$$(shell printf '%s' $$(call sq,$$(DVF2)) | cksum | cut -d' ' -f1)
.PHONY: hostvar
hostvar: $(1)
	@test -n '$$(OUT)' -a -n '$$(SRC)' || { echo "make hostvar SRC=hal/hal_x.c OUT=path [DVF=flags]"; exit 1; }
	@mkdir -p $$(DVDIR) $$(dir $$(OUT))
	@printf '%s\n' $$(DVSRC) | DVF_X=$$(call sq,$$(DVF2)) xargs -n1 -P$$(NPROC) sh -c 'o=$$(DVDIR)/$$$$(echo $$$$1 | tr / _).o; eval "$$(CCACHE) $$(CC) $$(CFLAGS) $$$$DVF_X $$(INC) -c $$$$1 -o $$$$o.$$$$$$$$.tmp" && mv $$$$o.$$$$$$$$.tmp $$$$o' _ || { rm -f $$(DVDIR)/*.tmp; exit 1; }
	@$$(CC) $$(foreach s,$$(DVSRC),$$(DVDIR)/$$(subst /,_,$$(s)).o) -o $$(OUT).$$$$$$$$.tmp -lm && mv $$(OUT).$$$$$$$$.tmp $$(OUT)
endef
hostvar = $(eval $(call HOSTVAR_RULE,$(1),$(2)))

QEMU    := qemu-system-arm -M mps2-an505 -display none -monitor none -serial none \
           -semihosting-config enable=on,target=native -icount shift=0 -kernel

# build/pico-play: the window that runs an Arm image at the Pico 2's speed (hal/picoplay_view.c, PICO.md "Play at the Pico's speed")
$(B)/pico-play: $(CP)hal/picoplay_view.c $(CP)hal/picoplay.h $(CP)core/usblink.h
	$(CC) $(CFLAGS) -DCPU_MHZ=$(BOARD_MHZ) $(INC) $(SDLC) $< -o $@ $(SDLL)

# the folder of the console (scripts that run beside a game's Makefile ask for it: CONSOLE=$(make -s print-console))
.PHONY: print-console clean
print-console:
	@cd $(CONSOLE) && pwd

clean:
	rm -rf build build.noindex frame.ppm
