// Copyright 2026 ULang++ Programming Language
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "ir/ir.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ulang::codegen::x86 {

struct CallFixup32 {
    std::string funcName;
    size_t patchOffset{0};
    size_t insEnd{0};
};

struct DataFixup32 {
    uint32_t globalIndex{0};
    size_t patchOffset{0};
};

struct CompiledArtifact32 {
    std::vector<uint8_t> code;
    std::vector<uint8_t> readOnlyData;
    std::unordered_map<std::string, uint32_t> functionRVAs;
    uint32_t entryOffset{0};
    std::vector<CallFixup32> callFixups;
    std::vector<DataFixup32> dataFixups;
    std::vector<ir::GlobalVar> globals;
};

class CodeGenerator32 {
public:
    CompiledArtifact32 generate(const ir::Program& prog);

private:
    std::vector<uint8_t> code_;
    std::vector<uint8_t> rodata_;
    std::unordered_map<std::string, int32_t> stringPool_;
    std::unordered_map<std::string, size_t> funcOffsets_;
    std::vector<CallFixup32> callFixups_;
    std::vector<DataFixup32> dataFixups_;
    std::unordered_map<std::string, uint32_t> globalIndex_;
    uint32_t entryOffset_{0};

    int32_t internString(const std::string& s);
    void compileFunction(const ir::Function& fn);
    void emitByte(uint8_t b) { code_.push_back(b); }
    void emitBytes(std::initializer_list<uint8_t> xs) { code_.insert(code_.end(), xs); }
    void emitU32(uint32_t v) { for (int i = 0; i < 4; ++i) code_.push_back(static_cast<uint8_t>(v >> (i * 8))); }
    size_t len() const { return code_.size(); }
};

} // namespace ulang::codegen::x86
