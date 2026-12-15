#ifndef MOON_VK_RENDER_H
#define MOON_VK_RENDER_H
#include <SDL.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int moon_vk_render_open(SDL_Window *window);
void moon_vk_render_close(void);
int moon_vk_render_active(void);
/* 1 when the device can read the colour attachment it is writing through
   rasterization-order attachment access (DATE framebuffer fetch). */
int moon_vk_framebuffer_fetch(void);
/* The scene target is about to be cleared: the next pass may discard its old contents. */
void moon_vk_scene_begin(int first);
void *moon_vk_render_proc(const char *name);
void moon_vk_render_size(SDL_Window *window, int *width, int *height);
void moon_vk_render_present(void);
/* The window changed size: rebuild the swapchain, keep the surface. */
void moon_vk_render_surface_dirty(void);
/* The window's surface is gone (Android background/picker): rebuild both. */
void moon_vk_render_surface_lost(void);
void moon_vk_render_drain(void);
int moon_vk_render_prepare_geometry(void);
/* Transition a sampled image to SHADER_READ_ONLY before a later draw binds it,
   so the wheel scratch's clear can join that draw's render pass. */
void moon_vk_prepare_sampled(unsigned id);
/* DATE texture barrier: bind the live colour target on a sampler unit (or
   -1 to release it). The draw splits the pass and transitions the target. */
void moon_vk_bind_target_sampler(int unit);
void moon_vk_render_low_latency(int enabled);
/* MOON_VK_PROFILE_PASSES: GPU time per pass since the last reset, to stderr. */
void moon_vk_render_pass_report(void);
void moon_vk_render_pass_reset(void);
void moon_vk_gpu_mark(const char *label);
/* MOON_PASS_TRACE only: tag the passes a car ends, so a per-car split is named. */
void moon_vk_car_index(int index);
typedef struct {
    uint64_t submissions, passes, draws, readbacks;
    uint64_t vertex_upload_bytes, uniform_upload_bytes, streamed_draws, resident_draws;
    uint64_t descriptor_updates, framebuffer_creations;
    uint64_t pipeline_binds, dynamic_sets, vertex_binds, pipeline_warmups;
    uint64_t cpu_prepare_ns, cpu_descriptors_ns, cpu_pipeline_ns, cpu_commands_ns;
    uint64_t frame_rotations, pipeline_cache_bytes;
    uint64_t gpu_ns, gpu_samples, fence_wait_ns, pipeline_ns, pipeline_creations;
    uint64_t pipeline_lookups, pipeline_misses, descriptor_builds;
    uint64_t barriers, update_buffer, queue_waits, mem_flushes;
    uint64_t last_submit_ns, last_present_ns;
    uint64_t draw_track, draw_car, draw_shadow, draw_ui, draw_other;
    uint64_t cpu_draw_frame_ns;
    uint64_t vk_bind_pipeline, vk_bind_descriptors, vk_bind_vertices, vk_set_viewport,
             vk_set_scissor, vk_draw, vk_barrier, vk_pipeline_barrier, vk_push_constants;
    uint64_t batch_draws;
    uint64_t program_draws[64];
    uint64_t program_source[64][5];
    /* R2 MOON_VK_STATS cumulative counters (never reset by MOON_VK_COUNTS). */
    uint64_t stat_frames, stat_fence_waits, stat_idle_waits, stat_idle_ns;
    uint64_t stat_bind_pipeline, stat_bind_descriptors, stat_bind_vertices, stat_set_viewport,
             stat_set_scissor, stat_cmd_draw;
    uint64_t stat_pipeline_barriers, stat_memory_barriers, stat_transitions;
    uint64_t stat_descriptor_writes, stat_descriptor_alloc, stat_alloc, stat_free, stat_maps;
    uint64_t stat_presents, stat_submit_ns, stat_present_ns;
    /* R4 per-pass GPU time (MOON_VK_STATS enables the pass timestamp pool). */
    uint64_t stat_gpu_present_ns, stat_gpu_sky_ns, stat_gpu_scene_ns, stat_gpu_sheen_ns;
    uint64_t stat_gpu_car_ns, stat_gpu_car_shadow_ns, stat_gpu_lamp_shadow_ns;
    uint64_t stat_gpu_hud_ns, stat_gpu_blit_ns, stat_gpu_reflect_ns, stat_gpu_post_ns;
    uint64_t stat_gpu_other_ns;
} moon_vk_render_stats;
moon_vk_render_stats moon_vk_render_statistics(void);
/* MOON_VK_STATS=1: one per-frame counter block at shutdown. */
void moon_vk_render_stats_report(void);
/* Zero the MOON_VK_STATS per-frame counters at bench start. */
void moon_vk_render_stats_reset(void);
#ifdef __cplusplus
}
#endif
#endif
