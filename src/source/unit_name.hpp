// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit-name segment matching and qualified prefix resolution
// not:       unit file lookup (load) or declaration/visibility checks (HIR)
// pass:      source
// concept:   unit qualification

#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace muc::unit_name {

// Splits a dotted unit name into its segments. Returns false for an empty name or an empty
// segment (leading/trailing/doubled dots).
[[nodiscard]] inline bool split_segments(std::string_view name,
                                         std::vector<std::string_view>& out) {
  out.clear();
  if (name.empty()) return false;
  std::size_t begin = 0;
  while (true) {
    const std::size_t dot = name.find('.', begin);
    const std::string_view segment =
        dot == std::string_view::npos ? name.substr(begin) : name.substr(begin, dot - begin);
    if (segment.empty()) return false;
    out.push_back(segment);
    if (dot == std::string_view::npos) break;
    begin = dot + 1;
  }
  return true;
}

// True when the full unit name ends with the complete segments of `suffix`.
[[nodiscard]] inline bool segments_end_with(std::string_view full, std::string_view suffix) {
  std::vector<std::string_view> full_segments;
  std::vector<std::string_view> suffix_segments;
  if (!split_segments(full, full_segments) || !split_segments(suffix, suffix_segments)) {
    return false;
  }
  if (suffix_segments.size() > full_segments.size()) return false;
  const std::size_t offset = full_segments.size() - suffix_segments.size();
  for (std::size_t i = 0; i < suffix_segments.size(); ++i) {
    if (full_segments[offset + i] != suffix_segments[i]) return false;
  }
  return true;
}

struct QualifierResolution {
  enum class Kind { NotFound, Unique, Ambiguous };
  Kind kind = Kind::NotFound;
  // Unique: the single target unit name. Ambiguous: every matching target unit name,
  // sorted and deduplicated.
  std::vector<std::string> targets;
};

// Resolves a written unit qualifier (`utf8`, `string.utf8`, `std.string.utf8`) against the
// current unit's direct imports. `aliases` holds (alias, target unit name) bindings and
// `imported_units` holds full names of directly imported units. Matching is segment-suffix
// and strict: an alias and one or more suffix-matching units produce an ambiguous result
// unless they all name the same target unit (S15.3.R03).
[[nodiscard]] inline QualifierResolution resolve_qualifier(
    std::string_view written,
    const std::vector<std::pair<std::string, std::string>>& aliases,
    const std::vector<std::string>& imported_units) {
  QualifierResolution result;
  std::vector<std::string_view> written_segments;
  if (!split_segments(written, written_segments)) return result;
  std::vector<std::string> targets;
  for (const auto& [alias, target] : aliases) {
    if (alias == written) targets.push_back(target);
  }
  for (const std::string& full : imported_units) {
    if (segments_end_with(full, written)) targets.push_back(full);
  }
  std::sort(targets.begin(), targets.end());
  targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
  if (targets.empty()) return result;
  result.kind = targets.size() == 1 ? QualifierResolution::Kind::Unique
                                    : QualifierResolution::Kind::Ambiguous;
  result.targets = std::move(targets);
  return result;
}

}  // namespace muc::unit_name
