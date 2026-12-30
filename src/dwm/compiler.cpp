#include "program.h"
#include <vkd3d_shader.h>
namespace zorn::desktop {
namespace {
struct Code {
    vkd3d_shader_code blob{};
    ~Code() {
        if (blob.code)
            vkd3d_shader_free_shader_code(&blob);
    }
};
struct Scan {
    vkd3d_shader_scan_descriptor_info info{};
    Scan() { info.type = VKD3D_SHADER_STRUCTURE_TYPE_SCAN_DESCRIPTOR_INFO; }
    ~Scan() { vkd3d_shader_free_scan_descriptor_info(&info); }
};
struct Name {
    const char *text;
    U type;
};
// Unlabelled DDI lanes have no component type. This path supports float
// varyings and explicit integer system inputs. No shader-name matching.
Name semantic(U system, Stage stage, bool output) {
    if (!system)
        return {stage == Stage::Pixel && output ? "SV_Target" : "TEXCOORD", 3};
    switch (system) {
    case 1:
        return {"SV_Position", 3};
    case 2:
        return {"SV_ClipDistance", 3};
    case 3:
        return {"SV_CullDistance", 3};
    case 6:
        return {"SV_VertexID", 1};
    case 7:
        return {"SV_PrimitiveID", 1};
    case 8:
        return {"SV_InstanceID", 1};
    case 9:
        return {"SV_IsFrontFace", 1};
    case 10:
        return {"SV_SampleIndex", 1};
    default:
        return {nullptr, 0};
    }
}
// D3D10 tokenized program format, dcl_input through dcl_input_ps_siv.
// The DDI signature may be a superset. Only declarations mark lanes live.
bool declared(const Source &s, const U *tokens, U (&active)[32]) {
    U supplied[32]{};
    for (U i = 0; i < s.inputs.count; i++)
        supplied[s.inputs.entries[i].reg] |= s.inputs.entries[i].mask;
    for (U pos = 2; pos < s.words;) {
        U op = tokens[pos] & 2047;
        U n = op == 53 ? tokens[pos + 1] : (tokens[pos] >> 24) & 127;
        if (op >= 95 && op <= 100) {
            U slot, mask;
            if (!inputRegister(tokens + pos, n, slot, mask) || (mask & ~supplied[slot]))
                return false;
            active[slot] |= mask;
        }
        pos += n;
    }
    return true;
}
struct Chunk {
    U buf[2 + maxIO * 12];
    bool make(Stage stage, bool output, const Signature &sig, const U *active,
              vkd3d_shader_dxbc_section_desc &desc) {
        buf[0] = sig.count;
        buf[1] = 8;
        U offset = 2 + sig.count * 6;
        for (U i = 0; i < sig.count; i++) {
            auto e = sig.entries[i];
            auto name = semantic(e.system, stage, output);
            if (!name.text)
                return false;
            U *p = buf + 2 + i * 6;
            p[0] = offset * 4;
            p[1] = 0;
            if (!e.system && output && stage == Stage::Pixel)
                p[1] = e.reg;
            else if (!e.system)
                p[1] = e.reg * 4 + U(__builtin_ctz(e.mask));
            else
                for (U j = 0; j < i; j++)
                    if (sig.entries[j].system == e.system)
                        p[1]++;
            p[2] = e.system;
            p[3] = name.type;
            p[4] = e.reg;
            p[5] = e.mask | ((output ? 15 ^ e.mask : (e.mask & active[e.reg])) << 8);
            U len = 0;
            while (name.text[len])
                len++;
            if (len >= 24)
                return false;
            __builtin_memcpy(buf + offset, name.text, len + 1);
            offset += (len + 4) / 4;
        }
        desc = {output ? 0x4e47534fu : 0x4e475349u, {buf, offset * 4}};
        return true;
    }
};
bool map(Stage stage, const vkd3d_shader_descriptor_info &r, vkd3d_shader_resource_binding &b,
         Usage &use) {
    if (r.register_space || r.count != 1)
        return false;
    U slot = r.register_index;
    Bind type;
    U *mask;
    switch (r.type) {
    case VKD3D_SHADER_DESCRIPTOR_TYPE_CBV:
        if (slot >= 14)
            return false;
        type = Bind::Constant;
        mask = &use.constants;
        break;
    case VKD3D_SHADER_DESCRIPTOR_TYPE_SAMPLER:
        if (slot >= 16)
            return false;
        type = Bind::Sampler;
        mask = &use.samplers;
        break;
    case VKD3D_SHADER_DESCRIPTOR_TYPE_SRV:
        if (slot >= 128 || (r.resource_type != VKD3D_SHADER_RESOURCE_TEXTURE_2D &&
                            r.resource_type != VKD3D_SHADER_RESOURCE_BUFFER))
            return false;
        type = Bind::Image;
        mask = &use.images[slot / 32];
        break;
    default:
        return false;
    }
    U bit = 1u << (slot % 32);
    if (*mask & bit)
        return false;
    *mask |= bit;
    b.type = r.type;
    b.register_index = slot;
    b.shader_visibility =
        stage == Stage::Vertex ? VKD3D_SHADER_VISIBILITY_VERTEX : VKD3D_SHADER_VISIBILITY_PIXEL;
    b.flags =
        type == Bind::Constant || (type == Bind::Image && r.resource_type == VKD3D_SHADER_RESOURCE_BUFFER)
            ? VKD3D_SHADER_BINDING_FLAG_BUFFER : VKD3D_SHADER_BINDING_FLAG_IMAGE;
    b.binding = {0, binding(stage, type, slot), 1};
    return true;
}
} // namespace
bool translate(const Source &s, const U *tokens, void *owner, FinishProgram finish) {
    if (!finish || !validSource(s, tokens))
        return false;
    U active[32]{};
    if (!declared(s, tokens, active))
        return false;
    Chunk in{}, out{};
    vkd3d_shader_dxbc_section_desc parts[3]{};
    if (!in.make(s.stage, false, s.inputs, active, parts[0]) ||
        !out.make(s.stage, true, s.outputs, nullptr, parts[1]))
        return false;
    parts[2] = {(tokens[0] & 65535) >= 0x50 ? 0x58454853u : 0x52444853u, {tokens, s.words * 4}};
    Code dxbc, spirv;
    if (vkd3d_shader_serialize_dxbc(3, parts, &dxbc.blob, nullptr) < 0)
        return false;
    Scan scan;
    vkd3d_shader_compile_info info{};
    info.type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
    info.source_type = VKD3D_SHADER_SOURCE_DXBC_TPF;
    info.target_type = VKD3D_SHADER_TARGET_SPIRV_BINARY;
    info.source = dxbc.blob;
    info.next = &scan.info;
    if (vkd3d_shader_scan(&info, nullptr) < 0 || scan.info.descriptor_count > maxBindings)
        return false;
    Usage use{};
    vkd3d_shader_resource_binding list[maxBindings]{};
    for (U i = 0; i < scan.info.descriptor_count; i++)
        if (!map(s.stage, scan.info.descriptors[i], list[i], use))
            return false;
    vkd3d_shader_interface_info iface{};
    iface.type = VKD3D_SHADER_STRUCTURE_TYPE_INTERFACE_INFO;
    iface.bindings = list;
    iface.binding_count = scan.info.descriptor_count;
    info.next = &iface;
    if (vkd3d_shader_compile(&info, &spirv.blob, nullptr) < 0 || !spirv.blob.code ||
        spirv.blob.size < 20 || spirv.blob.size > 16 * 1024 * 1024 || spirv.blob.size % 4)
        return false;
    return finish(owner, static_cast<const U *>(spirv.blob.code), U(spirv.blob.size / 4), use);
}
} // namespace zorn::desktop
#ifdef ZORN_HOST_COMPILER
#include <cstdio>
int main() {
    using namespace zorn;
    using namespace zorn::desktop;
    Source s{};
    static U tokens[maxWords];
    if (fread(&s, sizeof s, 1, stdin) != 1 || s.words > maxWords ||
        fread(tokens, 4, s.words, stdin) != s.words || fgetc(stdin) != EOF)
        return 1;
    return translate(s, tokens, nullptr,
                     [](void *, const U *words, U n, const Usage &u) {
                         return fwrite(&u, sizeof u, 1, stdout) == 1 &&
                                fwrite(words, 4, n, stdout) == n;
                     })
               ? 0
               : 2;
}
#endif
