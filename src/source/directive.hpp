// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      brace-delimited `#if`/`#elif`/`#else` arm splicing plus `#error`/`#warning`/`#hint`/`#assert`
// not:       target/build query constants (std.comptime) or parsing
// pass:      source (before parse)
// concept:   conditional compilation

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "config/build_config.hpp"
#include "config/target_info.hpp"
#include "diag/diagnostic_sink.hpp"
#include "source/source_manager.hpp"
#include "syntax/lex/token.hpp"

namespace muc {

// A unit-level compile-time constant exported to directive conditions of units that `use` it.
struct UnitConstValue {
  bool is_bool = false;
  std::int64_t integer = 0;
  bool boolean = false;
  int bits = 64;
  bool is_unsigned = false;
  bool is_float = false;
  double floating = 0.0;
  bool is_enum = false;
  std::string enum_type;
  std::string enum_member;
};
using UnitConstTable = std::map<std::string, UnitConstValue>;
// Unit key used by `unit_consts` (canonical full name when the loader resolves it) -> its
// exported constants.
using UnitConstMap = std::map<std::string, UnitConstTable>;
// Explicit `use ... as alias;` bindings active at the evaluation point: alias -> unit key.
using UnitAliasMap = std::map<std::string, std::string>;
// Callback for one selected top-level `use` item. It receives the written unit name (with
// relative dots), the optional alias (`""` when absent) and the span; it returns the
// resolved unit key (canonical full name) or an empty string when the loader did not resolve
// it (`std.comptime` and splice-only callers fall back to the written name).
using DirectiveUseCallback =
    std::function<std::string(std::string_view raw_name, std::string_view alias,
                               Span use_span)>;

// One declarator applied to the base type, base-to-outer:
// `T[2][4]` -> Fixed(4), Fixed(2); `T*[4]` -> Pointer, Fixed(4); `T[4]*` -> Fixed(4), Pointer.
enum class DirectiveTypeOpKind : std::uint8_t { Pointer, FixedArray, DynamicArray };

struct DirectiveTypeOp {
  DirectiveTypeOpKind kind = DirectiveTypeOpKind::Pointer;
  std::uint64_t length = 0;  // FixedArray only
};

// A type named by `sizeof`/`alignof` in a directive condition.
struct DirectiveTypeRef {
  std::string name;
  std::vector<DirectiveTypeRef> type_args;  // non-empty for a generic instance
  std::vector<DirectiveTypeOp> ops;
  bool is_const = false;
  bool is_weak = false;
  std::string predicate;  // non-empty for a compile-time predicate query `pred(type)`
  std::string field;      // non-empty for `offsetof(type, field)`
  // Generic arguments are positional; a value-argument position holds an empty type ref and
  // reports its value here (`is_value_arg` marks the position).
  std::vector<std::int64_t> value_args;
  std::vector<bool> is_value_arg;
  // Function types (`delegate (T) => R`, `(T) => R`): `function_signature` holds the
  // parameter types followed by the return type as the last element.
  bool is_function_type = false;
  bool is_delegate = false;
  bool is_function_unsafe = false;
  bool is_function_noexcept = false;
  std::vector<DirectiveTypeRef> function_signature;
  std::vector<int> function_param_modes;  // 0 = value, 1 = ref, 2 = const ref
};

struct DirectiveTypeLayout {
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  std::optional<bool> predicate = std::nullopt;  // set for predicate queries (S10.6.R03)
  std::optional<std::uint64_t> field_offset = std::nullopt;  // for offsetof queries
};

// Resolves a type's layout from the tokens already spliced for the current unit. `prefix` ends
// at the last complete top-level declaration, so a directive inside a type or function body
// sees the declarations before that body (S18.5.R03). Returns nullopt when the type is not
// compile-time evaluable at this point.
using DirectiveTypeResolver = std::function<std::optional<DirectiveTypeLayout>(
    const DirectiveTypeRef& type, const TokenStream& prefix)>;

// Loader form: the loader adds the current unit's imported type names so the prefix parser can
// disambiguate declarations. Splicing binds the imports away before evaluation.
using DirectiveTypeResolver = std::function<std::optional<DirectiveTypeLayout>(
    const DirectiveTypeRef& type, const TokenStream& prefix)>;

// One already-loaded unit visible to the current directive. `program` is an opaque
// `const ast::Program*`; the source layer does not include the AST.
struct DirectiveImportedUnit {
  std::string name;  // canonical unit name
  const void* program = nullptr;
  // Canonical names of the unit's direct imports (used for suffix-qualified references
  // inside its declarations) and its `use ... as` bindings (alias -> canonical unit name).
  std::vector<std::string> used_unit_names;
  std::vector<std::pair<std::string, std::string>> aliases;
};
using DirectiveImportedUnits = std::vector<DirectiveImportedUnit>;

using DirectiveTypeResolverWithImports = std::function<std::optional<DirectiveTypeLayout>(
    const DirectiveTypeRef& type, const TokenStream& prefix,
    const std::vector<std::string>& imported_types, const DirectiveImportedUnits& units,
    const std::vector<std::string>& current_used_units,
    const std::vector<std::pair<std::string, std::string>>& current_aliases)>;

// Removes directive lines and inactive arm content from a token stream. Arms are brace-delimited
// (`#if cond { ... }`); there is no `#endif`. Directive conditions are constant expressions over
// bool/int/string literals and the usual operators plus the target/build constants of S18.5.R07.
// `unit_consts` holds constants of already-loaded units; a unit's constants become visible to
// conditions after its `use` line (text order).
// Errors are reported to the sink.
[[nodiscard]] TokenStream splice_directives(const TokenStream& tokens,
                                            const SourceManager& sources,
                                            const TargetInfo& target, const BuildConfig& build,
                                            const std::map<std::string, std::string>& defines,
                                            DiagnosticSink& diag,
                                            const DirectiveTypeResolver& type_resolver = {});
// When a top-level use is selected, on_use may load that unit and populate unit_consts
// before evaluation continues. Names in a grouped import are visited in source order.
[[nodiscard]] TokenStream splice_directives(const TokenStream& tokens,
                                            const SourceManager& sources,
                                            const TargetInfo& target, const BuildConfig& build,
                                            const std::map<std::string, std::string>& defines,
                                            const UnitConstMap& unit_consts,
                                            DiagnosticSink& diag,
                                            const DirectiveUseCallback& on_use = {},
                                            const DirectiveTypeResolver& type_resolver = {});

// One `#if`/`#elif`/`#else` arm. `chain_begin` identifies the chain (the `#if` token offset),
// `ordinal` is the arm's position in that chain (0 = `#if`, then `#elif`s, `#else` last).
inline constexpr std::size_t kNoDirectiveArm = static_cast<std::size_t>(-1);

struct DirectiveArm {
  Span opening;         // the `#if`/`#elif`/`#else` token
  Span content_begin;   // the arm's opening `{`
  Span content_end;     // the arm's closing `}`
  std::size_t chain_begin = kNoDirectiveArm;
  std::size_t ordinal = 0;
  std::size_t parent = kNoDirectiveArm;  // enclosing arm, or kNoDirectiveArm at unit scope
  bool active = false;                   // selected in the real configuration
};

// Force one arm of a chain to be selected. Every arm of the chain except this one is treated
// as dead; the caller must also force the arm's ancestor chain.
struct DirectiveForce {
  std::size_t chain_begin = kNoDirectiveArm;
  std::size_t ordinal = 0;
};

struct DirectiveSpliceResult {
  TokenStream tokens;
  std::vector<DirectiveArm> arms;
};

// Splice and report every arm (including dead arms), optionally forcing a set of arm
// selections. Forced splices are used to syntax-check dead arms (18 S18.4.R04.1); the caller
// should pass an empty `on_use` and a scratch sink so directive side effects stay out.
[[nodiscard]] DirectiveSpliceResult splice_directives_with_arms(
    const TokenStream& tokens, const SourceManager& sources, const TargetInfo& target,
    const BuildConfig& build, const std::map<std::string, std::string>& defines,
    const UnitConstMap& unit_consts, DiagnosticSink& diag,
    const DirectiveUseCallback& on_use = {},
    const DirectiveTypeResolver& type_resolver = {},
    const std::vector<DirectiveForce>& forced = {});

}  // namespace muc
