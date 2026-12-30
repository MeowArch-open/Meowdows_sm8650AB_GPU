#pragma once
#include <stdint.h>
#include "layout.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
// Offline user-mode compiler only. No opaque pointers or addresses in
// the diagnostic output. The binary alone is not a runnable pipeline.
struct ir3_compiler;
struct binary_info {
    uint32_t gen, stage, dwords, bytes, inputs, outputs;
    uint32_t constants, samplers, images, prefetch_samplers, prefetch_images;
};
// Only the compiling process owns these references. Nothing here is a
// kernel handle or an instruction stream accepted from an application.
struct ir3_shader_variant;
struct a750_stage {
    struct ir3_shader_variant *variant;
    struct binary_info info;
    const uint32_t *code;
    uint8_t components[32];
    uint32_t buffers;
};
struct varying_route {
    uint8_t location, reg, mask, offset;
};
struct a750_link {
    uint32_t count, components, position;
    struct varying_route routes[32];
};
struct ir3_compiler *open_a750(void);
void close_a750(struct ir3_compiler *);
bool compile_a750(struct ir3_compiler *, bool vertex, const uint32_t *, uint32_t,
                  struct a750_stage *);
bool layout_a750(const struct a750_stage *, struct a750_layout *);
void release_a750(struct a750_stage *);
bool link_a750(const struct a750_stage *, const struct a750_stage *, struct a750_link *);
#ifdef __cplusplus
}
#endif
