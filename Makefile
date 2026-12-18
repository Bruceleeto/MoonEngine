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
#                      Dreamcast and the software PVR; SSE2 maths so the
#                      physics matches the 64-bit build). Needs i386 SDL2
#                      and GL dev packages; i386 libcurl is optional
#                      (without it, no update checks)
#   PVR=1              PC preview of the Dreamcast renderer: a second window
#                      drawn by libpvr (software PVR, tools/gpu_pvr) through
#                      the KOS pvr API; run with MOON_PVR=1
#   DISC=<iso>         disc image for `make run` (default: the .iso in disc/)
#   V=1                show full command lines
#
#   make assets        unpack the disc image into pc/ (git-ignored); the game
#                      and `make run` then use pc/ instead of the .iso
#   make bench         headless physics timing (6-car race on Tsukuba)
#
# Needs: a C compiler, Python 3, SDL2, libcurl and OpenGL development files,
# and the sh4zam submodule (git submodule update --init).
#

PLATFORM ?= linux
DEBUG    ?= 0
DEV      ?= 1
MOVIES   ?= 0
PVR      ?= 0
M32      ?= 1
VERSION  := 0.5.2

ifeq ($(PLATFORM),dc)
  ifndef KOS_BASE
    $(error PLATFORM=dc needs the KOS environment: source /opt/toolchains/dc/kos/environ.sh, or use make dc)
  endif
  override M32 := 0
  override PVR := 0
else ifneq ($(PLATFORM),linux)
  $(error PLATFORM must be linux or dc)
endif

CC      ?= cc
PYTHON  ?= python3
PKG     ?= pkg-config

BUILD ?= build/$(PLATFORM)$(if $(filter 0,$(M32)),-64)$(if $(filter 1,$(PVR)),-pvr)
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
  # no LTO: sh-elf GCC 15 dies in reload (gen_reg_rtx) on the physics at link time
  OPT := $(if $(filter 1,$(DEBUG)),-O0 -g,-O2 -DNDEBUG) -fno-lto
else ifeq ($(M32),1)
  CC  := $(CC) -m32 -msse2 -mfpmath=sse
  CXX := $(CXX) -m32 -msse2 -mfpmath=sse
  PKG := PKG_CONFIG_LIBDIR=/usr/lib/i386-linux-gnu/pkgconfig:/usr/share/pkgconfig $(PKG)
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
  CPPFLAGS := $(filter-out -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64,$(CPPFLAGS)) -DMOON_DC -Isrc/platform/dc -include src/platform/dc/dc_compat.h
  LDLIBS := -lm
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
  src/core/placeholder.c src/core/inflate.c src/core/vol.c src/core/mod_merge.c \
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

# The software PVR (PC only): libpvr + the KOS pvr API on it.
GPU_PVR := tools/gpu_pvr
GPU_PVR_CXX := $(GPU_PVR)/libpvr/pvr.cpp $(GPU_PVR)/libpvr/ta.cpp $(GPU_PVR)/libpvr/core.cpp \
  $(GPU_PVR)/libpvr/texture.cpp $(GPU_PVR)/kos_pvr.cpp
GPU_PVR_C := $(GPU_PVR)/kos_prim.c $(GPU_PVR)/pvr_host.c
GPU_PVR_OBJ := $(patsubst %,$(OBJ)/%.o,$(GPU_PVR_CXX) $(GPU_PVR_C))
GPU_PVR_INC := -I$(GPU_PVR) -I$(GPU_PVR)/kos
ifeq ($(PVR),1)
  PLATFORM_SRC += src/platform/sdl/pvr_preview.c
  CPPFLAGS += -DMOON_PVR_PREVIEW=1 $(GPU_PVR_INC)
  EXTRA_OBJ += $(GPU_PVR_OBJ)
  LDLIBS += -lstdc++
endif

MINIZ := third_party/miniz/miniz.c third_party/miniz/miniz_tdef.c \
  third_party/miniz/miniz_tinfl.c third_party/miniz/miniz_zip.c

# Car and race physics: plain C floats, sqrt and trig through sh4zam.
PHYSICS := guest_ram fpu_env curve mathf setup record garage runway lines init session laps \
  course_objects license_session engine car aero tyre drivetrain wheels clutch \
  gearbox body suspension chassis view surface ground collision walls driver ai \
  slip wear race misc step steer aids race_run ai_decision ai_race_craft ai_pace
PHYSICS_SRC := $(PHYSICS:%=src/core/physics/%.c) src/core/logger.c

# sh4zam: the SH4 back-end on the Dreamcast, the portable C one here.
SH4ZAM := third_party/sh4zam/source/shz_version.c \
  third_party/sh4zam/source/sw/shz_complex_sw.c \
  third_party/sh4zam/source/sw/shz_matrix_sw.c \
  third_party/sh4zam/source/sw/shz_xmtrx_sw.c

# Dreamcast: the engine's core and physics with a KOS entry point (no
# renderer yet: src/platform/dc/main_dc.c runs a headless race from /pc).
DC_SH4ZAM := third_party/sh4zam/source/shz_version.c \
  third_party/sh4zam/source/sh4/shz_complex_sh4.c \
  third_party/sh4zam/source/sh4/shz_matrix_sh4.c
DC_ASM := third_party/sh4zam/source/sh4/shz_mem_sh4.s \
  third_party/sh4zam/source/sh4/shz_xmtrx_sh4.s
DC_SRC := $(CORE) $(PHYSICS_SRC) $(MINIZ) $(DC_SH4ZAM) src/platform/common/file_stdio.c \
  src/platform/dc/main_dc.c src/platform/dc/dc_render.c
DC_OBJ := $(patsubst %.c,$(OBJ)/%.o,$(DC_SRC)) $(patsubst %.s,$(OBJ)/%.o,$(DC_ASM))
DC_ELF := $(BUILD)/MoonEngine.elf

# Embedded data.
GEN_HDR := $(GEN)/launcher_release.h
GEN_SRC := $(GEN)/moon_logo.c $(GEN)/fsr_source.c $(GEN)/wall_media_embedded.c

# ---- objects -----------------------------------------------------------------

ALL_SRC := $(APP) $(CORE) $(PLATFORM_SRC) $(PHYSICS_SRC) $(MINIZ) $(SH4ZAM) $(GEN_SRC)
ALL_OBJ := $(patsubst %.c,$(OBJ)/%.o,$(ALL_SRC))

# ---- rules -------------------------------------------------------------------

.PHONY: all run bench clean pvrtest assets dc
ifeq ($(PLATFORM),dc)
all: MoonEngine.elf
else
all: $(EXE)
endif

# make dc: the Dreamcast build (sources KOS's environ.sh); the ELF is copied
# to the repo root, beside pc/, which it reads as /pc through dcload.
dc:
	@. /opt/toolchains/dc/kos/environ.sh && $(MAKE) --no-print-directory PLATFORM=dc

MoonEngine.elf: $(DC_ELF)
	$(Q)cp $< $@
	@echo "  ELF    $@"

$(DC_ELF): $(DC_OBJ)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $@ $^ $(LDLIBS)

# sh-elf GCC dies in reload (gen_reg_rtx) on this file at -O2
$(OBJ)/src/core/physics/ai_decision.o: CFLAGS := -std=gnu11 -O1 -DNDEBUG -fno-lto -MMD -MP

$(OBJ)/%.o: %.s
	$(call say,AS,$<)
	@mkdir -p $(@D)
	$(Q)$(CC) -c $< -o $@

$(EXE): $(ALL_OBJ) $(EXTRA_OBJ)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $@ $^ $(LDLIBS)

# libpvr is the hot path of the preview: optimised even in DEBUG builds.
$(OBJ)/$(GPU_PVR)/%.cpp.o: $(GPU_PVR)/%.cpp
	$(call say,CXX,$<)
	@mkdir -p $(@D)
	$(Q)$(CXX) -O2 -std=c++17 -w -MMD -MP -I$(GPU_PVR) -c $< -o $@

$(OBJ)/$(GPU_PVR)/%.c.o: $(GPU_PVR)/%.c
	$(call say,CC,$<)
	@mkdir -p $(@D)
	$(Q)$(CC) -O2 -w -MMD -MP $(GPU_PVR_INC) $(SDL_CFLAGS) -c $< -o $@

# gpu_pvr smoke test: a triangle and a textured quad to build/<platform>/pvrtest.ppm
pvrtest: $(BUILD)/pvrtest
	$(BUILD)/pvrtest $(BUILD)/pvrtest.ppm

$(BUILD)/pvrtest: $(GPU_PVR)/test/pvrtest.c $(GPU_PVR_OBJ)
	$(call say,LINK,$@)
	$(Q)$(CC) -O2 $(GPU_PVR_INC) $(SDL_CFLAGS) -o $@ $^ $(SDL_LIBS) -lstdc++ -lm -pthread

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

# make assets: the disc image (disc/, never modified) unpacked into pc/
# (git-ignored): pc/vol, pc/movies, pc/root. The game runs from that folder;
# later conversion steps write there too.
PC ?= pc
EXTRACT := $(BUILD)/gt4_extract
$(EXTRACT): $(OBJ)/tools/assets/gt4_extract.o $(BENCH_LIB)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $@ $< $(BENCH_LIB) -lm -pthread

assets: $(PC)/.extracted
$(PC)/.extracted: $(EXTRACT)
	$(if $(DISC),,$(error no disc image: put the .iso in disc/ or pass DISC=<iso>))
	$(EXTRACT) "$(DISC)" $(PC)
	@touch $@

# Courses converted for the Dreamcast renderer: pc/dc/crs/<course>.dcm
# (strips, groups, twiddled textures; src/platform/dc/dcm.h).
DC_COURSES ?= tsukuba
DC_TEX_MAX ?= 128
DC_TEX_CAR ?= 64
DCMESH := $(BUILD)/gt4_dcmesh
$(DCMESH): $(OBJ)/tools/assets/gt4_dcmesh.o $(OBJ)/src/platform/sdl/car_model.o $(BENCH_LIB)
	$(call say,LINK,$@)
	$(Q)$(CC) $(OPT) -o $@ $(filter %.o,$^) $(BENCH_LIB) -lm -pthread
assets: $(DC_COURSES:%=$(PC)/dc/crs/%.dcm) $(PC)/dc/car/.field
# the default field's cars (src/core/race_default_field.h, the PC game's
# --race-course field and the Dreamcast race): pc/dc/car/<label>.dcm
$(PC)/dc/car/.field: $(DCMESH) $(PC)/.extracted src/core/race_default_field.h
	@mkdir -p $(@D)
	$(DCMESH) $(PC) --car field $(@D) $(DC_TEX_CAR)
	@touch $@
$(PC)/dc/crs/%.dcm: $(DCMESH) $(PC)/.extracted
	@mkdir -p $(@D)
	$(DCMESH) $(PC) $* $@ $(DC_TEX_MAX)

# The extracted folder when there is one, else the disc image.
GAME_DATA = $(if $(wildcard $(PC)/.extracted),$(PC),$(DISC))
run: $(EXE)
	$(EXE) "$(GAME_DATA)"

bench: $(BENCH)
	$(BENCH) "$(DISC)" tsukuba 6 3000 5

clean:
	rm -rf $(BUILD)

-include $(ALL_OBJ:.o=.d) $(DC_OBJ:.o=.d)
