// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the constant-condition evaluator for directives and manifest recording
// not:       token splicing (source/directive.cpp) or the public directive API
// pass:      source
// concept:   conditional compilation

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_set>

#include "config/build_config.hpp"
#include "config/target_info.hpp"
#include "diag/diagnostic_sink.hpp"
#include "source/directive.hpp"
#include "source/source_manager.hpp"
#include "syntax/lex/token.hpp"

namespace muc {

// The value of a directive condition or a directive-visible `const` initializer.
struct DirectiveValue {
  enum class Kind { Int, Bool, String, Enum, Float } kind = Kind::Int;
  std::int64_t integer = 0;
  bool boolean = false;
  std::string text;
  std::string enum_type;  // Enum only
  int bits = 64;          // Int only: declared width
  bool is_unsigned = false;  // Int only
  double floating = 0.0;     // Float only
};

// Evaluates tokens[begin, end) as a directive constant expression. `prefix_source`/`prefix_end`
// provide the already-spliced tokens used to resolve `sizeof` of user-defined types. Reports to
// `diag` unless `quiet`.
[[nodiscard]] bool evaluate_directive_expression(
    const TokenStream& tokens, const SourceManager& sources, const TargetInfo& target,
    const BuildConfig& build, const std::map<std::string, std::string>& defines,
    const std::map<std::string, DirectiveValue>& user_consts, const UnitConstMap& unit_consts,
    const std::unordered_set<std::string>& active_units,
    const UnitAliasMap& active_aliases, bool comptime_visible,
    std::size_t begin, std::size_t end, DiagnosticSink& diag,
    const DirectiveTypeResolver& type_resolver, const TokenStream& prefix_source,
    std::size_t prefix_end, bool quiet, DirectiveValue& out);

}  // namespace muc