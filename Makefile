#
# Moon Engine - single top-level Makefile
#
#   make               build the game -> build/linux/MoonEngine
#   make run           build, then run it on the disc in disc/
#   make clean         remove build/linux/
#
# Everything is compiled and linked straight into one executable: no static
# libraries, no CMake, no downloads.
#
# Options:
#   PLATFORM=linux     linux (default). dc (Dreamcast) is the goal; not yet here.
#   DEBUG=1            debug build (-O0 -g)
#   DEV=0              stable build: no developer keys (PgUp/PgDn, F1/F2) or
#                      F4 overlay (default DEV=1)
#   MOVIES=1           play the game's movies: links libav from
#                      build/libav/linux (run tools/build_libav.sh linux first)
#   M32=0              64-bit build (default M32=1: 32-bit, -m32, like the
#                      Dreamcast; SSE2 maths so the
#                      physics matches the 64-bit build). Needs i386 SDL2
#                      and GL dev packages; i386 libcurl is optional
#                      (without it, no update checks)
#   DISC=<iso>         disc image for `make run` (default: the .iso in disc/)
#   V=1                show full command lines
#
#   make assets        everything the Dreamcast build reads, converted from the
#                      disc image into pc/ (git-ignored); says what is still
#                      to be converted, and checks the result against the disc
#   make dcsim         the Dreamcast build as a Linux program on a simulated
#                      heap and VRAM, drawing nothing (src/platform/dcsim)
#   make dc STACK=1    also lists the functions that use the most stack and the
#                      deepest chain of calls (STACK_MAX=20 lines)
#   make bench         headless physics timing (6-car race on Tsukuba)
#
# Needs: a C compiler, Python 3, SDL2, libcurl and OpenGL development files,
# and the sh4zam submodule (git submodule update --init).
#

PLATFORM ?= linux
DEBUG    ?= 0
DEV      ?= 1
MOVIES   ?= 0
M32      ?= 1
VERSION  := 0.5.2

ifeq ($(PLATFORM),dc)
  ifndef KOS_BASE
    $(error PLATFORM=dc needs the KOS environment: source /opt/toolchains/dc/kos/environ.sh, or use make dc)
  endif
  override M32 := 0
else ifneq ($(PLATFORM),linux)
  $(error PLATFORM must be linux or dc)
endif

CC      ?= cc
PYTHON  ?= python3
PKG     ?= pkg-config

BUILD ?= build/$(PLATFORM)$(if $(filter 0,$(M32)),-64)
GEN   := $(BUILD)/gen
OBJ   := $(BUILD)/obj
EXE   := $(BUILD)/MoonEngine

ifeq ($(V),1)
  Q :=
  say :=
else
  Q := @
  say = @printf '  %-6s %s\n' $(1) $(2);
endif

# ---- flags -------------------------------------------------------------------

ifeq ($(DEBUG),1)
  OPT := -O0 -g
else
  OPT := -O3 -DNDEBUG
endif

ifeq ($(PLATFORM),dc)
  # kos-cc adds the KOS flags, includes and (when linking) libraries
  override CC := kos-cc
  # as DMS-Engine: -O3, LTO (KOS's -flto=auto), fsrra and fsca for 1/sqrt and
  # sin/cos. A function GCC dies on gets MOON_DC_NO_OPT (dc_compat.h).
  OPT := $(if $(filter 1,$(DEBUG)),-O0 -g,-O3 -DNDEBUG -mfsrra -mfsca)
else ifeq ($(M32),1)
  CC  := $(CC) -m32 -msse2 -mfpmath=sse
  CXX := $(CXX) -m32 -msse2 -mfpmath=sse
  PKG := PKG_CONFIG_LIBDIR=/usr/lib/i386-linux-gnu/pkgconfig:/usr/share/pkgconfig $(PKG)
else
  # the physics keeps addresses in 32-bit words (phys_mem.h): its tables must sit low
  CC  := $(CC) -fno-pie -no-pie
  CXX := $(CXX) -fno-pie -no-pie
endif
ifneq ($(PLATFORM),dc)
SDL_CFLAGS := $(shell $(PKG) --cflags sdl2)
SDL_LIBS   := $(shell $(PKG) --libs sdl2)
CURL_LIBS  := $(shell $(PKG) --libs libcurl 2>/dev/null)
endif

CPPFLAGS := -DMOON_DEV_BUILD=$(DEV) -DMINIZ_STATIC_DEFINE -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 \
  -I$(GEN) -Iinclude -Isrc/core -Isrc/core/physics -Isrc/platform/sdl -Isrc/app \
  -Ithird_party/ps2float -Ithird_party/miniz -Ithird_party/sh4zam/include $(SDL_CFLAGS) \
  -include src/platform/common/msvc_compat.h
CFLAGS  := -std=gnu11 $(OPT) -MMD -MP
LDLIBS  := $(SDL_LIBS) $(CURL_LIBS) -lGL -lm -ldl -pthread
ifeq ($(CURL_LIBS),)
  CPPFLAGS += -DMOON_NO_CURL
endif
ifeq ($(PLATFORM),dc)
  # each function's stack and calls, in .su and .ci files beside the objects (STACK=1)
  STACK_INFO := -fstack-usage -fcallgraph-info=su -fno-lto # LTO writes them only at the link
  CFLAGS += $(STACK_INFO)
  CPPFLAGS := $(filter-out -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64,$(CPPFLAGS)) -DMOON_DC -DMOON_NO_CURL -Isrc/platform/dc -include src/platform/dc/dc_compat.h
  LDLIBS := -lpthread -lm
endif

# ---- sources -----------------------------------------------------------------

# Game front end, launcher (studio room), options, audio glue.
APP := \
  src/app/main.c src/app/music_library.c src/app/launcher.c src/app/launcher_ui.c \
  src/app/launcher_text.c src/app/stb_impl.c src/app/hud_font.c src/app/launcher_config.c \
  src/app/launcher_photos.c src/app/launcher_icons.c src/app/launcher_gallery.c \
  src/app/launcher_audio.c src/app/launcher_mixer.c src/app/moon_http.c \
  src/app/photo_travel.c src/app/pregrid_audio.c src/app/race_audio.c \
  src/app/loading_screen.c src/app/video_settings.c src/app/desktop_input.c \
  src/app/options_store.c src/app/engine_swaps.c src/app/sound_lab.c src/app/save_ui.c \
  src/app/save_package.c src/app/race_game.c src/app/discord_presence.c \
  src/app/brand_logo.c src/app/app_update.c src/app/launcher_update.c \
  src/app/renderer_startup.c src/app/disc_checkpoint.c src/core/sound_turbo.c

# Disc formats, UI, menus, career, saves, sound (no SDL).
CORE := \
  src/core/placeholder.c src/core/race_camera.c src/core/inflate.c src/core/vol.c src/core/mod_merge.c \
  src/core/mod_manifest.c src/core/model_write.c src/core/model.c src/core/driver_model.c \
  src/core/course.c src/core/assist_line.c src/core/specdb.c src/core/favorites.c \
  src/core/spectables.c src/core/tex1.c src/core/gpb.c src/core/mproject.c src/core/ui.c \
  src/core/ui_motion.c src/core/race_hud.c src/core/race_smoke.c src/core/race_leaves.c \
  src/core/race_result.c src/core/race_mission.c src/core/logger_view.c \
  src/core/race_pause.c src/core/race_bspec.c src/core/race_pitmenu.c \
  src/core/course_motion.c src/core/course_tvcam.c src/core/strobe_player.c \
  src/core/music.c src/core/pcm_music.c src/core/race_sound.c src/core/spu.c \
  src/core/sound.c src/core/sound_sequence.c src/core/pss_audio.c src/core/ipic.c \
  src/core/strobe.c src/core/boot_notice.c src/core/glyph_sdf.c src/core/ui_hd.c \
  src/core/font.c src/core/rtext.c src/core/career_blob.c src/core/gtmode_game.c \
  src/core/career_race_lookup.c src/core/career_admission.c src/core/career_license.c \
  src/core/career_license_disc.c src/core/career_event.c \
  src/core/career_race_lookup_disc.c src/core/career_setting.c src/core/career_parts.c \
  src/core/career_parts_disc.c src/core/career_calendar.c src/core/career_bspec.c \
  src/core/career_home.c src/core/career_calendar_disc.c src/core/career_prices.c \
  src/core/career_prices_disc.c src/core/career_oil_disc.c src/core/save.c \
  src/core/replay_file.c src/core/disc_replay.c src/core/photo_pause.c \
  src/core/ranking_code.c src/core/save_state.c src/core/save_ps2.c src/core/menu.c \
  src/core/pad_config.c src/core/arcade.c src/core/adhoc/adhoc_code.c \
  src/core/adhoc/adhoc_vm.c third_party/ps2float/ps2float.c

CORE += \
  src/core/driver_pose.c src/core/course_gadget.c src/core/photo_mode.c \
  src/core/album_slide.c src/core/license_image.c src/core/license_presentation.c \
  src/core/license_concourse.c src/core/license_motion.c src/core/race_pit_crew.c \
  src/core/race_pit_walk.c src/core/course_pregrid.c src/core/font_layout.c \
  src/core/sound_sequence_clock.c src/core/mot1.c src/core/car_service.c \
  src/core/career_original.c src/core/career_oil.c src/core/ps2_media.c \
  src/core/race_car_sound.c src/core/sound_driver.c src/core/career_vehicle.c

# Platform layer: file I/O, pacing, and the SDL2 + OpenGL backend.
PLATFORM_SRC := \
  src/platform/common/frame_pacing.c src/platform/common/file_stdio.c \
  src/platform/common/album_storage.c src/platform/common/jpeg_storage.c \
  src/platform/common/renderer_backend.c \
  src/platform/sdl/music_override.c src/platform/sdl/plat_sdl.c src/platform/sdl/moon_pref.c \
  src/platform/sdl/pad_sdl.c src/platform/sdl/frame_profile.c src/platform/sdl/video_gl.c \
  src/platform/sdl/gl.c src/platform/sdl/render3d.c src/platform/sdl/switch_render.c \
  src/platform/sdl/fsr.c src/platform/sdl/movie.c src/platform/sdl/showroom.c \
  src/platform/sdl/wall_media.c src/platform/sdl/screen_setting.c \
  src/platform/sdl/car_model.c src/platform/sdl/race_view.c src/platform/sdl/race_lights.c \
  src/platform/sdl/plat_process.c src/platform/sdl/dev_overlay.c \
  src/platform/sdl/plat_pick_disc.c src/platform/sdl/vk_stubs.c

PLATFORM_SRC += src/platform/sdl/license_scene.c

ifeq ($(MOVIES),1)
  LIBAV := build/libav/linux
  LIBAV_LIBS := $(addprefix $(LIBAV)/lib/,libavfilter.a libavformat.a libavcodec.a \
    libswresample.a libswscale.a libavutil.a)
  $(if $(wildcard $(firstword $(LIBAV_LIBS))),,$(error MOVIES=1 needs $(LIBAV)/lib: run tools/build_libav.sh linux))
  PLATFORM_SRC += src/platform/switch/movie_ffmpeg.c src/platform/switch/movie_decode.c
  CPPFLAGS += -DMOON_LINKED_MOVIES=1 -Ibuild/libav/ffmpeg-src -I$(LIBAV)/build
  LDLIBS := -Wl,--start-group $(LIBAV_LIBS) -Wl,--end-group $(LDLIBS)
else
  APP += src/app/prepare_ffmpeg.c
endif


MINIZ := third_party/miniz/miniz.c third_party/miniz/miniz_tdef.c \
  third_party/miniz/miniz_tinfl.c third_party/miniz/miniz_zip.c

# Car and race physics: plain C floats, sqrt and trig through sh4zam.
PHYSICS := phys_mem fpu_env curve mathf setup record garage runway lines init session laps \
  course_objects license_session engine car aero tyre drivetrain wheels clutch \
  gearbox body suspension chassis view surface ground collision walls driver ai \
  slip wear race misc step steer aids race_run ai_decision ai_race_craft ai_pace
PHYSICS_SRC := $(PHYSICS:%=src/core/physics/%.c) src/core/logger.c

# sh4zam: the SH4 back-end on the Dreamcast, the portable C one here.
SH4ZAM := third_party/sh4zam/source/shz_version.c \
  third_party/sh4zam/source/sw/shz_complex_sw.c \
  third_party/sh4zam/source/sw/shz_matrix_sw.c \
  third_party/sh4zam/source/sw/shz_xmtrx_sw.c

# Dreamcast: the game (src/app without the PC's launcher, updater and
# downloader), the core and physics, and src/platform/dc. dc_stubs.c holds
# do-nothing stand-ins for the PC platform layer until each is written.
DC_SH4ZAM := third_party/sh4zam/source/shz_version.c \
  third_party/sh4zam/source/sh4/shz_complex_sh4.c \
  third_party/sh4zam/source/sh4/shz_matrix_sh4.c
DC_ASM := third_party/sh4zam/source/sh4/shz_mem_sh4.s \
  third_party/sh4zam/source/sh4/shz_xmtrx_sh4.s src/platform/dc/dc_fast_strip.s
DC_APP := $(filter-out src/app/launcher%.c src/app/moon_http.c src/app/app_update.c,$(APP))
DC_SRC := $(DC_APP) $(CORE) $(PHYSICS_SRC) $(MINIZ) $(DC_SH4ZAM) \
  src/platform/common/file_stdio.c src/platform/common/album_storage.c \
  src/platform/common/renderer_backend.c src/platform/sdl/car_model.c \
  src/platform/sdl/frame_profile.c src/platform/sdl/screen_setting.c \
  src/platform/sdl/license_scene.c src/platform/sdl/race_lights.c \
  src/platform/dc/dc_render.c src/platform/dc/dc_shapes.c src/platform/dc/dc_prof.c src/platform/dc/dc_alive.c \
  src/platform/dc/dc_video.c src/platform/dc/dc_input.c src/platform/dc/dc_sample.c \
  src/platform/dc/dc_platform.c src/platform/dc/dc_race_view.c src/platform/dc/dc_showroom.c \
  src/platform/dc/dc_stubs.c \
  $(GEN)/moon_logo.c $(GEN)/wall_media_embedded.c
# make dc-race: the drawn race test (main_dc.c, no menus) -> gt4_race.elf
DC_RACE_SRC := $(CORE) $(PHYSICS_SRC) $(MINIZ) $(DC_SH4ZAM) src/platform/common/file_stdio.c \
  src/platform/dc/main_dc.c src/platform/dc/dc_render.c src/platform/dc/dc_shapes.c src/platform/dc/dc_prof.c src/platform/dc/dc_alive.c src/platform/sdl/race_lights.c
# KOS's -ffast-math lets GCC assume no infinity and drop gt4_sat (phys.h), the
# clamp the physics' "no ground" (-FLT_MAX) needs; elsewhere the flag would
# cost a library call (__unordsf2) on many float compares.
ifeq ($(PLATFORM),dc)
$(patsubst %.c,$(OBJ)/%.o,$(PHYSICS_SRC)): CFLAGS += -fno-finite-math-only
endif
DC_OBJ := $(patsubst %.c,$(OBJ)/%.o,$(DC_SRC)) $(patsubst %.s,$(OBJ)/%.o,$(DC_ASM))
DC_RACE_OBJ := $(patsubst %.c,$(OBJ)/%.o,$(DC_RACE_SRC)) $(patsubst %.s,$(OBJ)/%.o,$(DC_ASM))
DC_ELF := $(BUILD)/gt4.elf
# make dc MEMTRACE=1: prints who holds the heap at each scripted "heap" line
ifdef MEMTRACE
DC_OBJ += $(OBJ)/src/platform/dc/dc_memtrace.o
DC_ELF := $(BUILD)/gt4_mem.elf
DC_WRAP := -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free
endif

# Embedded data.
GEN_HDR := $(GEN)/launcher_release.h
GEN_SRC := $(GEN)/moon_logo.c $(GEN)/fsr_source.c $(GEN)/wall_media_embedded.c

# ---- objects -----------------------------------------------------------------

ALL_SRC := $(APP) $(CORE) $(PLATFORM_SRC) $(PHYSICS_SRC) $(MINIZ) $(SH4ZAM) $(GEN_SRC)
ALL_OBJ := $(patsubst %.c,$(OBJ)/%.o,$(ALL_SRC))

# ---- rules -------------------------------------------------------------------

.PHONY: all run bench clean assets dc dc-race dcsim viewer stack cdi vbench
STACK_MAX ?= 20
ifeq ($(PLATFORM),dc)
all: gt4.elf
else
all: $(EXE)
endif

# make dc: the Dreamcast build (sources KOS's environ.sh); the ELF is copied
# to the repo root, beside pc/, which it reads as /pc through dcload.
dc:
	@. /opt/toolchains/dc/kos/environ.sh && $(MAKE) --no-print-directory PLATFORM=dc

dc-race:
	@. /opt/toolchains/dc/kos/environ.sh && $(MAKE) --no-print-directory PLATFORM=dc gt4_race.elf

gt4_race.elf: $(DC_RACE_OBJ)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $(BUILD)/$@ $^ $(LDLIBS)
	$(Q)cp $(BUILD)/$@ $@

# make vbench: tools/vbench, dc_render.c's drawing on a made-up road, timed on
# the console (vbench.elf in the repo root, sent with dcload)
vbench:
	@. /opt/toolchains/dc/kos/environ.sh && $(MAKE) --no-print-directory PLATFORM=dc vbench.elf

VBENCH_OBJ := $(OBJ)/tools/vbench/bench.o $(OBJ)/tools/vbench/stubs.o $(OBJ)/tools/vbench/sq_pairs.o \
  $(patsubst %.c,$(OBJ)/%.o,$(DC_SH4ZAM)) $(patsubst %.s,$(OBJ)/%.o,$(DC_ASM))
# where dcload finds pc/ when sent without -c (/pc is the PC's /)
$(OBJ)/tools/vbench/bench.o: CPPFLAGS += -DVBENCH_PC='"/pc$(CURDIR)/pc"'
vbench.elf: $(VBENCH_OBJ)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $@ $^ $(LDLIBS)

gt4.elf: $(DC_ELF) file-list
	$(Q)cp $< $@
	@echo "  ELF    $@"

ifdef STACK
all: stack
stack: gt4.elf
	@$(PYTHON) -I tools/stack_use.py $(STACK_MAX) $(DC_OBJ:.o=.ci)
endif

$(DC_ELF): $(DC_OBJ)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) $(DC_WRAP) -o $@ $^ $(LDLIBS)

# make dcsim: the Dreamcast's sources for this PC, 32-bit, over a stand-in KOS
# that only counts memory (src/platform/dcsim/dcsim.c). Its heap starts where
# the Dreamcast's does, so it needs make dc first.
ifeq ($(PLATFORM),linux)
SIM := build/dcsim
SIM_SRC := $(filter-out $(DC_SH4ZAM),$(DC_SRC)) $(SH4ZAM) src/platform/dcsim/dcsim.c
SIM_OBJ := $(patsubst %.c,$(SIM)/obj/%.o,$(SIM_SRC))
SIM_END = $(shell /opt/toolchains/dc/sh-elf/bin/sh-elf-nm gt4.elf | awk '$$3 == "_end" { print $$1 }')
SIM_FLAGS := -DMOON_DC -DMOON_DCSIM -DMOON_NO_CURL -DSHZ_TLS_MODEL=1 -Isrc/platform/dcsim/kos -Isrc/platform/dc \
  -include src/platform/dc/dc_compat.h
comma := ,
SIM_WRAP := $(patsubst %,-Wl$(comma)--wrap=%,malloc calloc realloc memalign free strdup mallinfo fopen \
  opendir stat open access mkdir remove unlink rename)
dcsim: $(SIM)/MoonEngine
$(SIM)/MoonEngine: $(SIM_OBJ)
	$(call say,LINK,$@)
	$(Q)$(CC) -no-pie -Wl,--gc-sections -o $@ $^ $(SIM_WRAP) -lm -pthread
$(SIM)/obj/src/platform/dcsim/dcsim.o: SIM_FLAGS += -DDCSIM_HEAP_START=0x$(SIM_END)u
$(SIM)/obj/%.o: %.c | $(GEN_HDR)
	$(call say,CC,$<)
	@mkdir -p $(@D)
	$(Q)$(CC) $(filter-out -D_FILE_OFFSET_BITS=64 $(SDL_CFLAGS),$(CPPFLAGS)) $(SIM_FLAGS) -std=gnu11 -O2 -g -fno-pie -ffunction-sections -fdata-sections -MMD -MP -c $< -o $@
-include $(SIM_OBJ:.o=.d)
endif


$(OBJ)/%.o: %.s
	$(call say,AS,$<)
	@mkdir -p $(@D)
	$(Q)$(CC) -c $< -o $@

$(EXE): $(ALL_OBJ) $(EXTRA_OBJ)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $@ $^ $(LDLIBS)


$(OBJ)/%.o: %.c | $(GEN_HDR)
	$(call say,CC,$<)
	@mkdir -p $(@D)
	$(Q)$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(GEN_HDR): tools/configure_update.py Makefile
	$(call say,GEN,$@)
	$(Q)$(PYTHON) tools/configure_update.py $(VERSION) $(GEN)/no-publish.ini $@

$(GEN)/moon_logo.c: res/logo_black.png res/logo_white.png res/moonengine_icon.png \
                    src/app/assets/ui/cog_24.png tools/embed_bin.py
	$(call say,GEN,$@)
	$(Q)$(PYTHON) tools/embed_bin.py $@ moon_logo_black=res/logo_black.png \
	  moon_logo_white=res/logo_white.png moon_logo_icon=res/moonengine_icon.png \
	  moon_cog_24=src/app/assets/ui/cog_24.png

$(GEN)/fsr_source.c: third_party/fsr1/ffx_a.h third_party/fsr1/ffx_fsr1.h tools/embed_bin.py
	$(call say,GEN,$@)
	$(Q)$(PYTHON) tools/embed_bin.py $@ --elem char fsr_ffx_a=third_party/fsr1/ffx_a.h \
	  fsr_ffx_fsr1=third_party/fsr1/ffx_fsr1.h

# assets/wall.bpack is optional user content; absent means an empty pack.
$(GEN)/wall_media_embedded.c: tools/embed_bin.py $(wildcard assets/wall.bpack)
	$(call say,GEN,$@)
	$(Q)$(PYTHON) tools/embed_bin.py $@ --size "unsigned long" --len --rows 24 --missing-ok \
	  moon_wall_media_pack=assets/wall.bpack

# Headless physics timing: a B-spec race on the disc, no window or sound.
BENCH := $(BUILD)/physics_step_cost
BENCH_LIB := $(BUILD)/libcore.a
BENCH_LIB_SRC := $(CORE) $(PHYSICS_SRC) $(MINIZ) $(SH4ZAM) \
  $(filter src/platform/common/%,$(PLATFORM_SRC))
$(BENCH_LIB): $(patsubst %.c,$(OBJ)/%.o,$(BENCH_LIB_SRC))
	$(call say,AR,$@)
	$(Q)rm -f $@ && $(AR) rcs $@ $^
$(BENCH): $(OBJ)/tools/physics_step_cost.o $(BENCH_LIB)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $@ $< $(BENCH_LIB) -lm -pthread

DISC ?= $(shell ls disc/*.iso 2>/dev/null | head -n 1)

# make assets: from the disc image (disc/, never modified) into pc/
# (git-ignored): pc/dc converted, pc/vol and pc/root as on the disc. The
# Dreamcast build reads that folder, the PC's game the disc image.
PC ?= pc

# the player's folders: dcload cannot make them
gt4.elf: | $(PC)/user/saves/replays
$(PC)/user/saves/replays:
	@mkdir -p $(PC)/user/saves/replays $(PC)/user/mods $(PC)/user/Music

# make cdi: gt4.cdi, a selfboot disc (mkdcdisc) with gt4.elf and only what a
# race at Tsukuba started directly reads (tools/cdi_tsukuba.lst, plus wheels
# and wings), from pc/. The game finds /cd/vol.lst and reads /cd; the
# player's files go to /ram/, lost at power off.
MKDCDISC ?= mkdcdisc
CDI_DIR  := $(CURDIR)/build/cdi
cdi: dc
	@test -f $(PC)/dc/crs/tsukuba.dcm || { echo "no $(PC)/dc (make assets)" >&2; exit 1; }
	@echo "  DISC   gt4.cdi"
	$(Q)rm -rf $(CDI_DIR) && mkdir -p $(CDI_DIR)/shots $(CDI_DIR)/dc
	$(Q)grep -v '^#' tools/cdi_tsukuba.lst | (cd $(PC) && cpio -pdmL --quiet $(CDI_DIR))
	$(Q)cp -rL $(PC)/dc/wheel $(PC)/dc/wing $(CDI_DIR)/dc/
	$(Q)echo "--skip-intro --drive --race-course tsukuba --race-car ka_01" > $(CDI_DIR)/shots/args.txt
	$(Q)$(PYTHON) -I tools/assets/file_list.py $(CDI_DIR)
	$(Q)$(MKDCDISC) -e gt4.elf -D $(CDI_DIR) -o gt4.cdi -n "Moon Engine" -N

# what is in pc/vol, as one file: the console does not walk the folder itself
.PHONY: file-list
file-list:
	$(Q)$(PYTHON) -I tools/assets/file_list.py $(PC)

EXTRACT := $(BUILD)/gt4_extract
$(EXTRACT): $(OBJ)/tools/assets/gt4_extract.o $(BENCH_LIB)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $@ $< $(BENCH_LIB) -lm -pthread

# Everything comes straight from the disc image; what is converted is not
# unpacked first, and gt4_extract names what has still to be converted.
# V_* are the versions of what is made: raise one when its converter's output
# changes, and make assets makes that kind again, here and in everyone's pc/.
V_FILES := 3
V_CRS := 2
V_VIS := 1
V_CAR := 3
V_PAINT := 1
V_FITTED := 1
V_UI := 1
V_MENU := 1
V_CORE := 1
NEED_DISC = $(if $(DISC),,$(error no disc image: put the .iso in disc/ or pass DISC=<iso>))
MADE := $(PC)/.made
DONE_FILES := $(MADE)/files-$(V_FILES)
DONE_CORE := $(MADE)/core-$(V_CORE)-$(V_FILES)
DONE_CRS := $(MADE)/crs-$(V_CRS)
DONE_VIS := $(MADE)/vis-$(V_VIS)-$(V_CRS)
DONE_CAR := $(MADE)/car-$(V_CAR)
DONE_PAINT := $(MADE)/paint-$(V_PAINT)-$(V_CAR)
DONE_FITTED := $(MADE)/fitted-$(V_FITTED)
DONE_UI := $(MADE)/ui-$(V_UI)
DONE_MENU := $(MADE)/menu-$(V_MENU)
done = @mkdir -p $(MADE) && rm -f $(MADE)/$(1)-* && touch $@

$(DONE_FILES): | $(EXTRACT)
	$(NEED_DISC)
	rm -rf $(PC)/vol $(PC)/movies $(PC)/root $(PC)/.extracted
	$(EXTRACT) "$(DISC)" $(PC)
	$(call done,files)

# Courses for the Dreamcast renderer: pc/dc/crs/<course>.dcm (strips, groups,
# twiddled textures; src/platform/dc/dcm.h). One again: make assets DC_COURSES=tsukuba
DC_COURSES ?= all
DC_TEX_MAX ?= 256
DC_TEX_CAR ?= 256
DCMESH := $(BUILD)/gt4_dcmesh
$(DCMESH): $(OBJ)/tools/assets/gt4_dcmesh.o $(OBJ)/src/platform/sdl/car_model.o $(BENCH_LIB)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $@ $(filter %.o,$^) $(BENCH_LIB) -lm -pthread
# what shows from where on each course, drawn on this PC's graphics card
HIDE := $(BUILD)/gt4_hide
$(HIDE): $(OBJ)/tools/assets/gt4_hide.o $(BENCH_LIB)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $@ $(filter %.o,$^) $(BENCH_LIB) -lEGL -lOpenGL -lm -pthread
ifeq ($(DC_COURSES),all)
# then everything against the disc, and the textures' working copies go
assets: $(DONE_FILES) $(DONE_CORE) $(DONE_CRS) $(DONE_VIS) $(DONE_CAR) $(DONE_PAINT) $(DONE_FITTED) $(DONE_UI) $(DONE_MENU)
	$(NEED_DISC)
	$(DCMESH) "$(DISC)" --check $(PC)/dc
	@rm -rf $(PC)/dc/tex
	$(Q)$(PYTHON) -I tools/assets/file_list.py $(PC)
	@du -sh $(PC) | sed 's/^/assets: all made, /'
else
assets: $(DC_COURSES:%=course-%)
endif
course-%: $(DCMESH) $(HIDE)
	$(NEED_DISC)
	@mkdir -p $(PC)/dc/crs
	$(DCMESH) "$(DISC)" $* $(PC)/dc/crs/$*.dcm $(DC_TEX_MAX)
	$(HIDE) $(PC)/dc/crs $*
# tracks and cars, the disc's beside the Dreamcast's, in the browser (tools/viewer)
VIEW_PORT ?= 8766
viewer: $(DCMESH)
	$(NEED_DISC)
	python3 tools/viewer/serve.py "$(DISC)" $(DCMESH) $(PC)/dc $(BUILD)/viewer $(VIEW_PORT)
# the menus' images as PVR textures, in copies of their packages
$(DONE_UI): | $(DCMESH)
	$(NEED_DISC)
	@rm -rf $(PC)/dc/ui && mkdir -p $(PC)/dc/ui
	$(DCMESH) "$(DISC)" --ui $(PC)/dc/ui
	$(call done,ui)
# CORE.GT4 unpacked: phys_mem.c reads its tables from it instead of unpacking 6 MB;
# and its tables, for the loaders that unpack it all to copy a few (vol.h)
$(DONE_CORE): $(DONE_FILES) | $(DCMESH)
	$(DCMESH) "$(DISC)" --core $(PC)/root/CORE.BIN
	$(DCMESH) "$(DISC)" --tables $(PC)/root/CORE.TAB
	$(call done,core)
# every car, by day, dusk and night: pc/dc/car/<label>[_z1|_z2].dcm
$(DONE_CAR): | $(DCMESH)
	$(NEED_DISC)
	@rm -rf $(PC)/dc/car && mkdir -p $(PC)/dc/car
	$(DCMESH) "$(DISC)" --car all $(PC)/dc/car $(DC_TEX_CAR)
	$(call done,car)
# their other paints: pc/dc/car/<label>.pnt
$(DONE_PAINT): $(DONE_CAR) | $(DCMESH)
	$(DCMESH) "$(DISC)" --paint all $(PC)/dc/car $(DC_TEX_CAR)
	$(call done,paint)
# wheels and wings to fit on them: pc/dc/wheel, pc/dc/wing/<label>.dcm
$(DONE_FITTED): | $(DCMESH)
	$(NEED_DISC)
	@rm -rf $(PC)/dc/wheel $(PC)/dc/wing && mkdir -p $(PC)/dc
	$(DCMESH) "$(DISC)" --fitted $(PC)/dc
	$(call done,fitted)
# the menus' car showroom: pc/dc/menu/studio<n>.dcm
$(DONE_MENU): | $(DCMESH)
	$(NEED_DISC)
	@mkdir -p $(PC)/dc/menu
	$(DCMESH) "$(DISC)" --studio $(PC)/dc/menu
	$(call done,menu)
# every race course, four at a time; one that fails stops it here
$(DONE_CRS): | $(DCMESH)
	$(NEED_DISC)
	@rm -rf $(PC)/dc/crs && mkdir -p $(PC)/dc/crs
	$(DCMESH) "$(DISC)" --courses > $(PC)/dc/crs/.list
	xargs -a $(PC)/dc/crs/.list -P 4 -I{} sh -c '$(DCMESH) "$$0" {} $(PC)/dc/crs/{}.dcm $(DC_TEX_MAX) 2>$(PC)/dc/crs/{}.log && rm $(PC)/dc/crs/{}.log || { echo "course {} NOT converted: $(PC)/dc/crs/{}.log"; exit 1; }' "$(DISC)"
	@rm $(PC)/dc/crs/.list
	$(call done,crs)

# then what shows from where on each, and which are read while driving
$(DONE_VIS): $(DONE_CRS) | $(HIDE)
	@rm -f $(PC)/dc/crs/*.vis
	ls $(PC)/dc/crs | sed -n 's/\.dcm$$//p' | xargs -P 4 -n 1 $(HIDE) $(PC)/dc/crs
	$(call done,vis)

# The PC's game runs from the disc image: pc/ has only what the Dreamcast reads.
GAME_DATA = $(DISC)
run: $(EXE)
	$(EXE) "$(GAME_DATA)"

bench: $(BENCH)
	$(BENCH) "$(DISC)" tsukuba 6 3000 5

clean:
	rm -rf $(BUILD)

-include $(ALL_OBJ:.o=.d) $(DC_OBJ:.o=.d)
