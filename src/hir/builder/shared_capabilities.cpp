// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      shared class capability analysis (shareable/const_shareable)
// not:       body lowering or type construction
// pass:      hir
// concept:   shared class capabilities

#include "hir/hir_builder.hpp"

#include <cstdint>
#include <unordered_set>

namespace muc {

namespace {

// A mutable field access is protected by the receiver's gate only when the receiver is the
// syntactic `this` of the owning class: the `this` local plus, at most, the implicit
// class-object dereference.
bool is_syntactic_this(const hir::HirPlace& place, LocalId this_local) {
  if (!this_local.valid() || place.local != this_local) return false;
  if (place.projections.empty()) return true;
  return place.projections.size() == 1 &&
         place.projections[0].kind == hir::HirProjection::Kind::Deref;
}

}  // namespace

bool HirBuilder::shared_class_shareable(TypeId type) const {
  const TypeId base = types_.unqualified(type);
  if (!types_.is_shared_class(base)) return false;
  const auto found = shared_classes_.find(base.value());
  if (found == shared_classes_.end()) return false;
  // Before finalize, constraints/overload selection may query capability while method
  // bodies are still being lowered; accept optimistically and re-check deferred constraints
  // after finalize_shared_classes().
  return !shared_capabilities_final_ || found->second.shareable;
}

bool HirBuilder::shared_class_const_shareable(TypeId type) const {
  const TypeId base = types_.unqualified(type);
  if (!types_.is_shared_class(base)) return false;
  const auto found = shared_classes_.find(base.value());
  if (found == shared_classes_.end()) return false;
  return !shared_capabilities_final_ || found->second.const_shareable;
}

void HirBuilder::note_shared_field_access(TypeId owner, std::uint32_t field_index,
                                          const hir::HirPlace& base, Span span) {
  (void)span;
  if (current_ == nullptr || !types_.valid(owner)) return;
  const TypeId owner_type = types_.unqualified(owner);
  if (!types_.is_shared_class(owner_type)) return;
  const TypeInfo& owner_info = types_.info(owner_type);
  if (field_index >= owner_info.fields.size()) return;
  // const fields are immutable after construction; they need no gate and no capability.
  if (owner_info.fields[field_index].is_const) return;
  const auto state = shared_classes_.find(owner_type.value());
  // Imported shared classes carry no capability record here; they stay ARC-only.
  if (state == shared_classes_.end()) return;
  if (!base.local.valid() || base.local.value() >= current_->locals.size()) return;

  const bool receiver_is_this = !current_is_lambda_ && is_syntactic_this(base, current_this_);
  const bool in_owner_method =
      current_method_owner_.valid() &&
      types_.unqualified(current_method_owner_) == owner_type;
  // Constructors and destructors have exclusive access: the object is unpublished during
  // construction and no other handle survives the final release.
  const bool exclusive_lifecycle = current_->is_constructor || current_->is_destructor;
  if (!(receiver_is_this && in_owner_method && (lock_depth_ > 0 || exclusive_lifecycle))) {
    state->second.shareable_violation = true;
  }
  // A const view may only read mutable fields when the whole class is shareable; the
  // exception is applied in finalize_shared_classes().
  if (current_->is_const_method) state->second.const_violation = true;
}

void HirBuilder::note_shared_ref_escape(const hir::HirPlace& place, Span span) {
  (void)span;
  if (current_ == nullptr || !place.local.valid() ||
      place.local.value() >= current_->locals.size()) {
    return;
  }
  // S08.3.R05: a reference to a mutable field lets the holder mutate behind the gate, so it
  // removes both shareable and const_shareable from the owning class.
  TypeId type = types_.unqualified(current_->locals[place.local.value()].type);
  for (const hir::HirProjection& projection : place.projections) {
    if (!types_.valid(type)) return;
    switch (projection.kind) {
      case hir::HirProjection::Kind::Field: {
        const TypeInfo& info = types_.info(type);
        if (projection.field >= info.fields.size()) return;
        if (types_.is_shared_class(type) && !info.fields[projection.field].is_const) {
          const auto state = shared_classes_.find(type.value());
          if (state != shared_classes_.end()) {
            state->second.shareable_violation = true;
            state->second.const_violation = true;
          }
        }
        type = types_.unqualified(info.fields[projection.field].type);
        break;
      }
      case hir::HirProjection::Kind::Deref:
        if (types_.is_pointer(type)) type = types_.unqualified(types_.info(type).element);
        break;
      case hir::HirProjection::Kind::Index:
      case hir::HirProjection::Kind::PtrIndex:
        if (types_.is_pointer(type) || types_.kind(type) == TypeKind::Array ||
            types_.is_dynamic_array(type) || types_.is_elements(type)) {
          type = types_.unqualified(types_.info(type).element);
        }
        break;
      case hir::HirProjection::Kind::VariantTag: return;
      case hir::HirProjection::Kind::VariantPayload: {
        const TypeInfo& info = types_.info(type);
        if (projection.field >= info.alternatives.size()) return;
        const auto& payload = info.alternatives[projection.field].payload;
        if (projection.payload_index >= payload.size()) return;
        type = types_.unqualified(payload[projection.payload_index]);
        break;
      }
    }
  }
}

void HirBuilder::note_shared_this_escape(Span span) {
  (void)span;
  if (current_ == nullptr || !current_->is_constructor) return;
  if (!types_.valid(current_method_owner_)) return;
  const TypeId owner = types_.unqualified(current_method_owner_);
  if (!types_.is_shared_class(owner)) return;
  const auto state = shared_classes_.find(owner.value());
  if (state == shared_classes_.end()) return;
  state->second.ctor_escape = true;
}

void HirBuilder::finalize_shared_classes() {
  shared_capabilities_final_ = true;
  if (shared_classes_.empty()) return;
  // A `const T` field (T a shared class) is judged by const_shareable(T); the const qualifier
  // lives in the field flag, not necessarily in the type id.
  const auto field_capable = [&](TypeId type, bool is_const) {
    if (is_const && types_.is_shared_class(type) &&
        !is_std_declared_shared_class(type)) {
      return shared_class_const_shareable(type);
    }
    std::unordered_set<std::uint32_t> seen;
    if (!type_sendable(type, seen)) return false;
    seen.clear();
    return type_shareable(type, seen);
  };
  // Start from the optimistic hypothesis and iterate downward: field capabilities depend on
  // other shared classes' capabilities, so a single pass is not enough.
  for (auto& [id, state] : shared_classes_) {
    (void)id;
    state.shareable = true;
    state.const_shareable = true;
  }
  bool changed = true;
  std::size_t iterations = 0;
  while (changed && iterations++ <= shared_classes_.size() * 2 + 2) {
    changed = false;
    for (auto& [id, state] : shared_classes_) {
      const TypeId type{id};
      bool fields_ok = true;
      for (const StructField& field : types_.info(type).fields) {
        if (!field_capable(field.type, field.is_const)) {
          fields_ok = false;
          break;
        }
      }
      const bool shareable =
          fields_ok && !state.ctor_escape && !state.shareable_violation;
      // shareable implies const_shareable: locked accesses are safe under a const view too.
      // Otherwise a const view may only observe const fields, so any mutable read in a const
      // method removes the capability.
      const bool const_shareable =
          fields_ok && !state.ctor_escape &&
          (!state.shareable_violation || !state.const_violation);
      if (shareable != state.shareable || const_shareable != state.const_shareable) {
        state.shareable = shareable;
        state.const_shareable = const_shareable;
        changed = true;
      }
    }
  }
  // S08.3.R04: public fields are part of the declaration contract. Mutable ones were rejected
  // at declaration; the type must be sendable & shareable, where a `const T` field is judged
  // by const_shareable(T).
  for (auto& [id, state] : shared_classes_) {
    (void)id;
    for (const SharedClassState::PublicFieldCheck& check : state.public_fields) {
      const bool const_shared = check.is_const && types_.is_shared_class(check.type);
      std::unordered_set<std::uint32_t> seen;
      const bool sendable_ok =
          const_shared ? shared_class_const_shareable(check.type)
                       : type_sendable(check.type, seen);
      if (!sendable_ok) {
        error(check.span, DiagId::ShareMutableNotSync,
              "public fields of a shared class must be sendable");
        continue;
      }
      seen.clear();
      const bool shareable_ok =
          const_shared ? shared_class_const_shareable(check.type)
                       : type_shareable(check.type, seen);
      if (!shareable_ok) {
        error(check.span, DiagId::ShareMutableNotSync,
              "public fields of a shared class must be shareable");
      }
    }
  }
}

}  // namespace muc
