// Copyright 2026 ULang++ Programming Language
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "codegen/x86/codegen.h"
#include <string>

namespace ulang::link::elf32 {

bool linkELF32(const codegen::x86::CompiledArtifact32& art, const std::string& outputPath);

} // namespace ulang::link::elf32
