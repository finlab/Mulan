// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      std-library type identity helpers for declared capabilities
// not:       the capability predicates themselves (traits.cpp)
// pass:      sema → hir
// concept:   library type declarations

#include "hir/hir_builder.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace muc {

namespace {

bool display_name_matches(std::string_view display, std::string_view type_name) {
  if (display == type_name) return true;
  if (display.size() <= type_name.size()) return false;
  const std::size_t offset = display.size() - type_name.size();
  return display[offset - 1] == '.' && display.substr(offset) == type_name;
}

}  // namespace

bool HirBuilder::is_std_type(TypeId type, std::string_view unit_name,
                             std::string_view type_name) const {
  if (!types_.valid(type) || types_.is_error(type)) return false;
  const TypeId base = types_.unqualified(type);
  if (const auto origin = generic_type_origins_.find(base.value());
      origin != generic_type_origins_.end()) {
    if (origin->second.name != type_name) return false;
    return origin->second.unit < programs_.size() &&
           programs_[origin->second.unit] != nullptr &&
           programs_[origin->second.unit]->unit_name == unit_name;
  }
  const auto declaration = type_decl_units_.find(base.value());
  if (declaration == type_decl_units_.end()) return false;
  if (declaration->second >= programs_.size() ||
      programs_[declaration->second] == nullptr ||
      programs_[declaration->second]->unit_name != unit_name) {
    return false;
  }
  return display_name_matches(types_.name(base), type_name);
}

std::optional<std::vector<TypeId>> HirBuilder::std_generic_type_arguments(
    TypeId type, std::string_view unit_name, std::string_view type_name) const {
  if (!types_.valid(type) || types_.is_error(type)) return std::nullopt;
  const TypeId base = types_.unqualified(type);
  const auto args = generic_instance_args_.find(base.value());
  if (args == generic_instance_args_.end() ||
      std::string_view(args->second.name) != type_name) {
    return std::nullopt;
  }
  const auto origin = generic_type_origins_.find(base.value());
  if (origin == generic_type_origins_.end()) return std::nullopt;
  if (origin->second.unit >= programs_.size() ||
      programs_[origin->second.unit] == nullptr ||
      programs_[origin->second.unit]->unit_name != unit_name) {
    return std::nullopt;
  }
  return args->second.type_arguments;
}

bool HirBuilder::is_std_declared_shared_class(TypeId type) const {
  if (std_generic_type_argument(type, "std.channel", "Channel").has_value()) return true;
  if (std_generic_type_argument(type, "std.concurrent", "ConcurrentSet").has_value()) {
    return true;
  }
  if (std_generic_type_argument(type, "std.concurrent", "ConcurrentStack").has_value()) {
    return true;
  }
  if (const auto args =
          std_generic_type_arguments(type, "std.concurrent", "ConcurrentMap")) {
    return args->size() == 2;
  }
  return false;
}

std::optional<TypeId> HirBuilder::std_generic_type_argument(
    TypeId type, std::string_view unit_name, std::string_view type_name) const {
  if (!types_.valid(type) || types_.is_error(type)) return std::nullopt;
  const TypeId base = types_.unqualified(type);
  const auto args = generic_instance_args_.find(base.value());
  if (args == generic_instance_args_.end() ||
      std::string_view(args->second.name) != type_name ||
      args->second.type_arguments.size() != 1) {
    return std::nullopt;
  }
  const auto origin = generic_type_origins_.find(base.value());
  if (origin == generic_type_origins_.end()) return std::nullopt;
  if (origin->second.unit >= programs_.size() ||
      programs_[origin->second.unit] == nullptr ||
      programs_[origin->second.unit]->unit_name != unit_name) {
    return std::nullopt;
  }
  return args->second.type_arguments[0];
}

}  // namespace muc
