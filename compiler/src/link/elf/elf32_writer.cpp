// Copyright 2026 ULang++ Programming Language
// SPDX-License-Identifier: Apache-2.0

#include "link/elf/elf32_writer.h"
#include <cstring>
#include <fstream>
#include <vector>

namespace ulang::link::elf32 {
namespace {

inline void put16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v)); b.push_back(static_cast<uint8_t>(v >> 8));
}
inline void put32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (i * 8)));
}

} // namespace

bool linkELF32(const codegen::x86::CompiledArtifact32& art, const std::string& outputPath) {
    constexpr uint32_t kElfBase = 0x08048000;
    constexpr uint32_t kTextOff = 0x1000;
    constexpr uint32_t kDataOff = 0x2000;
    constexpr uint32_t kTextVa = kElfBase + kTextOff;   // 0x08049000
    constexpr uint32_t kDataVa = kElfBase + kDataOff;   // 0x0804A000

    std::vector<uint8_t> text;
    // _start: call main, then exit(0) via int 0x80.
    uint32_t mainRva = art.entryOffset;
    auto itMain = art.functionRVAs.find("main");
    if (itMain != art.functionRVAs.end()) mainRva = itMain->second;
    else {
        auto itK = art.functionRVAs.find("kernel_main");
        if (itK != art.functionRVAs.end()) mainRva = itK->second;
    }
    text.push_back(0xE8);
    size_t startCallPatch = text.size();
    put32(text, 0); // patched after helpers are emitted
    text.insert(text.end(), {0x31, 0xC0, 0x31, 0xDB, 0xCD, 0x80});

    auto helper = [&](std::initializer_list<uint8_t> bytes) {
        while (text.size() % 16 != 0) text.push_back(0x90);
        uint32_t off = static_cast<uint32_t>(text.size());
        text.insert(text.end(), bytes);
        return off;
    };

    // ulang_print: eax = literal offset -> resolve, write(1, ptr, len).
    uint32_t printOff = helper({});
    {
        text.insert(text.end(), {0x8B, 0x44, 0x24, 0x04});       // mov eax,[esp+4]
        text.insert(text.end(), {0x3D, 0x00, 0x00, 0x00, 0x10}); // cmp eax,0x10000000
        text.insert(text.end(), {0x73, 0x05});                    // jae .Lready
        text.insert(text.end(), {0x05}); put32(text, kDataVa + 4); // add eax, rodata base
        text.insert(text.end(), {0x89, 0xC2});                    // mov edx,eax
        text.insert(text.end(), {0x8B, 0x0A});                    // mov ecx,[edx] (len)
        text.insert(text.end(), {0x83, 0xC2, 0x04});              // add edx,4 (data)
        text.insert(text.end(), {0xBB, 0x01, 0x00, 0x00, 0x00});  // mov ebx,1 (stdout)
        text.insert(text.end(), {0xB8, 0x04, 0x00, 0x00, 0x00});  // mov eax,4 (write)
        text.insert(text.end(), {0xCD, 0x80, 0xC3});              // int 0x80; ret
    }

    uint32_t printlnOff = helper({});
    {
        size_t start = text.size();
        text.insert(text.end(), {0xE8}); put32(text, printOff - (text.size() + 4));
        // write newline: use a byte in rodata prefix (offset 0 = '\n').
        text.insert(text.end(), {0xBA}); put32(text, kDataVa);     // edx = newline byte addr
        text.insert(text.end(), {0xB9, 0x01, 0x00, 0x00, 0x00});  // ecx = 1
        text.insert(text.end(), {0xBB, 0x01, 0x00, 0x00, 0x00});  // ebx = 1
        text.insert(text.end(), {0xB8, 0x04, 0x00, 0x00, 0x00});  // eax = 4
        text.insert(text.end(), {0xCD, 0x80, 0xC3});
        (void)start;
    }

    // ulang_alloc: bump allocator using the hidden heap slot.
    uint32_t allocOff = helper({});
    {
        text.insert(text.end(), {0x8B, 0x44, 0x24, 0x04});       // eax = size
        text.insert(text.end(), {0x83, 0xC0, 0x0F});
        text.insert(text.end(), {0x83, 0xE0, 0xF0});
        text.insert(text.end(), {0xA1}); put32(text, kDataVa + 8 * (art.globals.size() - 2));
        text.insert(text.end(), {0x89, 0xC2});                    // edx = heap ptr
        text.insert(text.end(), {0x01, 0xC2});                    // edx += size
        text.insert(text.end(), {0xA3}); put32(text, kDataVa + 8 * (art.globals.size() - 2));
        text.insert(text.end(), {0x89, 0xD0});                    // eax = old heap
        text.insert(text.end(), {0xC3});
    }
    uint32_t freeOff = helper({0xC3});

    uint32_t strPtrOff = helper({});
    {
        text.insert(text.end(), {0x8B, 0x44, 0x24, 0x04});
        text.insert(text.end(), {0x3D, 0x00, 0x00, 0x00, 0x10});
        text.insert(text.end(), {0x73, 0x05});
        text.insert(text.end(), {0x05}); put32(text, kDataVa + 4);
        text.insert(text.end(), {0xC3});
    }
    uint32_t stubOff = helper({0x31, 0xC0, 0xC3});

    // User code.
    uint32_t userStart = static_cast<uint32_t>(text.size());
    uint32_t startRel = (userStart + mainRva) - 5;
    std::memcpy(&text[startCallPatch], &startRel, 4);
    std::vector<uint8_t> code = art.code;
    for (const auto& fix : art.callFixups) {
        uint32_t target = 0;
        if (fix.funcName == "ulang_print") target = printOff;
        else if (fix.funcName == "ulang_println") target = printlnOff;
        else if (fix.funcName == "ulang_alloc") target = allocOff;
        else if (fix.funcName == "ulang_free") target = freeOff;
        else if (fix.funcName == "ulang_str_ptr") target = strPtrOff;
        else target = stubOff;
        uint32_t rel = target - (userStart + fix.insEnd);
        std::memcpy(&code[fix.patchOffset], &rel, 4);
    }
    for (const auto& fix : art.dataFixups) {
        if (fix.globalIndex >= art.globals.size()) return false;
        uint32_t va = kDataVa + 8 * fix.globalIndex;
        std::memcpy(&code[fix.patchOffset], &va, 4);
    }
    text.insert(text.end(), code.begin(), code.end());

    // ELF32 header and program headers.
    std::vector<uint8_t> elf(0x1000, 0);
    auto set16 = [&](size_t at, uint16_t v) { std::memcpy(&elf[at], &v, 2); };
    auto set32 = [&](size_t at, uint32_t v) { std::memcpy(&elf[at], &v, 4); };
    elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    elf[4] = 1; elf[5] = 1; elf[6] = 1;
    set16(16, 2);        // ET_EXEC
    set16(18, 3);        // EM_386
    set32(20, 1);        // version
    set32(24, kTextVa);  // entry
    set32(28, 52);       // e_phoff
    set32(32, 0);        // e_shoff
    set32(36, 0);        // flags
    set16(40, 52);       // e_ehsize
    set16(42, 32);       // e_phentsize
    set16(44, 2);        // e_phnum
    set16(46, 40); set16(48, 0); set16(50, 0);

    size_t ph1 = 52;
    set32(ph1, 1); set32(ph1 + 4, kTextOff); set32(ph1 + 8, kTextVa);
    set32(ph1 + 12, kTextVa);
    set32(ph1 + 16, static_cast<uint32_t>(text.size()));
    set32(ph1 + 20, static_cast<uint32_t>(text.size()));
    set32(ph1 + 24, 5); set32(ph1 + 28, 0x1000);

    std::vector<uint8_t> data;
    data.insert(data.end(), {'\n', 0, 0, 0});
    data.insert(data.end(), art.readOnlyData.begin(), art.readOnlyData.end());
    for (const auto& g : art.globals) put32(data, static_cast<uint32_t>(g.initValue));

    size_t ph2 = ph1 + 32;
    set32(ph2, 1); set32(ph2 + 4, kDataOff); set32(ph2 + 8, kDataVa);
    set32(ph2 + 12, kDataVa);
    set32(ph2 + 16, static_cast<uint32_t>(data.size()));
    set32(ph2 + 20, static_cast<uint32_t>(data.size()) + 0x10000);
    set32(ph2 + 24, 6); set32(ph2 + 28, 0x1000);

    elf.resize(kTextOff);
    elf.insert(elf.end(), text.begin(), text.end());
    elf.resize(kDataOff);
    elf.insert(elf.end(), data.begin(), data.end());

    std::ofstream out(outputPath, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(elf.data()), elf.size());
    return out.good();
}

} // namespace ulang::link::elf32
