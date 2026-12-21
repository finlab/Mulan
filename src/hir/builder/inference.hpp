// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      builder-local inference variable store and evidence tracking
// not:       structural type unification/lowering (see hir_builder/generic*.cpp)
// pass:      sema → hir
// concept:   inference variables

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/id.hpp"
#include "base/string_interner.hpp"
#include "source/span.hpp"
#include "types/type_table.hpp"

namespace muc {

enum class InferenceOrigin : std::uint8_t {
  Explicit = 0,  // explicit type argument (highest priority)
  Argument = 1,  // argument expression / lambda body constraint
  Expected = 2,  // expected type from the enclosing context
  Receiver = 3,  // receiver/owner type of a method (lowest priority)
};

struct InferenceVar {
  TypeId id;
  InternedString param;
  Span span;
  std::optional<TypeId> binding;
  InferenceOrigin origin = InferenceOrigin::Argument;
  Span evidence_span{};
  // Highest-priority conflict seen so far (reported by the call site once).
  std::optional<TypeId> conflict_type;
  InferenceOrigin conflict_origin = InferenceOrigin::Argument;
  Span conflict_span{};
};

class InferenceContext {
 public:
  explicit InferenceContext(const TypeTable& types) : types_(types) {}

  TypeId add_var(InternedString param, std::string display, Span span);
  [[nodiscard]] InferenceVar* find(TypeId id);
  [[nodiscard]] const InferenceVar* find(TypeId id) const;
  [[nodiscard]] bool owns(TypeId id) const;

  // Follows variable bindings until a concrete type or an unbound variable is reached.
  [[nodiscard]] TypeId resolve(TypeId id) const;
  // Resolves a chain and returns nullopt when any variable along the chain is unbound.
  [[nodiscard]] std::optional<TypeId> resolve_bound(TypeId id) const;
  // Substitution variant: with `include_tentative == false`, a binding whose evidence is
  // lower-priority than an argument is left as the inference variable so later argument
  // evidence can still override it (S10.4.R01.2).
  [[nodiscard]] TypeId resolve_substitution(TypeId id, bool include_tentative) const;

  // Records a binding for `var`. Returns false on an equal-priority conflict; the
  // conflict detail is stored on the variable. Lower-priority bindings never override
  // higher-priority ones (S10.4.R01.2).
  bool bind(TypeId var, TypeId value, InferenceOrigin origin, Span span);
  // Equates two inference variables without resolving a tentative binding on either side.
  bool bind_variable(TypeId var, TypeId other, InferenceOrigin origin, Span span);

  [[nodiscard]] bool all_bound() const;
  [[nodiscard]] bool empty() const { return vars_.empty(); }
  [[nodiscard]] const std::vector<InferenceVar>& vars() const { return vars_; }
  std::vector<InferenceVar>& vars() { return vars_; }

 private:
  const TypeTable& types_;
  std::vector<InferenceVar> vars_;
  std::unordered_map<std::uint32_t, std::size_t> by_id_;
};

}  // namespace muc
