/* P: passive Switch CPU timing. Host builds do not evaluate diagnostic arguments. */
#ifndef MOON_SWITCH_PROFILE_H
#define MOON_SWITCH_PROFILE_H
#include <stdint.h>

/* Synchronous loading breadcrumbs: survive an abrupt GPU/process failure.
   Kept outside the per-frame profiler queue deliberately. */
#ifdef __SWITCH__
void swp_checkpoint(const char *stage);
#define SWP_CHECKPOINT(stage) swp_checkpoint(stage)
#else
#define SWP_CHECKPOINT(stage) ((void)0)
#endif

enum swp_stage {
    SWP_PHYSICS,
    SWP_SCENE,
    SWP_GL,
    SWP_SWAP,
    SWP_AUDIO_MIX,
    SWP_AUDIO_SYNTH,
    SWP_AUDIO_CONTROL,
    SWP_DISC,
    SWP_INFLATE,
    SWP_LOADING,
    SWP_LOGIC,
    SWP_IDLE,
    SWP_GPU_FENCE,
    SWP_GPU_ACQUIRE,
    SWP_GPU_COPY,
    SWP_GPU_DATE,
    /* the Dreamcast's (dc_prof.c) */
    SWP_RACE,
    SWP_AI,
    SWP_WALLS,
    SWP_GROUND,
    SWP_CHASSIS,
    SWP_HUD,
    SWP_COURSE,
    SWP_CARS,
    SWP_SHADOWS,
    SWP_TEXTURES,
    SWP_PROFILER,
    SWP_DRAW_XFORM, /* dc_render.c draw_set: vertices into camera space and onto the screen */
    SWP_DRAW_LIGHT, /* the same: a car's light and reflections */
    SWP_DRAW_SEND,  /* the same: headers and vertices to the TA */
    SWP_WAIT_SHINE_LAST, /* dc_render.c draw_picture: the last frame's drawing done */
    SWP_WAIT_SHINE,      /* the same: the road shine's picture drawn */
    SWP_WAIT_BEGIN,      /* dc_video.c: the frame's scene begun */
    SWP_RACE_DRAW,       /* race_game_draw, what nothing inside it marks */
    SWP_VIEW,            /* dc_race_view.c: the camera, what nothing inside it marks */
    SWP_TRACK_PICK,      /* dc_render_course: what of the track to draw */
    SWP_LISTS,           /* dc_render_lists, what nothing inside it marks */
    SWP_STAGE_COUNT
};

#if defined(__SWITCH__) || defined(MOON_SWITCH_PROFILE_TEST)
void swp_push(enum swp_stage stage);
void swp_pop(void);
void swp_frame(int width, int height);
void swp_context(const char *project, const char *page, const char *course, const char *car,
                 int driving);
void swp_load_begin(const char *name);
void swp_load_end(void);
void swp_ready(int ready);
void swp_asset_status(int ready);
#define SWP_PUSH(stage) swp_push(stage)
#define SWP_POP() swp_pop()
#define SWP_VOID(stage, expression)                                                                \
    do {                                                                                           \
        swp_push(stage);                                                                           \
        expression;                                                                                \
        swp_pop();                                                                                 \
    } while (0)
#ifdef __SWITCH__
/* GCC-only expression wrapper; preserves short-circuiting at the call site. */
#define SWP_VALUE(stage, expression)                                                               \
    ({                                                                                             \
        swp_push(stage);                                                                           \
        __auto_type swp_result = (expression);                                                     \
        swp_pop();                                                                                 \
        swp_result;                                                                                \
    })
#define SWP_ASSET_DRAW(expression)                                                                 \
    ({                                                                                             \
        __auto_type swp_result = (expression);                                                     \
        swp_asset_status(swp_result);                                                              \
        swp_result;                                                                                \
    })
#endif
#define SWP_CONTEXT(project, page, course, car, driving)                                           \
    swp_context(project, page, course, car, driving)
#define SWP_FRAME(w, h) swp_frame(w, h)
#define SWP_LOAD_BEGIN(name) swp_load_begin(name)
#define SWP_LOAD_END() swp_load_end()
#define SWP_READY(ready) swp_ready(ready)
#elif defined(MOON_DC)
/* the overlay's sections (src/platform/dc/dc_prof.h) */
void swp_push(enum swp_stage stage);
void swp_pop(void);
#define SWP_PUSH(stage) swp_push(stage)
#define SWP_POP() swp_pop()
#define SWP_VOID(stage, expression)                                                                \
    do {                                                                                           \
        swp_push(stage);                                                                           \
        expression;                                                                                \
        swp_pop();                                                                                 \
    } while (0)
#define SWP_VALUE(stage, expression)                                                               \
    ({                                                                                             \
        swp_push(stage);                                                                           \
        __auto_type swp_result = (expression);                                                     \
        swp_pop();                                                                                 \
        swp_result;                                                                                \
    })
#define SWP_CONTEXT(project, page, course, car, driving) ((void)0)
#define SWP_FRAME(w, h) ((void)0)
#define SWP_LOAD_BEGIN(name) swp_push(SWP_LOADING)
#define SWP_LOAD_END() swp_pop()
#define SWP_READY(ready) ((void)0)
#define SWP_ASSET_DRAW(expression) (expression)
#else
#define SWP_PUSH(stage) ((void)0)
#define SWP_POP() ((void)0)
#define SWP_VOID(stage, expression)                                                                \
    do {                                                                                           \
        expression;                                                                                \
    } while (0)
#define SWP_VALUE(stage, expression) (expression)
#define SWP_CONTEXT(project, page, course, car, driving) ((void)0)
#define SWP_FRAME(w, h) ((void)0)
#define SWP_LOAD_BEGIN(name) ((void)0)
#define SWP_LOAD_END() ((void)0)
#define SWP_READY(ready) ((void)0)
#define SWP_ASSET_DRAW(expression) (expression)
#endif
#endif
