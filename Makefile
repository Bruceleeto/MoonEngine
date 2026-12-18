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
#   DISC=<iso>         disc image for `make run` (default: the .iso in disc/)
#   V=1                show full command lines
#
# Needs: a C compiler, Python 3 with pycparser 3.0 (apt: python3-pycparser),
# SDL2, libcurl and OpenGL development files.
#

PLATFORM ?= linux
DEBUG    ?= 0
DEV      ?= 1
MOVIES   ?= 0
VERSION  := 0.5.2

ifeq ($(PLATFORM),dc)
  $(error PLATFORM=dc: the Dreamcast build does not exist yet)
endif
ifneq ($(PLATFORM),linux)
  $(error PLATFORM must be linux)
endif

CC      ?= cc
PYTHON  ?= python3
PKG     ?= pkg-config

BUILD := build/$(PLATFORM)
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

SDL_CFLAGS := $(shell $(PKG) --cflags sdl2)
SDL_LIBS   := $(shell $(PKG) --libs sdl2)
CURL_LIBS  := $(shell $(PKG) --libs libcurl)

CPPFLAGS := -DMOON_DEV_BUILD=$(DEV) -DMINIZ_STATIC_DEFINE -D_GNU_SOURCE \
  -I$(GEN) -Iinclude -Isrc/core -Isrc/core/physics -Isrc/platform/sdl -Isrc/app \
  -Ithird_party/ps2float -Ithird_party/miniz $(SDL_CFLAGS) \
  -include src/platform/common/msvc_compat.h
CFLAGS  := -std=gnu11 $(OPT) -MMD -MP
LDLIBS  := $(SDL_LIBS) $(CURL_LIBS) -lGL -lm -ldl -pthread

# PS2 float semantics: the rounding mode is set at run time, so the compiler
# must not fuse or fold across it. Applied to the files listed in STRICT.
STRICT_FLAGS := -ffp-contract=off -frounding-math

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

CORE_STRICT := \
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

PLATFORM_STRICT := src/platform/sdl/license_scene.c src/core/physics/fpu_env.c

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

# Physics: rewritten by tools/ps2_replay_float.py so every float operation
# follows the PS2's arithmetic (replays and demos depend on it). Two variants
# are linked: ps2 (the default) and legacy; logger.c gets the same treatment.
PHYSICS := curve mathf setup record garage runway lines init session laps \
  course_objects license_session engine car aero tyre drivetrain wheels clutch \
  gearbox body suspension chassis view surface ground collision walls driver ai \
  slip wear race misc step steer aids race_run ai_decision ai_race_craft ai_pace
PHYSICS_SRC := $(PHYSICS:%=src/core/physics/%.c)
PHYSICS_HDR := $(wildcard src/core/physics/*.h)
PHYS_PS2    := $(PHYSICS:%=$(GEN)/physics_math/ps2/%.c)
PHYS_LEGACY := $(PHYSICS:%=$(GEN)/physics_math/legacy/%.c)
PHYS_LOGGER := $(GEN)/physics_math/logger/logger.c
REPLAY_FLOAT := $(PYTHON) tools/ps2_replay_float.py --compiler $(CC) --root .

# Embedded data.
GEN_HDR := $(GEN)/launcher_release.h
GEN_SRC := $(GEN)/moon_logo.c $(GEN)/fsr_source.c $(GEN)/wall_media_embedded.c

# ---- objects -----------------------------------------------------------------

PLAIN_SRC  := $(APP) $(CORE) $(PLATFORM_SRC) $(MINIZ) $(GEN_SRC)
STRICT_SRC := $(CORE_STRICT) $(PLATFORM_STRICT) $(PHYS_PS2) $(PHYS_LEGACY) $(PHYS_LOGGER)

obj = $(patsubst %.c,$(OBJ)/%.o,$(1))
PLAIN_OBJ  := $(call obj,$(PLAIN_SRC))
STRICT_OBJ := $(call obj,$(STRICT_SRC))
ALL_OBJ    := $(PLAIN_OBJ) $(STRICT_OBJ)

$(STRICT_OBJ): CFLAGS += $(STRICT_FLAGS)

# ---- rules -------------------------------------------------------------------

.PHONY: all run clean
all: $(EXE)

$(EXE): $(ALL_OBJ)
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

# One generator run writes a whole variant; a stamp stands for its outputs.
$(GEN)/physics_math/%.stamp: $(PHYSICS_SRC) $(PHYSICS_HDR) tools/ps2_replay_float.py
	$(call say,PS2FP,$*)
	$(Q)$(REPLAY_FLOAT) $(if $(filter legacy,$*),--legacy) --out $(GEN)/physics_math/$* \
	  --generated-dir $(GEN) $(PHYSICS_SRC)
	@touch $@

$(GEN)/physics_math/logger.stamp: src/core/logger.c src/core/logger.h $(PHYSICS_HDR) tools/ps2_replay_float.py
	$(call say,PS2FP,logger)
	$(Q)$(REPLAY_FLOAT) --out $(GEN)/physics_math/logger --generated-dir $(GEN) src/core/logger.c
	@touch $@

$(PHYS_PS2): $(GEN)/physics_math/ps2.stamp ;
$(PHYS_LEGACY): $(GEN)/physics_math/legacy.stamp ;
$(PHYS_LOGGER): $(GEN)/physics_math/logger.stamp ;

DISC ?= $(shell ls disc/*.iso 2>/dev/null | head -n 1)
run: $(EXE)
	$(EXE) "$(DISC)"

clean:
	rm -rf $(BUILD)

-include $(ALL_OBJ:.o=.d)
