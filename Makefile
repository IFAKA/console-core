# The platform: include/ (the contract), core/, the hosts in hal/, pico/, and the shared build rules (console.mk).
# It holds no game: every game is its own repo with a Makefile that includes console.mk.
# What is built here is the platform's own check: the board's save storage on a simulated flash.
CONSOLE := .
GAMEINC :=
FINGER_X :=
include $(CONSOLE)/console.mk
.DEFAULT_GOAL := all

V_plain :=
$(call variants,plain)

# build/flash [rounds] [seed] | --seed S | --seeds N: the board's save storage (core/flashstore.c) on a simulated NOR flash
$(call tool,flash,plain,core/flashstore.c hal/hal_flash.c)

# build/stereo, build/stereo_mono: the stereo sound contract (a left-only and a right-only tone arrive in the right ear; a mono game is unchanged)
V_st := -DSTEREO_GAME
$(call variants,st)
$(call tool,stereo,st,hal/hal_stereo.c $(CORE))
$(call tool,stereo_mono,plain,hal/hal_stereo.c $(CORE))
# build/hid: mouse counts are never lost or scaled, keys and buttons; the SDL host's key map equals the board's
V_sdl := $(SDLC)
$(call variants,sdl)
$(call tool,hid,sdl,hal/hal_hid.c core/hid_boot.c)
# build/netloop: the network service on the Mac (loopback send and receive)
$(call tool,netloop,plain,hal/hal_netloop.c hal/svc_net_bsd.c pico/netecho/echo.c)

# build/usblinkcheck [build/pico-play]: the USB link's run-length code, and the window on a pretend board (PICO.md "Play over USB")
$(call tool,usblinkcheck,plain,hal/usblinkcheck.c)

BINS := flash stereo stereo_mono hid netloop usblinkcheck
$(call bins,$(BINS))
all: $(BINS)

# make check: the platform's checks: the flash storage, then every game repo found next to this one (their own `make test-*`
# is the real proof; here only the games that are small: the demos). Run the others in their repos after a change in console.mk, core/, hal/ or include/.
GAMES ?= $(abspath $(CONSOLE)/../../console) $(abspath $(CONSOLE)/../../../console) $(abspath $(CONSOLE)/../../../../console)
DEMOS ?= $(firstword $(foreach g,$(GAMES),$(wildcard $(g)/demos)))
check: $(BINS)
	build/flash --seeds 8
	build/flash --async --seeds 8
	build/stereo
	build/stereo_mono
	build/hid
	build/netloop
	build/usblinkcheck
	@if [ -n "$(DEMOS)" ]; then $(MAKE) -C $(DEMOS) CONSOLE=$(abspath $(CONSOLE)) check; else echo "demos: repo not found, skipped"; fi

.PHONY: all check $(BINS)
