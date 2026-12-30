#pragma once
#include "../frames.h"
namespace zorn::desktop {
// A pointer-free copy of the information the D3D11.0 DDI supplies.
// The raw token array is borrowed only during compile().
enum class Stage : U { Pixel = 0, Vertex = 1 };
constexpr U maxIO = 64, maxWords = 65536, maxBindings = 32;
struct Parameter {
    U system, reg, mask;
};
struct Signature {
    U count;
    Parameter entries[maxIO];
};
struct Source {
    Stage stage;
    U words;
    Signature inputs, outputs;
};
struct Usage {
    U constants, samplers, images[4];
};
// First occurrence per device, with no handles, addresses or pixel data.
struct Inspection {
    U kind, values[14];
};
struct Module {
    U id;
    Usage used;
};
inline bool validSignature(const Signature &s) {
    if (s.count > maxIO)
        return false;
    U registers[32]{};
    for (U i = 0; i < s.count; i++) {
        auto e = s.entries[i];
        if (e.reg >= 32 || e.mask == 0 || e.mask > 15 || (registers[e.reg] & e.mask))
            return false;
        registers[e.reg] |= e.mask;
    }
    return true;
}
inline bool validSource(const Source &s, const U *tokens) {
    if (!tokens || s.words < 3 || s.words > maxWords || tokens[1] != s.words || U(s.stage) > 1 ||
        (tokens[0] >> 16) != U(s.stage) || !validSignature(s.inputs) || !validSignature(s.outputs))
        return false;
    U version = tokens[0] & 65535;
    if (version != 0x40 && version != 0x41 && version != 0x50)
        return false;
    for (U pos = 2; pos < s.words;) {
        U op = tokens[pos] & 2047;
        U n = (tokens[pos] >> 24) & 127;
        if (op == 53) {
            if (s.words - pos < 2 || tokens[pos + 1] < 2)
                return false;
            n = tokens[pos + 1];
        }
        if (!n || n > s.words - pos)
            return false;
        pos += n;
    }
    return true;
}
// dcl_input[_ps] may specify minimum precision in a modifier token
// between OperandToken0 and the immediate register index. Decode the
// same position for the compiler and for vertex fetch. No relative
// addressing, source modifiers, reserved precision or chained extension.
inline bool inputRegister(const U *instruction, U n, U &slot, U &mask) {
    if (n < 3 || instruction[0] >> 31)
        return false;
    U operand = instruction[1], index = 2;
    if ((operand & ~0x800000f0u) != 0x101002)
        return false;
    if (operand >> 31) {
        if (n < 4)
            return false;
        U modifier = instruction[index++];
        U precision = (modifier >> 14) & 7;
        if ((modifier & ~0x1c000u) != 1 || precision == 3 || precision >= 6)
            return false;
    }
    U op = instruction[0] & 2047;
    bool system = op == 96 || op == 97 || op == 99 || op == 100;
    if (n != index + 1 + U(system))
        return false;
    slot = instruction[index];
    mask = (operand >> 4) & 15;
    return slot < 32 && mask;
}
// Register namespaces must not alias across stages, or across descriptor
// classes inside a stage. Sparse D3D slots remain sparse in the Vulkan set.
enum class Bind : U { Constant = 0, Sampler = 16, Image = 32 };
constexpr U binding(Stage stage, Bind type, U slot) {
    return (stage == Stage::Vertex ? 0 : 160) + U(type) + slot;
}
using FinishProgram = bool (*)(void *, const U *, U, const Usage &);
bool translate(const Source &, const U *, void *, FinishProgram);
} // namespace zorn::desktop
