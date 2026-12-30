#pragma once
#include "program.h"
namespace zorn::desktop {
// D3D10 has 128 logical SRVs per stage. Our IR3 path encodes 16 physical
// descriptors. Keep t0..15 pinned and pack sparse high registers into holes.
// This is shader-private UMD state. Neither PM4 nor compiler ABI changes.
struct ResourceSlots {
    unsigned char high[16];
    U logical(U encoded) const {
        return encoded < 16 && high[encoded] ? high[encoded] : encoded;
    }
    // Walk complete DXBC operands, never search for register-like bit
    // patterns in immediate data. SM4/5 typed SRVs have a single immediate
    // index. Dynamic temporary/constant indexing may use one nested operand.
    static bool operand(U *op, U end, U &i, const unsigned char (&encoded)[128],
                        bool nested = false, U *used = nullptr, U *samplers=nullptr, U *cb=nullptr) {
        if (i >= end)
            return false;
        U word = op[i++], type = (word >> 12) & 255, dims = (word >> 20) & 3;
        for (U ext = word; ext >> 31;) {
            if (i >= end)
                return false;
            ext = op[i++];
        }
        if(type==8 && cb){
            // CB register is immediate. Its element can be relative or
            // immediate+relative and may itself depend on another CB.
            if(dims!=2 || ((word>>22)&7) || i>=end || op[i]>=14)return false;
            *cb|=1u<<op[i];
        }
        if(type==6 && samplers){
            if(nested || dims!=1 || ((word>>22)&7) || i>=end || op[i]>=16)return false;
            *samplers|=1u<<op[i++];
            return true;
        }
        if (type == 7) { // D3D10_SB_OPERAND_TYPE_RESOURCE
            if (nested || dims != 1 || ((word >> 22) & 7) || i >= end ||
                op[i] >= 128 || !encoded[op[i]])
                return false;
            if(used) used[op[i]/32] |= 1u << (op[i]%32);
            else op[i] = U(encoded[op[i]]) - 1;
            ++i;
            return true;
        }
        if (type == 4 || type == 5) { // immediate32 or immediate64
            if (dims || ((word & 3) != 1 && (word & 3) != 2))
                return false;
            i += ((word & 3) == 1 ? 1 : 4) * (type == 4 ? 1 : 2);
            return i <= end;
        }
        for (U d = 0; d < dims; ++d) {
            const U rep = (word >> (22 + 3 * d)) & 7;
            if (rep > 4)
                return false;
            i += rep == 2 ? 0 : (rep == 0 || rep == 3 ? 1 : 2);
            if (i > end || (rep >= 2 && (nested || !operand(op, end, i, encoded, true, used, samplers, cb))))
                return false;
        }
        return true;
    }
    // SM4.x/5.0 effects sometimes declare an entire descriptor table even
    // when this material uses a small subset. Drop only dead, statically
    // indexed typed SRVs from the private stream. Preserve all custom data.
    bool prepare(U *words,U &count){
        if(!words || count<3 || count>maxWords || words[1]!=count)return false;
        U ver=words[0]&65535;
        if(ver!=0x40 && ver!=0x41 && ver!=0x50)return false;
        unsigned char identity[128]{};
        U declared=0,declaredSamplers=0,declaredCB=0;
        for(U at=2;at<count;){
            const U *p=words+at;
            U op=p[0]&2047;
            if(op==53 && count-at<2)return false;
            U n=op==53?p[1]:(p[0]>>24)&127;
            if(!n || n>count-at || (op==53 && n<2))return false;
            // SM5.0 typed Load/Gather/Sample/BufferInfo use the same
            // immediate resource operand. Do not prune interfaces, raw or
            // structured UAV code or depend on an unrecognized instruction.
            // SM5 arithmetic, attribute interpolation (eval*) and
            // conversions don't consume SRVs. Preserve their complete
            // tokens while compacting typed resource declarations.
            const bool arithmetic=ver==0x50 && ((op>=191 && op<=205) || (op>=210 && op<=217));
            if((op>(ver==0x50?142u:111u) && !arithmetic) || (op>=112 && op<=120))
                return pack(words,count);
            if(op==88){
                if(n!=4 || p[0]>>31 || (p[1]>>12)!=0x107 || p[2]>=128 || identity[p[2]])
                    return false;
                identity[p[2]]=static_cast<unsigned char>(p[2]+1);
                ++declared;
            }else if(op==89){
                if(n!=4 || p[0]>>31 || (p[1]>>12)!=0x208 || p[2]>=14 ||
                   (declaredCB&(1u<<p[2])))return pack(words,count);
                declaredCB|=1u<<p[2];
            }else if(op==90){
                if(n!=3 || p[0]>>31 || (p[1]>>12)!=0x106 || p[2]>=16 ||
                   (declaredSamplers&(1u<<p[2])))return false;
                declaredSamplers|=1u<<p[2];
            }
            at+=n;
        }
        if(!declared && !declaredSamplers && !declaredCB)return pack(words,count);
        U usedCB=0;
        // Only remove a declaration if *every* executable instruction
        // was understood. Unsupported operand encodings retain all CBs.
        U used[4]{},usedSamplers=0;
        if(!usage(words,count,identity,usedCB,used,usedSamplers)){
            // Unknown arithmetic encoding: retain every CB and fall back
            // to the typed texture/sampler walker with a fresh mask.
            usedCB=declaredCB;
            usedSamplers=0;
            for(auto &mask:used)mask=0;
            if(!walk(words,count,identity,used,&usedSamplers))return false;
        }
        if((usedSamplers&~declaredSamplers) || (usedCB&~declaredCB))return false;
        U keep=0;
        for(U i=0;i<128;i++)keep+=(used[i/32]>>(i%32))&1;
        if(keep>16)return false;
        if(keep==declared && usedSamplers==declaredSamplers && usedCB==declaredCB)return pack(words,count);
        U out=2;
        for(U at=2;at<count;){
            const U *p=words+at;
            U op=p[0]&2047,n=op==53?p[1]:(p[0]>>24)&127;
            // Unused sampler declarations must not turn into mandatory
            // hardware bindings. Preserve surviving sampler indices.
            if((op!=88 || ((used[p[2]/32]>>(p[2]%32))&1)) &&
               (op!=89 || (usedCB&(1u<<p[2]))) &&
               (op!=90 || (usedSamplers&(1u<<p[2]))))
                for(U i=0;i<n;i++)words[out++]=p[i];
            at+=n;
        }
        words[1]=count=out;
        return pack(words,count);
    }
    // Caller has validated instruction lengths and the SM4.x/5.0 set.
    static bool usage(U *words,U count,const unsigned char (&ids)[128],U &cb,
                      U (&images)[4],U &samplers){
        for(U at=2;at<count;){
            auto p=words+at;
            U op=p[0]&2047,n=op==53?p[1]:(p[0]>>24)&127;
            at+=n;
            if(op==53 || (op>=88 && op<=106))continue;
            if(op==107)return false;
            U i=1;
            while(p[i-1]>>31){if(i>=n)return false;++i;}
            while(i<n)if(!operand(p,n,i,ids,false,images,&samplers,&cb))return false;
        }
        return true;
    }
    // Only call on the validated, private DDI registration copy. Failure
    // discards the copy before registration. No application token is edited.
    bool pack(U *words, U count) {
        *this = {};
        U live[4]{};
        bool canonical = true;
        for (U at = 2; at < count;) {
            U *p = words + at;
            const U opcode = p[0] & 2047;
            if (opcode == 53 && count - at < 2)
                return false;
            const U n = opcode == 53 ? p[1] : (p[0] >> 24) & 127;
            if (!n || n > count - at || (opcode == 53 && n < 2))
                return false;
            if (opcode == 88) { // dcl_resource (typed buffer or texture)
                if (n != 4 || p[0] >> 31 || (p[1] >> 12) != 0x107 || p[2] >= 128) {
                    canonical = false;
                } else {
                    U &mask = live[p[2] / 32];
                    const U bit = 1u << (p[2] % 32);
                    canonical &= !(mask & bit);
                    mask |= bit;
                }
            }
            at += n;
        }
        if (!(live[0] >> 16 || live[1] || live[2] || live[3]))
            return true;
        if (!canonical)
            return false;
        // Store slot + 1 so zero means undeclared, even for physical t0.
        unsigned char encoded[128]{};
        U available = ~live[0] & 65535;
        for (U logical = 0; logical < 128; ++logical) {
            if (!(live[logical / 32] & (1u << (logical % 32))))
                continue;
            if (logical < 16) {
                encoded[logical] = static_cast<unsigned char>(logical + 1);
                continue;
            }
            if (!available)
                return false;
            U slot = U(__builtin_ctz(available));
            available &= available - 1;
            encoded[logical] = static_cast<unsigned char>(slot + 1);
            high[slot] = static_cast<unsigned char>(logical);
        }
        return walk(words,count,encoded,nullptr);
    }
    static bool walk(U *words,U count,const unsigned char (&encoded)[128],U *used,U *samplers=nullptr){
        for (U at = 2; at < count;) {
            U *p = words + at;
            const U opcode = p[0] & 2047;
            const U n = opcode == 53 ? p[1] : (p[0] >> 24) & 127;
            at += n;
            if (opcode == 88) {
                if(!used)p[2] = U(encoded[p[2]]) - 1;
                continue;
            }
            // Skip custom data, including immediate constant buffers, and
            // declarations. Unsupported resource classes never gain a slot.
            if (opcode == 53 || (opcode >= 89 && opcode <= 106))
                continue;
            // Only typed-resource instructions in SM4.x/5.0. Leave all
            // arithmetic, control flow, constants and their operands intact.
            if (opcode > 218 || opcode == 161 || opcode == 162 ||
                opcode == 165 || opcode == 167)
                return false;
            if (!(opcode == 45 || opcode == 46 || opcode == 61 ||
                  (opcode >= 69 && opcode <= 74) || (opcode >= 108 && opcode <= 111) ||
                  opcode == 121 || (opcode >= 126 && opcode <= 128)))
                continue;
            U i = 1;
            while (p[i - 1] >> 31) {
                if (i >= n)
                    return false;
                ++i;
            }
            while (i < n)
                if (!operand(p, n, i, encoded, false, used, samplers))
                    return false;
        }
        return true;
    }
};
} // namespace zorn::desktop
