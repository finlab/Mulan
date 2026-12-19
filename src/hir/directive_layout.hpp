// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      compile-time layout queries for directive `sizeof`/`alignof`
// not:       directive splicing (source/directive.cpp) or full HIR lowering (hir/hir_builder)
// pass:      hir helper for the load layer's directive callback
// concept:   directive type layout

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "config/target_info.hpp"
#include "source/directive.hpp"

namespace muc {

class SourceManager;
class StringInterner;

// Parses the already-spliced prefix and computes the layout of a type declared before the
// directive. The supported subset is the compile-time evaluable one: scalars, pointers, weak
// references, fixed and dynamic arrays, enums, non-generic structs/classes/unions, and
// aliases. Generic instances, imported types, and incomplete/forward-by-value types return
// nullopt; the caller reports a directive error.
class DirectiveLayoutResolver {
 public:
  DirectiveLayoutResolver(const SourceManager& sources, StringInterner& interner,
                          const TargetInfo& target, std::uint32_t max_nesting);
  ~DirectiveLayoutResolver();
  DirectiveLayoutResolver(const DirectiveLayoutResolver&) = delete;
  DirectiveLayoutResolver& operator=(const DirectiveLayoutResolver&) = delete;
  DirectiveLayoutResolver(DirectiveLayoutResolver&&) = delete;
  DirectiveLayoutResolver& operator=(DirectiveLayoutResolver&&) = delete;

  // Caches one parsed prefix. The key is the exact (file, token count, imported names) triple,
  // so a later or earlier prefix end always rebuilds; text-order visibility is preserved.
  [[nodiscard]] std::optional<DirectiveTypeLayout> resolve(
      const DirectiveTypeRef& type, const TokenStream& prefix,
      const std::vector<std::string>& imported_types,
      const DirectiveImportedUnits& units,
      const std::vector<std::string>& current_used_units = {},
      const std::vector<std::pair<std::string, std::string>>& current_aliases = {});

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// One-shot convenience wrapper; callers with several queries at the same prefix should keep a
// DirectiveLayoutResolver alive instead.
[[nodiscard]] std::optional<DirectiveTypeLayout> resolve_directive_type(
    const DirectiveTypeRef& type, const TokenStream& prefix,
    const std::vector<std::string>& imported_types, const SourceManager& sources,
    StringInterner& interner, const TargetInfo& target, std::uint32_t max_nesting);

}  // namespace muc