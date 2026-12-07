// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      resolving `use` declarations to files and loading the unit graph
// not:       visibility/name resolution across units (the HIR builder), or codegen
// pass:      load
// concept:   units

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "config/build_config.hpp"
#include "config/target_info.hpp"
#include "diag/diagnostic_sink.hpp"
#include "source/directive.hpp"
#include "source/source_manager.hpp"
#include "syntax/ast/ast.hpp"

namespace muc {

class StringInterner;

struct UnitSource {
  std::filesystem::path path;
  std::string unit_name;
  std::vector<std::size_t> used_units;  // indices into LoadedUnits::units
  ast::Program program;
};

struct LoadedUnits {
  std::vector<UnitSource> units;  // dependencies first, entry last
  std::size_t entry_index = 0;
  std::size_t entry_token_count = 0;
  // The unit resolved as the implicit `std.string` prelude, when it loaded. Equal to
  // `entry_index` when the entry itself is the prelude; consumers use it to build prelude
  // bodies lazily.
  std::optional<std::size_t> prelude_index;
  bool ok = false;
};

// Library of a unit (S15.3.R07.1): the first dotted segment of root-based names; ad-hoc
// single-segment units share the entry directory's library (the empty name).
[[nodiscard]] std::string unit_library(std::string_view unit_name);

// Resolves `use a.b;` relative to the using file's directory, then the entry directory,
// then each search root (`-I`, plus the default `libs` root) where `a.b` maps to
// `<root>/a/b.mu`; detects duplicate loads by canonical path and `use` cycles, and returns
// units in postorder (dependencies before dependents).
[[nodiscard]] LoadedUnits load_units(
    const std::filesystem::path& entry, SourceManager& sources, StringInterner& interner,
    const TargetInfo& target, const BuildConfig& build,
    const std::map<std::string, std::string>& defines, DiagnosticSink& diag,
    const std::vector<std::filesystem::path>& roots = {},
    std::uint32_t max_nesting = 256,
    const DirectiveTypeResolverWithImports& type_resolver = {});

}  // namespace muc
