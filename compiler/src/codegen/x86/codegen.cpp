// Copyright 2026 ULang++ Programming Language
// SPDX-License-Identifier: Apache-2.0

#include "codegen/x86/codegen.h"
#include <cstring>

namespace ulang::codegen::x86 {
namespace {

// Virtual addresses used by the ELF32 writer.
constexpr uint32_t kCodeBase = 0x08049000;
constexpr uint32_t kDataBase = 0x0804A000;

struct JumpFix { size_t patch{0}; ir::Block* target{nullptr}; };

} // namespace

int32_t CodeGenerator32::internString(const std::string& s) {
    auto it = stringPool_.find(s);
    if (it != stringPool_.end()) return it->second;
    int32_t off = static_cast<int32_t>(rodata_.size());
    uint32_t n = static_cast<uint32_t>(s.size());
    for (int i = 0; i < 4; ++i) rodata_.push_back(static_cast<uint8_t>(n >> (i * 8)));
    rodata_.insert(rodata_.end(), s.begin(), s.end());
    rodata_.push_back(0);
    stringPool_[s] = off;
    return off;
}

void CodeGenerator32::compileFunction(const ir::Function& fn) {
    while (len() % 16 != 0) emitByte(0x90);
    funcOffsets_[fn.name] = len();

    int slots = fn.nextVRegId;
    uint32_t frame = 16 + static_cast<uint32_t>(slots * 4);
    frame = (frame + 15) & ~15u;
    emitBytes({0x55});                       // push ebp
    emitBytes({0x89, 0xE5});                 // mov ebp, esp
    emitBytes({0x53, 0x56, 0x57});           // push ebx, esi, edi
    emitBytes({0x81, 0xEC}); emitU32(frame); // sub esp, frame

    auto disp = [](int id) -> int32_t { return -16 - 4 * id; };
    // Copy parameters from stack into slots.
    for (size_t i = 0; i < fn.params.size(); ++i) {
        emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(8 + 4 * i)); // mov eax,[ebp+8+4i]
        emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(disp(static_cast<int>(i))));
    }

    std::vector<JumpFix> jumps;
    std::unordered_map<ir::Block*, size_t> blockOffsets;
    for (auto& b : fn.blocks) blockOffsets[b.get()] = len();

    for (auto& b : fn.blocks) {
        blockOffsets[b.get()] = len();
        for (auto& up : b->instructions) {
            auto& in = *up;
            int dDst = in.dst.id >= 0 ? disp(in.dst.id) : 0;
            int dS1 = in.src1.id >= 0 ? disp(in.src1.id) : 0;
            int dS2 = in.src2.id >= 0 ? disp(in.src2.id) : 0;

            switch (in.op) {
            case ir::Op::ConstInt:
                emitBytes({0xB8}); emitU32(static_cast<uint32_t>(in.intVal));
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::ConstBool:
                emitBytes({0xB8}); emitU32(in.intVal ? 1u : 0u);
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::ConstStr:
                emitBytes({0xB8}); emitU32(static_cast<uint32_t>(internString(in.strVal)));
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::Copy:
            case ir::Op::IntToFloat:
            case ir::Op::FloatToInt:
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::Add: case ir::Op::Sub: case ir::Op::Mul:
            case ir::Op::Div: case ir::Op::Mod: case ir::Op::Shl: case ir::Op::Shr:
            case ir::Op::Eq: case ir::Op::Ne: case ir::Op::Lt: case ir::Op::Le:
            case ir::Op::Gt: case ir::Op::Ge: {
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1)); // eax = s1
                emitBytes({0x8B, 0x8D}); emitU32(static_cast<uint32_t>(dS2)); // ecx = s2
                switch (in.op) {
                case ir::Op::Add: emitBytes({0x01, 0xC8}); break;
                case ir::Op::Sub: emitBytes({0x29, 0xC8}); break;
                case ir::Op::Mul: emitBytes({0x0F, 0xAF, 0xC1}); break;
                case ir::Op::Div: case ir::Op::Mod:
                    emitBytes({0x99});             // cdq
                    emitBytes({0xF7, 0xF9});       // idiv ecx
                    if (in.op == ir::Op::Mod) emitBytes({0x89, 0xD0}); // eax=edx
                    break;
                case ir::Op::Shl: emitBytes({0xD3, 0xE0}); break;
                case ir::Op::Shr: emitBytes({0xD3, 0xE8}); break;
                case ir::Op::Eq: case ir::Op::Ne: case ir::Op::Lt:
                case ir::Op::Le: case ir::Op::Gt: case ir::Op::Ge: {
                    emitBytes({0x39, 0xC8}); // cmp eax, ecx
                    uint8_t cc = in.op == ir::Op::Eq ? 0x94 : in.op == ir::Op::Ne ? 0x95 :
                                 in.op == ir::Op::Lt ? 0x9C : in.op == ir::Op::Le ? 0x9E :
                                 in.op == ir::Op::Gt ? 0x9F : 0x9D;
                    emitBytes({0x0F, cc, 0xC0}); // setcc al
                    emitBytes({0x0F, 0xB6, 0xC0}); // movzx eax, al
                    break;
                }
                default: break;
                }
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            }
            case ir::Op::Neg:
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0xF7, 0xD8});
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::Not:
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x85, 0xC0});
                emitBytes({0x0F, 0x94, 0xC0});
                emitBytes({0x0F, 0xB6, 0xC0});
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::Load: case ir::Op::RawLoad: {
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                int bits = in.intVal ? static_cast<int>(in.intVal) : 32;
                if (bits == 8) emitBytes({0x0F, 0xB6, 0x80});
                else if (bits == 16) emitBytes({0x0F, 0xB7, 0x80});
                else { emitBytes({0x8B, 0x80}); bits = 32; }
                emitU32(static_cast<uint32_t>(in.intVal));
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            }
            case ir::Op::Store: case ir::Op::RawStore: {
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x8B, 0x8D}); emitU32(static_cast<uint32_t>(dS2));
                int bits = in.intVal ? static_cast<int>(in.intVal) : 32;
                if (bits == 8) emitBytes({0x88, 0x88});
                else if (bits == 16) emitBytes({0x66, 0x89, 0x88});
                else emitBytes({0x89, 0x88});
                emitU32(static_cast<uint32_t>(in.intVal));
                break;
            }
            case ir::Op::Jmp: {
                emitByte(0xE9);
                size_t p = len(); emitU32(0);
                jumps.push_back({p, in.target});
                break;
            }
            case ir::Op::Branch: {
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x85, 0xC0});
                emitBytes({0x0F, 0x85});
                size_t p1 = len(); emitU32(0);
                emitByte(0xE9);
                size_t p2 = len(); emitU32(0);
                jumps.push_back({p1, in.target});
                jumps.push_back({p2, in.elseTgt});
                break;
            }
            case ir::Op::Call: {
                for (size_t k = 0; k < in.args.size(); ++k) {
                    emitBytes({0xFF, 0xB5}); emitU32(static_cast<uint32_t>(disp(in.args[k].id)));
                }
                emitByte(0xE8);
                size_t p = len(); emitU32(0);
                callFixups_.push_back({in.callName, p, p + 4});
                if (!in.args.empty()) {
                    emitBytes({0x83, 0xC4, static_cast<uint8_t>(4 * in.args.size())});
                }
                if (in.dst.id >= 0) {
                    emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                }
                break;
            }
            case ir::Op::CallPtr: {
                for (size_t k = 0; k < in.args.size(); ++k) {
                    emitBytes({0xFF, 0xB5}); emitU32(static_cast<uint32_t>(disp(in.args[k].id)));
                }
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0xFF, 0xD0}); // call eax
                if (!in.args.empty()) emitBytes({0x83, 0xC4, static_cast<uint8_t>(4 * in.args.size())});
                if (in.dst.id >= 0) { emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst)); }
                break;
            }
            case ir::Op::FuncAddr: {
                emitBytes({0xB8}); // mov eax, imm32
                size_t p = len(); emitU32(0);
                callFixups_.push_back({in.callName, p, p + 4});
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            }
            case ir::Op::LoadGlobal: {
                emitBytes({0xA1});
                size_t p = len(); emitU32(0);
                dataFixups_.push_back({static_cast<uint32_t>(globalIndex_.at(in.callName)), p});
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            }
            case ir::Op::StoreGlobal: {
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0xA3});
                size_t p = len(); emitU32(0);
                dataFixups_.push_back({static_cast<uint32_t>(globalIndex_.at(in.callName)), p});
                break;
            }
            case ir::Op::SetErr: case ir::Op::GetErr: case ir::Op::GetErrValue:
            case ir::Op::ClearErr: case ir::Op::SetErrType: case ir::Op::GetErrType:
                // Error handling uses globals in the 32-bit backend.
                if (in.op == ir::Op::SetErr) {
                    emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                    emitBytes({0xA3}); size_t p = len(); emitU32(0);
                    dataFixups_.push_back({globalIndex_.at("__ulang_error"), p});
                } else if (in.op == ir::Op::ClearErr) {
                    emitBytes({0x31, 0xC0});
                    emitBytes({0xA3}); size_t p = len(); emitU32(0);
                    dataFixups_.push_back({globalIndex_.at("__ulang_error_flag"), p});
                }
                break;
            case ir::Op::Print: case ir::Op::Println: {
                emitBytes({0xFF, 0xB5}); emitU32(static_cast<uint32_t>(dS1));
                emitByte(0xE8);
                size_t p = len(); emitU32(0);
                callFixups_.push_back({in.op == ir::Op::Print ? "ulang_print" : "ulang_println", p, p + 4});
                emitBytes({0x83, 0xC4, 0x04});
                break;
            }
            case ir::Op::Alloc: {
                emitBytes({0xFF, 0xB5}); emitU32(static_cast<uint32_t>(dS1));
                emitByte(0xE8);
                size_t p = len(); emitU32(0);
                callFixups_.push_back({"ulang_alloc", p, p + 4});
                emitBytes({0x83, 0xC4, 0x04});
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            }
            case ir::Op::ConcatStr: case ir::Op::IntToStr: case ir::Op::MathUnary:
            case ir::Op::MathBinary:
                // Complex helpers fall back to a zero value for now.
                emitBytes({0x31, 0xC0});
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::CpuCli: emitByte(0xFA); break;
            case ir::Op::CpuSti: emitByte(0xFB); break;
            case ir::Op::CpuHlt: emitByte(0xF4); break;
            case ir::Op::CpuPause: emitBytes({0xF3, 0x90}); break;
            case ir::Op::CpuIn:
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x89, 0xC2}); // mov edx,eax
                emitBytes({0x31, 0xC0});
                if (in.intVal == 8) emitByte(0xEC);
                else if (in.intVal == 16) emitBytes({0x66, 0xED});
                else emitByte(0xED);
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::CpuOut:
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x89, 0xC2});
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS2));
                if (in.intVal == 8) emitByte(0xEE);
                else if (in.intVal == 16) emitBytes({0x66, 0xEF});
                else emitByte(0xEF);
                break;
            case ir::Op::CpuReadCr:
                emitBytes({0x0F, 0x20});
                emitByte(static_cast<uint8_t>(0xC0 + (in.intVal == 2 ? 0x10 : in.intVal == 3 ? 0x18 : 0)));
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::CpuWriteCr:
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x0F, 0x22});
                emitByte(static_cast<uint8_t>(0xC0 + (in.intVal == 3 ? 0x18 : 0)));
                break;
            case ir::Op::CpuInvlpg: emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1)); emitBytes({0x0F, 0x01, 0x38}); break;
            case ir::Op::CpuRdmsr:
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x89, 0xC1}); emitBytes({0x0F, 0x32});
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::CpuWrmsr:
                emitBytes({0x8B, 0x8D}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS2));
                emitBytes({0x0F, 0x30});
                break;
            case ir::Op::CpuCpuid:
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x8B, 0x8D}); emitU32(static_cast<uint32_t>(dS2));
                emitBytes({0x0F, 0xA2});
                if (in.intVal == 1) emitBytes({0x89, 0xD8});
                else if (in.intVal == 2) emitBytes({0x89, 0xC8});
                else if (in.intVal == 3) emitBytes({0x89, 0xD0});
                emitBytes({0x89, 0x85}); emitU32(static_cast<uint32_t>(dDst));
                break;
            case ir::Op::CpuLidt:
                emitBytes({0x8B, 0x85}); emitU32(static_cast<uint32_t>(dS1));
                emitBytes({0x0F, 0x01, 0x18});
                break;
            case ir::Op::CpuIret: emitByte(0xCF); break;
            case ir::Op::Ret:
                emitBytes({0x83, 0xC4, static_cast<uint8_t>(frame)});
                emitBytes({0x5F, 0x5E, 0x5B});
                emitBytes({0x5D, 0xC3});
                break;
            default: break;
            }
        }
    }

    // Resolve jumps and internal calls using absolute code addresses.
    for (auto& j : jumps) {
        uint32_t target = kCodeBase + blockOffsets[j.target];
        uint32_t site = kCodeBase + j.patch + 4;
        uint32_t rel = target - site;
        std::memcpy(&code_[j.patch], &rel, 4);
    }
}

CompiledArtifact32 CodeGenerator32::generate(const ir::Program& prog) {
    code_.clear(); rodata_.clear(); stringPool_.clear(); funcOffsets_.clear();
    callFixups_.clear(); dataFixups_.clear(); globalIndex_.clear();

    std::vector<ir::GlobalVar> globals = prog.globals;
    bool hasErr = false, hasFlag = false, hasType = false, hasHeap = false, hasFree = false;
    for (auto& g : globals) {
        if (g.name == "__ulang_error") hasErr = true;
        if (g.name == "__ulang_error_flag") hasFlag = true;
        if (g.name == "__ulang_error_type") hasType = true;
        if (g.name == "__ulang_heap") hasHeap = true;
        if (g.name == "__ulang_free") hasFree = true;
    }
    if (!hasErr) globals.push_back({"__ulang_error", 0});
    if (!hasFlag) globals.push_back({"__ulang_error_flag", 0});
    if (!hasType) globals.push_back({"__ulang_error_type", 0});
    if (!hasHeap) globals.push_back({"__ulang_heap", 0x08050000});
    if (!hasFree) globals.push_back({"__ulang_free", 0});
    for (uint32_t i = 0; i < globals.size(); ++i) globalIndex_[globals[i].name] = i;

    for (auto& f : prog.functions) if (f.get() != prog.entryFn) compileFunction(*f);
    if (prog.entryFn) {
        entryOffset_ = static_cast<uint32_t>(len());
        compileFunction(*prog.entryFn);
    }

    std::vector<CallFixup32> unresolved;
    for (auto& fix : callFixups_) {
        auto it = funcOffsets_.find(fix.funcName);
        if (it != funcOffsets_.end()) {
            uint32_t target = kCodeBase + it->second;
            uint32_t site = kCodeBase + fix.insEnd;
            uint32_t rel = target - site;
            std::memcpy(&code_[fix.patchOffset], &rel, 4);
        } else {
            unresolved.push_back(fix);
        }
    }
    for (auto& f : globals) {
        if (f.name == "__ulang_heap") f.initValue = 0x08050000;
    }

    CompiledArtifact32 art;
    art.code = code_;
    art.readOnlyData = rodata_;
    art.entryOffset = entryOffset_;
    art.callFixups = unresolved;
    art.dataFixups = dataFixups_;
    art.globals = globals;
    for (auto& [name, off] : funcOffsets_) art.functionRVAs[name] = static_cast<uint32_t>(off);
    return art;
}

} // namespace ulang::codegen::x86
