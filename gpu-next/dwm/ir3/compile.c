// Offline Windows user-mode compiler for validated, local shader fixtures.
// Bindful single descriptors only. The test program retains no GPU mappings.
#include "compile.h"
#include "compiler/spirv/nir_spirv.h"
#include "compiler/spirv/spirv_info.h"
#include "compiler/nir/nir_builder.h"
#include "ir3/ir3_shader.h"
#include "ir3/ir3_compiler.h"
#include "ir3/ir3_nir.h"
#include "common/freedreno_dev_info.h"

struct bindings {
    unsigned base, constants, samplers, images, buffers;
    bool failed;
};
static bool lower(nir_builder *b, nir_intrinsic_instr *intr, void *opaque) {
    struct bindings *bind = opaque;
    b->cursor = nir_before_instr(&intr->instr);
    switch (intr->intrinsic) {
    case nir_intrinsic_vulkan_resource_index: {
        unsigned slot = nir_intrinsic_binding(intr) - bind->base;
        if (slot >= 14 || nir_intrinsic_desc_set(intr) || intr->def.num_components != 2 ||
            !nir_src_is_const(intr->src[0]) || nir_src_as_uint(intr->src[0])) {
            bind->failed = true;
            return false;
        }
        bind->constants |= 1u << slot;
        nir_def_replace(&intr->def, nir_imm_ivec2(b, slot, 0));
        return true;
    }
    case nir_intrinsic_load_vulkan_descriptor:
        if (intr->def.num_components != 2 || intr->src[0].ssa->num_components != 2) {
            bind->failed = true;
            return false;
        }
        nir_def_replace(&intr->def, intr->src[0].ssa);
        return true;
    case nir_intrinsic_vulkan_resource_reindex:
        bind->failed = true;
        return false;
    default:
        return false;
    }
}
static bool resources(nir_shader *s, struct bindings *bind) {
    if (s->info.num_ssbos || s->info.num_images)
        return false;
    nir_foreach_variable_with_modes(v, s, nir_var_uniform) {
        unsigned slot = v->data.binding - bind->base;
        if (v->data.descriptor_set || glsl_type_is_array(v->type))
            return false;
        if (slot >= 16 && slot < 32 && glsl_type_is_sampler(v->type)) {
            v->data.binding = slot - 16;
            bind->samplers |= 1u << v->data.binding;
        } else if (slot >= 32 && slot < 48 && glsl_type_is_texture(v->type)) {
            v->data.binding = slot - 32;
            bind->images |= 1u << v->data.binding;
            if (glsl_get_sampler_dim(v->type) == GLSL_SAMPLER_DIM_BUF)
                bind->buffers |= 1u << v->data.binding;
        } else {
            return false;
        }
    }
    nir_lower_samplers(s);
    nir_lower_explicit_io(s, nir_var_mem_ubo, nir_address_format_32bit_index_offset);
    nir_shader_intrinsics_pass(s, lower, nir_metadata_control_flow, bind);
    s->info.num_ubos = util_last_bit(bind->constants);
    nir_opt_constant_folding(s);
    nir_opt_dce(s);
    return !bind->failed;
}

bool compile_a750(struct ir3_compiler *compiler, bool vertex, const uint32_t *words, uint32_t count,
                  struct a750_stage *out) {
    if (!compiler || !out || out->variant || !words || count < 5 || count > 65536 ||
        words[0] != 0x07230203)
        return false;
    mesa_shader_stage stage = vertex ? MESA_SHADER_VERTEX : MESA_SHADER_FRAGMENT;
    const struct spirv_capabilities caps = {.Shader = true, .Matrix = true, .SampledBuffer = true};
    const struct spirv_to_nir_options options = {
        .capabilities = &caps,
        .environment = NIR_SPIRV_VULKAN,
        .ubo_addr_format = nir_address_format_32bit_index_offset,
        .ssbo_addr_format = nir_address_format_32bit_index_offset,
        .phys_ssbo_addr_format = nir_address_format_64bit_global,
        .push_const_addr_format = nir_address_format_logical,
        .shared_addr_format = nir_address_format_32bit_offset,
        .global_addr_format = nir_address_format_64bit_global,
        .min_ubo_alignment = 64,
        .min_ssbo_alignment = 4,
    };
    nir_shader *s = spirv_to_nir(words, count, NULL, 0, stage, "main", &options,
                                 ir3_get_compiler_options(compiler));
    if (!s)
        return false;
    nir_lower_variable_initializers(s, nir_var_function_temp);
    nir_lower_returns(s);
    nir_inline_functions(s);
    nir_copy_prop(s);
    nir_opt_deref(s);
    nir_remove_non_entrypoints(s);
    nir_lower_variable_initializers(s, ~0);
    nir_split_var_copies(s);
    nir_split_per_member_structs(s);
    nir_remove_dead_variables(s, nir_var_shader_in | nir_var_shader_out | nir_var_system_value,
                              NULL);
    nir_lower_global_vars_to_local(s);
    nir_split_var_copies(s);
    nir_lower_var_copies(s);
    nir_lower_system_values(s);
    struct bindings bind = {.base = stage == MESA_SHADER_VERTEX ? 0 : 160};
    if (!resources(s, &bind)) {
        ralloc_free(s);
        return false;
    }
    uint8_t components[32] = {0};
    nir_foreach_variable_with_modes(var, s, vertex ? nir_var_shader_out : nir_var_shader_in) {
        int location = var->data.location - VARYING_SLOT_VAR0;
        if (location < 0)
            continue;
        if (location >= 32 || !glsl_type_is_vector_or_scalar(var->type) ||
            glsl_get_base_type(var->type) != GLSL_TYPE_FLOAT) {
            ralloc_free(s);
            return false;
        }
        unsigned mask = BITFIELD_MASK(glsl_get_vector_elements(var->type))
                        << var->data.location_frac;
        if ((mask & ~15u) || (mask & components[location])) {
            ralloc_free(s);
            return false;
        }
        components[location] |= mask;
    }
    // Load-after-store of an output is legal in DXBC. VPC outputs are write-only.
    ir3_nir_lower_io_vars_to_temporaries(s);
    nir_shader_gather_info(s, nir_shader_get_entrypoint(s));
    nir_assign_io_var_locations(s, nir_var_shader_in, &s->num_inputs, stage);
    nir_assign_io_var_locations(s, nir_var_shader_out, &s->num_outputs, stage);
    const struct ir3_shader_options ir = {
        .api_wavesize = IR3_SINGLE_OR_DOUBLE,
        .real_wavesize = IR3_SINGLE_OR_DOUBLE,
    };
    ir3_finalize_nir(compiler, &ir.nir_options, s);
    struct ir3_shader *shader = ir3_shader_from_nir(compiler, s, &ir, NULL);
    struct ir3_shader_key key = {0};
    bool created = false;
    struct ir3_shader_variant *v = ir3_shader_get_variant(shader, &key, false, false, &created);
    bool ok = v && v->bin && created && v->info.sizedwords && v->info.size;
    if (ok) {
        unsigned samplers = 0, images = 0;
        for (unsigned i = 0; i < v->num_sampler_prefetch; i++) {
            const struct ir3_sampler_prefetch *p = &v->sampler_prefetch[i];
            if (p->bindless || p->samp_id >= 16 || p->tex_id >= 16) {
                ir3_shader_destroy(shader);
                return false;
            }
            samplers |= 1u << p->samp_id;
            images |= 1u << p->tex_id;
        }
        const struct binary_info header = {compiler->gen,  stage,           v->info.sizedwords,
                                           v->info.size,   v->inputs_count, v->outputs_count,
                                           bind.constants, bind.samplers,   bind.images,
                                           samplers,       images};
        ok = !(samplers & ~bind.samplers) && !(images & ~bind.images) &&
             v->info.sizedwords <= v->info.size / 4;
        if (ok) {
            out->variant = v;
            out->code = v->bin;
            out->info = header;
            out->buffers = bind.buffers;
            memcpy(out->components, components, sizeof components);
            return true;
        }
    }
    ir3_shader_destroy(shader);
    return false;
}
void release_a750(struct a750_stage *stage) {
    if (stage && stage->variant) {
        ir3_shader_destroy(stage->variant->shader);
        *stage = (struct a750_stage){0};
    }
}
// Resolve the producer's physical output registers against the consumer's
// actual barycentric inputs. Restrict this probe to ordinary float varyings.
bool link_a750(const struct a750_stage *producer, const struct a750_stage *consumer,
               struct a750_link *out) {
    if (!producer || !consumer || !out)
        return false;
    struct ir3_shader_variant *vs = producer->variant, *fs = consumer->variant;
    if (!vs || !fs || vs->type != MESA_SHADER_VERTEX || fs->type != MESA_SHADER_FRAGMENT ||
        vs->compiler != fs->compiler)
        return false;
    int pos = ir3_find_output(vs, VARYING_SLOT_POS);
    if (pos < 0 || vs->outputs[pos].regid == regid(63, 0) || vs->outputs[pos].half)
        return false;
    unsigned count = 0;
    for (unsigned i = 0; i < fs->inputs_count; i++) {
        if (!fs->inputs[i].bary || !fs->inputs[i].compmask)
            continue;
        unsigned loc = fs->inputs[i].slot - VARYING_SLOT_VAR0;
        unsigned width = util_last_bit(fs->inputs[i].compmask);
        if (loc >= 32 || !consumer->components[loc] || count >= 32 || width > 4 ||
            fs->inputs[i].inloc + width > 128 || fs->inputs[i].inloc >= fs->total_in ||
            fs->inputs[i].half || (consumer->components[loc] & ~producer->components[loc]) ||
            (fs->inputs[i].compmask & ~producer->components[loc]))
            return false;
        int k = ir3_find_output(vs, fs->inputs[i].slot);
        if (k < 0 || vs->outputs[k].half || vs->outputs[k].regid == regid(63, 0))
            return false;
        count++;
    }
    struct ir3_shader_linkage link = {0};
    ir3_link_shaders(&link, vs, fs, true);
    if (count != link.cnt)
        return false;
    *out = (struct a750_link){
        .count = count, .components = link.max_loc, .position = vs->outputs[pos].regid};
    for (unsigned i = 0; i < count; i++)
        out->routes[i] =
            (struct varying_route){link.var[i].slot - VARYING_SLOT_VAR0, link.var[i].regid,
                                   link.var[i].compmask, link.var[i].loc};
    return true;
}
struct ir3_compiler *open_a750(void) {
    static const struct fd_dev_id id = {.chip_id = 0x43051401};
    const struct fd_dev_info *info = fd_dev_info_raw(&id);
    if (!info || info->chip != 7)
        return NULL;
    glsl_type_singleton_init_or_ref();
    const struct ir3_compiler_options opts = {
        .push_ubo_with_preamble = true,
        .disable_cache = true,
        .bindless_fb_read_descriptor = -1,
        .bindless_fb_read_slot = -1,
        .storage_16bit = info->a6xx.storage_16bit,
        .storage_8bit = info->a7xx.storage_8bit,
        .shared_push_consts = true,
    };
    struct ir3_compiler *compiler = ir3_compiler_create(NULL, &id, info, &opts);
    if (!compiler)
        glsl_type_singleton_decref();
    // With alias.rt an entire MRT can live in the preamble, leaving
    // r63.x as the fragment output. Our MRT path consumes a real color
    // register. Have IR3 materialize it for all shaders on this backend.
    if (compiler) {
        compiler->has_alias_rt = false;
        // Keep the atlas coordinates and the filtered result in the same
        // shader. A fragment may use only alpha, a nonzero varying offset,
        // or different texture and sampler slots. Avoid a separate initial
        // load via SP_PS_INITIAL_TEX_LOAD and implicit alias.tex operands.
        // IR3 still schedules hardware sam/isam with the original LOD,
        // masks, gradients and binding numbers.
        compiler->has_fs_tex_prefetch = false;
        compiler->has_alias_tex = false;
    }
    return compiler;
}
void close_a750(struct ir3_compiler *compiler) {
    if (compiler) {
        ir3_compiler_destroy(compiler);
        glsl_type_singleton_decref();
    }
}

bool layout_a750(const struct a750_stage *stage, struct a750_layout *out) {
    const struct ir3_shader_variant *v = stage ? stage->variant : NULL;
    if (!v || !out || v->num_sampler_prefetch > 4 || v->inputs_count > 34 ||
        (v->type != MESA_SHADER_VERTEX && v->type != MESA_SHADER_FRAGMENT))
        return false;
    const bool vs = v->type == MESA_SHADER_VERTEX;
    const unsigned invalid = regid(63, 0);
    const unsigned flags =
        (v->mergedregs ? A750_MERGED : 0) | (v->info.double_threadsize ? A750_DOUBLE : 0) |
        (v->early_preamble ? A750_EARLY : 0) | (v->need_pixlod ? A750_LOD : 0) |
        (v->has_kill ? A750_KILL : 0) | (v->prefetch_end_of_quad ? A750_QUAD_END : 0);
    *out = (struct a750_layout){
        .instructions = v->instrlen,
        .constants = v->constlen,
        .private_bytes = v->pvtmem_size,
        .immediate_words = v->imm_state.count,
        .full_regs = v->info.max_reg + 1,
        .half_regs = v->info.max_half_reg + 1,
        .branches = ir3_shader_branchstack_hw(v),
        .flags = flags | (stage->buffers << 16),
        .position = vs ? ir3_find_output_regid(v, VARYING_SLOT_POS) : invalid,
        .color = vs ? invalid : ir3_find_output_regid(v, FRAG_RESULT_DATA0),
        .vertex = ir3_find_sysval_regid(v, SYSTEM_VALUE_VERTEX_ID),
        .instance = ir3_find_sysval_regid(v, SYSTEM_VALUE_INSTANCE_ID),
        .coord = ir3_find_sysval_regid(v, SYSTEM_VALUE_FRAG_COORD),
        .face = ir3_find_sysval_regid(v, SYSTEM_VALUE_FRONT_FACE),
        .varyings = v->total_in,
        .clip = v->clip_mask,
        .cull = v->cull_mask,
        .bary = v->prefetch_bary_type,
        .prefetch_count = v->num_sampler_prefetch,
    };
    out->sysval_count = v->sysval_in;
    out->point_size = vs ? ir3_find_output_regid(v, VARYING_SLOT_PSIZ) : invalid;
    if (vs) {
        for (unsigned i = 0; i < 32; i++) {
            if (!stage->components[i])
                continue;
            int k = ir3_find_output(v, VARYING_SLOT_VAR0 + i);
            if (k < 0 || v->outputs[k].regid == invalid)
                continue;
            if (v->outputs[k].half)
                return false;
            out->interface_slots[i] = stage->components[i] | (v->outputs[k].regid << 8);
        }
    } else {
        for (unsigned i = 0; i < v->inputs_count; i++) {
            if (!v->inputs[i].bary || !v->inputs[i].compmask)
                continue;
            unsigned loc = v->inputs[i].slot - VARYING_SLOT_VAR0;
            if (loc >= 32 || v->inputs[i].half || out->interface_slots[loc] ||
                v->inputs[i].inloc >= v->total_in)
                return false;
            out->interface_slots[loc] =
                v->inputs[i].compmask | (v->inputs[i].inloc << 8) | (v->inputs[i].flat << 16);
        }
    }
    // D3D11 supplies SV_Target1 as the second factor source when a
    // dual-source blend is selected. Keep the export independent of the
    // draw state because the same PS can also run with ordinary blending.
    if (!vs) {
        unsigned secondary = ir3_find_output_regid(v, FRAG_RESULT_DATA1);
        if ((secondary & 255u) != invalid)
            out->color |= (secondary + 1u) << 16;
    }
    for (unsigned i = 0; i < 2; i++)
        out->clip_reg[i] = vs ? ir3_find_output_regid(v, VARYING_SLOT_CLIP_DIST0 + i) : invalid;
    for (unsigned i = 0; i < IJ_COUNT; i++)
        out->ij[i] = ir3_find_sysval_regid(v, SYSTEM_VALUE_BARYCENTRIC_PERSP_PIXEL + i);
    if (vs)
        for (unsigned i = 0; i < v->inputs_count; i++) {
            if (v->inputs[i].sysval || !v->inputs[i].compmask)
                continue;
            unsigned loc = v->inputs[i].slot - VERT_ATTRIB_GENERIC0;
            if (loc >= 32 || v->inputs[i].regid >= invalid || v->inputs[i].half ||
                v->inputs[i].compmask > 15 || out->fetch[loc])
                return false;
            out->attributes |= 1u << loc;
            out->fetch[loc] = v->inputs[i].compmask | (v->inputs[i].regid << 4);
        }
    for (unsigned i = 0; i < v->num_sampler_prefetch; i++) {
        const struct ir3_sampler_prefetch *p = &v->sampler_prefetch[i];
        if (p->bindless || p->src >= 128 || p->samp_id >= 8 || p->tex_id >= 8 || p->dst >= 64 ||
            !p->wrmask || p->wrmask > 15 || p->tex_opc != OPC_SAM)
            return false;
        out->prefetch[i] = p->src | (p->samp_id << 7) | (p->tex_id << 10) | (p->dst << 13) |
                           (p->wrmask << 19) | (p->half_precision << 23) | (1u << 26);
    }
    return out->instructions && out->full_regs <= 63 && out->half_regs <= 63 && out->branches <= 63;
}
