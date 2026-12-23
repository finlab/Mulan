// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      derived lifecycle operations for no-hook aggregates (07 S07.4.R07)
// not:       declared hooks, type layout, or statement lowering
// pass:      sema → hir
// concept:   aggregate value semantics

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include "base/string_interner.hpp"

namespace muc {

bool HirBuilder::member_hooks_needed(TypeId type, bool is_move, bool assignment) const {
  std::unordered_set<std::uint32_t> seen;
  const std::function<bool(TypeId)> scan = [&](TypeId current) -> bool {
    if (!types_.valid(current) || types_.is_error(current)) return false;
    if (!seen.insert(current.value()).second) return false;
    switch (types_.kind(current)) {
      case TypeKind::Struct: {
        if (type_has_declared_hooks(current)) {
          // The container either calls this type's own hook or cannot derive the operation.
          return declared_hook_for(current, is_move, assignment).has_value();
        }
        for (const StructField& field : types_.info(current).fields) {
          if (scan(field.type)) return true;
        }
        return false;
      }
      case TypeKind::Union:
        if (types_.info(current).is_unsafe_union) return false;
        for (const StructField& field : types_.info(current).fields) {
          if (scan(field.type)) return true;
        }
        return false;
      case TypeKind::Variant:
        for (const VariantAlt& alternative : types_.info(current).alternatives) {
          for (TypeId payload : alternative.payload) {
            if (scan(payload)) return true;
          }
        }
        return false;
      case TypeKind::Array: return scan(types_.info(current).element);
      default: return false;
    }
  };
  return scan(type);
}

bool HirBuilder::derived_hook_supported(TypeId type, bool is_move,
                                        bool assignment) const {
  if (!types_.valid(type)) return false;
  const TypeKind kind = types_.kind(type);
  if (kind != TypeKind::Struct && kind != TypeKind::Variant &&
      kind != TypeKind::Array) {
    return false;
  }
  if (type_has_declared_hooks(type)) return false;
  // A plain aggregate keeps the byte-copy fast path; synthesis is only needed when a
  // member declares the corresponding hook.
  if (!member_hooks_needed(type, is_move, assignment)) return false;
  if (types_.info(type).is_nomove && is_move) return false;
  if (types_.info(type).is_nocopy && !is_move) return false;

  std::unordered_set<std::uint32_t> seen;
  const std::function<bool(TypeId)> supports = [&](TypeId current) -> bool {
    if (!types_.valid(current) || types_.is_error(current)) return true;
    if (!seen.insert(current.value()).second) return true;
    const TypeKind current_kind = types_.kind(current);
    if (current_kind == TypeKind::Struct) {
      if (type_has_declared_hooks(current)) {
        return declared_hook_for(current, is_move, assignment).has_value();
      }
      for (const StructField& field : types_.info(current).fields) {
        if (!member_hooks_needed(field.type, is_move, assignment)) continue;
        if (!supports(field.type)) return false;
      }
      return true;
    }
    if (current_kind == TypeKind::Variant) {
      for (const VariantAlt& alternative : types_.info(current).alternatives) {
        for (TypeId payload : alternative.payload) {
          if (!member_hooks_needed(payload, is_move, assignment)) continue;
          if (!supports(payload)) return false;
        }
      }
      return true;
    }
    if (current_kind == TypeKind::Array) {
      const TypeId element = types_.info(current).element;
      return !member_hooks_needed(element, is_move, assignment) || supports(element);
    }
    // Unions never derive member hooks; decision 91 rejects hook-bearing members at
    // declaration, so this only affects erroneous unions during recovery.
    return false;
  };
  return supports(type);
}

bool HirBuilder::union_has_lifecycle_members(TypeId type) const {
  if (!types_.is_union(type)) return false;
  // Unsafe unions own raw storage and never get derived lifecycle management.
  if (types_.info(type).is_unsafe_union) return false;
  // Decision 91 rejects hook-bearing and managed union members at declaration
  // (03 S03.4.R02.1), so a well-formed union never reaches this predicate as true.
  // It remains a defensive guard for erroneous unions kept alive during error recovery:
  // lowering must not copy/destroy them by value, because the union cannot know which
  // member is active.
  if (types_.needs_lifecycle(type)) return true;
  std::unordered_set<std::uint32_t> seen;
  if (type_has_user_destructor(type, seen)) return true;
  return member_hooks_needed(type, false, false) ||
         member_hooks_needed(type, true, false) ||
         member_hooks_needed(type, false, true) ||
         member_hooks_needed(type, true, true);
}

FuncId HirBuilder::synthesize_derived_hook(TypeId type, bool is_move, bool assignment) {
  auto& cache = assignment ? (is_move ? derived_move_assign_ids_ : derived_copy_assign_ids_)
                           : (is_move ? derived_move_ctor_ids_ : derived_copy_ctor_ids_);
  if (const auto found = cache.find(type.value()); found != cache.end()) {
    return found->second;
  }
  const std::uint32_t key = type.value() * 8 + (is_move ? 2 : 0) + (assignment ? 1 : 0);
  const bool guard = synthesizing_derived_hooks_.insert(key).second;
  if (!guard) {
    return FuncId{};
  }

  Span span{};
  for (const auto& [declared_type, declaration] : declared_structs_) {
    if (declared_type == type && declaration != nullptr) {
      span = declaration->span;
      break;
    }
  }
  if (!span.valid()) {
    if (const auto found = generic_instance_decls_.find(type.value());
        found != generic_instance_decls_.end() && found->second != nullptr) {
      span = found->second->span;
    }
  }
  if (!span.valid()) {
    // A synthesized generic instance may have no direct declaration; any source span is
    // valid for its synthesized locals.
    for (const ast::Program* program : programs_) {
      if (!program->functions.empty()) {
        span = program->functions.front()->span;
      } else if (!program->structs.empty()) {
        span = program->structs.front()->span;
      }
      if (span.valid()) break;
    }
  }
  const std::string name = std::string(types_.name(type)) +
                           (assignment ? (is_move ? ".__move_assign" : ".__copy_assign")
                                       : (is_move ? ".__move_ctor" : ".__copy_ctor"));
  hir::HirFunction lowered;
  lowered.name = interner_.intern(name);
  lowered.return_type = types_.void_type();
  lowered.is_class_method = false;
  lowered.is_constructor = !assignment;
  if (!assignment) lowered.constructor_owner = type;
  const LocalId this_local{0};
  const LocalId source_local{1};
  lowered.locals.push_back({interner_.intern("this"), types_.pointer_to(type), true,
                            false, span, false});
  lowered.locals.push_back({interner_.intern("o"), types_.pointer_to(type), true,
                            !is_move, span, true,
                            is_move ? hir::ParamMode::Move : hir::ParamMode::ConstRef});
  lowered.params.push_back(this_local);
  lowered.params.push_back(source_local);
  const FuncId id = unit_.add_function(std::move(lowered));
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  cache[type.value()] = id;
  if (!assignment) constructor_functions_.insert(id.value());

  const std::uint32_t saved_unit = current_unit_;
  const FuncId saved_function = current_func_id_;
  const LocalId saved_this = current_this_;
  const TypeId saved_owner = current_method_owner_;
  const bool saved_const = current_method_is_const_;
  const bool saved_static = current_method_is_static_;
  const auto saved_scope = scope_;
  const auto saved_initialized = initialized_locals_;

  current_func_id_ = id;
  current_ = &unit_.function(id);
  // Builder helpers materialize index expressions into `pending_stmts_`; capture them into
  // this synthesized body instead of the caller's function.
  auto saved_pending = std::move(pending_stmts_);
  pending_stmts_.clear();
  current_this_ = this_local;
  current_method_owner_ = type;
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  scope_.clear();
  scope_[interner_.intern("this")] = this_local;
  initialized_locals_.clear();
  initialized_locals_.insert(this_local.value());

  const auto address_place = [](LocalId local) {
    return hir::HirPlace{
        local, {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  };
  const auto field_place = [](hir::HirPlace base, std::uint32_t index) {
    base.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::Field, HirExprId{}, index});
    return base;
  };
  const auto payload_place = [](hir::HirPlace base, std::uint32_t alternative,
                                std::uint32_t slot) {
    base.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantPayload, HirExprId{}, alternative, slot});
    return base;
  };
  const auto tag_place = [](hir::HirPlace base) {
    base.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantTag, HirExprId{}, 0});
    return base;
  };
  // Emits one member copy/move through its hook when it declares one; returns false when
  // the member has no hook and the caller must copy the storage.
  const auto hook_copy_member = [&](const hir::HirPlace& destination,
                                    const hir::HirPlace& source, TypeId member_type,
                                    std::vector<HirStmtId>& out) -> bool {
    if (!member_hooks_needed(member_type, is_move, assignment)) return false;
    const std::optional<FuncId> member_hook = hook_for(member_type, is_move, assignment);
    if (!member_hook.has_value()) return true;  // rejected by the trait checks
    const HirExprId read = unit_.add_expr(member_type, span, hir::HirPlaceRead{source});
    const HirExprId slot = unit_.add_expr(types_.pointer_to(member_type), span,
                                          hir::HirAddressOf{destination});
    const HirExprId argument = ref_argument(read, *member_hook, span);
    const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                          hir::HirCall{*member_hook, {slot, argument}});
    out.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
    return true;
  };
  const auto copy_member = [&](const hir::HirPlace& destination,
                               const hir::HirPlace& source, TypeId member_type,
                               std::vector<HirStmtId>& out) {
    const std::size_t base = out.size();
    bool hooked = false;
    if (!hook_copy_member(destination, source, member_type, out)) {
      if (is_move) {
        const HirExprId moved = unit_.add_expr(member_type, span, hir::HirMove{source});
        out.push_back(unit_.add_stmt(span, hir::HirAssign{destination, moved}));
      } else {
        const HirExprId read = unit_.add_expr(member_type, span, hir::HirPlaceRead{source});
        out.push_back(unit_.add_stmt(span, hir::HirAssign{destination, read}));
      }
    } else {
      hooked = true;
    }
    // Helpers such as `ref_argument` materialize index expressions; those statements belong
    // to this synthesized function and must precede the copy that uses them.
    if (!pending_stmts_.empty()) {
      out.insert(out.begin() + static_cast<std::ptrdiff_t>(base), pending_stmts_.begin(),
                 pending_stmts_.end());
      pending_stmts_.clear();
    }
    return hooked;
  };

  std::vector<HirStmtId> statements;
  // Copy: interning pointer types below can reallocate the type table's storage.
  const TypeInfo info = types_.info(type);
  const hir::HirPlace destination_base = address_place(this_local);
  const hir::HirPlace source_base = address_place(source_local);
  if (types_.is_struct(type)) {
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
      copy_member(field_place(destination_base, static_cast<std::uint32_t>(i)),
                  field_place(source_base, static_cast<std::uint32_t>(i)),
                  info.fields[i].type, statements);
    }
  } else if (types_.kind(type) == TypeKind::Array) {
    // A static array member copies element by element (the length is a compile-time
    // constant); a throwing element hook unwinds through per-element constructed marks.
    const TypeId element = info.element;
    for (std::uint64_t i = 0; i < info.length; ++i) {
      const HirExprId destination_index =
          unit_.add_expr(types_.isize_type(), span, hir::HirIntLiteral{i});
      const HirExprId source_index =
          unit_.add_expr(types_.isize_type(), span, hir::HirIntLiteral{i});
      hir::HirPlace destination = destination_base;
      destination.projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::Index, destination_index});
      hir::HirPlace source = source_base;
      source.projections.push_back(
          hir::HirProjection{hir::HirProjection::Kind::Index, source_index});
      copy_member(destination, source, element, statements);
      if (!assignment && !statements.empty()) {
        unit_.constructed_field_marks[unit_.stmt(statements.back()).id.value()] =
            hir::array_element_mark(static_cast<std::uint32_t>(i));
      }
    }
  } else if (assignment) {
    // Variant assignment shares the tag-aware `o = x` construction: the same alternative
    // assigns the payload in place, a different alternative releases the old payload and
    // move/copy-constructs the new one.
    const HirExprId source_value =
        unit_.add_expr(type, span, hir::HirPlaceRead{source_base});
    if (const HirStmtId assign =
            build_variant_assignment(destination_base, source_value, is_move, span);
        assign.valid()) {
      statements.push_back(assign);
    }
  } else {
    // Variant: copy the source tag, then copy the payload of the active alternative.
    const HirExprId source_tag = unit_.add_expr(
        types_.int_type(), span, hir::HirPlaceRead{tag_place(source_base)});
    statements.push_back(unit_.add_stmt(
        span, hir::HirAssign{tag_place(destination_base), source_tag}));
    const auto condition_for = [&](std::uint32_t alternative) {
      const HirExprId tag = unit_.add_expr(
          types_.int_type(), span, hir::HirPlaceRead{tag_place(source_base)});
      const HirExprId constant =
          unit_.add_expr(types_.int_type(), span, hir::HirIntLiteral{alternative});
      return unit_.add_expr(types_.bool_type(), span,
                            hir::HirBinary{BinaryOp::Equal, tag, constant});
    };
    HirStmtId chain = unit_.add_stmt(span, hir::HirBlock{});
    for (std::size_t alt = info.alternatives.size(); alt-- > 0;) {
      std::vector<HirStmtId> copies;
      for (std::size_t slot = 0; slot < info.alternatives[alt].payload.size(); ++slot) {
        const bool hooked =
            copy_member(payload_place(destination_base, static_cast<std::uint32_t>(alt),
                                      static_cast<std::uint32_t>(slot)),
                        payload_place(source_base, static_cast<std::uint32_t>(alt),
                                      static_cast<std::uint32_t>(slot)),
                        info.alternatives[alt].payload[slot], copies);
        if (hooked && !assignment) {
          // A throwing later slot unwinds: the constructor cleanup drops the slots marked
          // here (S07.2.R04.3 applies to variant payloads too).
          unit_.constructed_field_marks[unit_.stmt(copies.back()).id.value()] =
              hir::payload_mark(static_cast<std::uint32_t>(alt),
                                static_cast<std::uint32_t>(slot));
        }
      }
      hir::HirBlock body_block;
      body_block.stmts = std::move(copies);
      const HirStmtId body = unit_.add_stmt(span, std::move(body_block));
      chain = unit_.add_stmt(
          span, hir::HirIf{condition_for(static_cast<std::uint32_t>(alt)), body, chain});
    }
    statements.push_back(chain);
  }
  // Any leftovers (a materialization generated outside `copy_member`) run first.
  if (!pending_stmts_.empty()) {
    statements.insert(statements.begin(), pending_stmts_.begin(), pending_stmts_.end());
    pending_stmts_.clear();
  }
  hir::HirBlock body;
  body.stmts = std::move(statements);
  unit_.function(id).body = unit_.add_stmt(span, std::move(body));
  pending_stmts_ = std::move(saved_pending);

  current_unit_ = saved_unit;
  current_func_id_ = saved_function;
  current_ = saved_function.valid() ? &unit_.function(saved_function) : nullptr;
  current_this_ = saved_this;
  current_method_owner_ = saved_owner;
  current_method_is_const_ = saved_const;
  current_method_is_static_ = saved_static;
  scope_ = saved_scope;
  initialized_locals_ = saved_initialized;
  synthesizing_derived_hooks_.erase(key);
  return id;
}

void HirBuilder::emit_fresh_init(std::vector<HirStmtId>& out,
                                 const hir::HirPlace& destination, HirExprId value,
                                 TypeId type, bool moving, Span span) {
  const TypeId base = types_.unqualified(type);
  const bool aggregate =
      types_.is_struct(base) || types_.is_variant(base) ||
      types_.kind(base) == TypeKind::Union || types_.kind(base) == TypeKind::Array;
  // A prvalue of a hook-bearing type moves into the fresh destination when a move hook
  // exists; a borrowed source copies through the copy hook.
  bool effective_move = moving;
  if (!effective_move && (types_.is_struct(base) || types_.is_variant(base)) &&
      !is_place_value(value) &&
      hook_for(base, true, false).has_value()) {
    effective_move = true;
  }
  if ((types_.is_struct(base) || types_.is_variant(base))) {
    if (const auto hook = hook_for(base, effective_move, false)) {
      const HirExprId slot = unit_.add_expr(types_.pointer_to(base), span,
                                            hir::HirAddressOf{destination});
      const HirExprId argument = ref_argument(value, *hook, span);
      const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                            hir::HirCall{*hook, {slot, argument}});
      note_call_arguments(*hook, 0, {slot, argument}, span);
      out.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      return;
    }
  }
  if (effective_move && aggregate) {
    if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
      const hir::HirPlace moved_place = read->place;
      unit_.expr(value).data = hir::HirMove{moved_place};
    }
  }
  out.push_back(unit_.add_stmt(span, hir::HirAssign{destination, value}));
}

HirStmtId HirBuilder::build_variant_assignment(const hir::HirPlace& destination_in,
                                               HirExprId value, bool moving, Span span) {
  const TypeId type = place_type(destination_in);
  // Copy: interning pointer types below can reallocate the type table's storage.
  const TypeInfo info = types_.info(type);
  if (moving) {
    std::unordered_set<std::uint32_t> move_seen;
    if (!type_movable(type, move_seen)) {
      error(span, DiagId::SemaUnsupported,
            "cannot move-assign a variant whose payload is not movable");
      return {};
    }
  }
  hir::HirPlace source;
  bool source_is_move = moving;
  bool reuse_value_expr = false;
  if (!source_is_move && !is_place_value(value) &&
      (types_.is_struct(type) || types_.is_variant(type)) &&
      hook_for(type, true, false).has_value()) {
    // A prvalue source is a temporary: move from it rather than copying, so a variant
    // whose payload is move-only still has a derived move constructor for the transfer.
    source_is_move = true;
  }
  if (const auto* move = std::get_if<hir::HirMove>(&unit_.expr(value).data)) {
    source = move->place;
    source_is_move = true;
    reuse_value_expr = true;
  } else if (const auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
    source = read->place;
    reuse_value_expr = true;
  } else if (is_place_value(value)) {
    // A dereferenced or converted place is copied/moved through its constructor into a
    // statement temporary before reading the source tag and payloads.
    const LocalId temp = add_local(interner_.intern("$tmp_variant_assign"), type, false,
                                   false, span);
    const auto hook = hook_for(type, source_is_move, false);
    if (!hook.has_value()) {
      error(span, DiagId::SemaUnsupported,
            "this variant has no derived copy or move constructor");
      return {};
    }
    pending_stmts_.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{temp, zero_expr(type, span)}));
    const HirExprId slot = unit_.add_expr(
        types_.pointer_to(type), span,
        hir::HirAddressOf{hir::HirPlace{temp, {}}});
    const HirExprId argument = ref_argument(value, *hook, span);
    const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                          hir::HirCall{*hook, {slot, argument}});
    pending_stmts_.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
    source = hir::HirPlace{temp, {}};
  } else {
    // A prvalue construct becomes a statement-scoped temporary first: the assignment reads
    // the source tag and payloads more than once.
    const LocalId temp = add_local(interner_.intern("$tmp_variant_assign"), type, false,
                                   false, span);
    pending_stmts_.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
    source = hir::HirPlace{temp, {}};
  }
  // Compare the full place: runtime-indexed projections share a local but address
  // distinct slots, so the lossy place_key must not drive the self-move check.
  if (source_is_move && hir_detail::same_place(destination_in, source)) {
    error(span, DiagId::SemaUnsupported, "cannot move a value into itself");
    return {};
  }
  // A place copied into the tag/payload/release nodes would reuse the same index
  // expression under several parents (HIR is a tree), even when the index is a constant
  // literal; evaluating the index once is also the language semantics. Stabilize such
  // places to a pointer temporary.
  const auto needs_stabilizing = [&](const hir::HirPlace& place) {
    if (place_has_dynamic_projection(place)) return true;
    for (const hir::HirProjection& projection : place.projections) {
      if ((projection.kind == hir::HirProjection::Kind::Index ||
           projection.kind == hir::HirProjection::Kind::PtrIndex) &&
          projection.index.valid()) {
        return true;
      }
    }
    return false;
  };
  const auto stabilize_place = [&](const hir::HirPlace& place) {
    if (!needs_stabilizing(place)) return place;
    const TypeId place_t = place_type(place);
    const TypeId pointer_t = types_.pointer_to(place_t);
    const HirExprId address = unit_.add_expr(pointer_t, span, hir::HirAddressOf{place});
    const LocalId temp = add_local(interner_.intern("$tmp_variant_place"), pointer_t,
                                   false, false, span);
    pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{temp, address}));
    return hir::HirPlace{temp, {hir::HirProjection{
                                   hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  };
  const hir::HirPlace destination = stabilize_place(destination_in);
  if (reuse_value_expr && needs_stabilizing(source)) {
    source = stabilize_place(source);
    hir::HirExpr& source_expr = unit_.expr(value);
    if (auto* move = std::get_if<hir::HirMove>(&source_expr.data)) {
      move->place = source;
    } else if (auto* read = std::get_if<hir::HirPlaceRead>(&source_expr.data)) {
      read->place = source;
    }
  }
  const auto with_tag = [](hir::HirPlace place) {
    place.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantTag, HirExprId{}, 0});
    return place;
  };
  const auto with_payload = [](hir::HirPlace place, std::uint32_t alternative,
                               std::uint32_t slot) {
    place.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantPayload, HirExprId{}, alternative, slot});
    return place;
  };
  const auto tag_read = [&](const hir::HirPlace& place) {
    return unit_.add_expr(types_.int_type(), span,
                          hir::HirPlaceRead{with_tag(place)});
  };
  const auto read = [&](const hir::HirPlace& place, TypeId read_type) {
    return unit_.add_expr(read_type, span, hir::HirPlaceRead{place});
  };
  const auto condition_for = [&](std::uint32_t alternative) {
    const HirExprId tag = tag_read(source);
    const HirExprId constant =
        unit_.add_expr(types_.int_type(), span, hir::HirIntLiteral{alternative});
    return unit_.add_expr(types_.bool_type(), span,
                          hir::HirBinary{BinaryOp::Equal, tag, constant});
  };

  // Same alternative: assign the payload slots in place (S07.4.R07.5).
  HirStmtId same_alternatives = unit_.add_stmt(span, hir::HirBlock{});
  for (std::size_t alt = info.alternatives.size(); alt-- > 0;) {
    std::vector<HirStmtId> assigns;
    for (std::size_t slot = 0; slot < info.alternatives[alt].payload.size(); ++slot) {
      const TypeId payload_type = info.alternatives[alt].payload[slot];
      const hir::HirPlace payload_destination =
          with_payload(destination, static_cast<std::uint32_t>(alt),
                       static_cast<std::uint32_t>(slot));
      const hir::HirPlace payload_source =
          with_payload(source, static_cast<std::uint32_t>(alt),
                       static_cast<std::uint32_t>(slot));
      if (member_hooks_needed(payload_type, source_is_move, true)) {
        const std::optional<FuncId> hook =
            hook_for(payload_type, source_is_move, true);
        if (!hook.has_value()) {
          error(span, DiagId::SemaUnsupported,
                "this variant payload type has no derived assignment yet");
          continue;
        }
        const HirExprId slot_pointer =
            unit_.add_expr(types_.pointer_to(payload_type), span,
                           hir::HirAddressOf{payload_destination});
        const HirExprId argument =
            ref_argument(read(payload_source, payload_type), *hook, span);
        const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                              hir::HirCall{*hook, {slot_pointer, argument}});
        assigns.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      } else if (source_is_move) {
        const HirExprId moved =
            unit_.add_expr(payload_type, span, hir::HirMove{payload_source});
        assigns.push_back(unit_.add_stmt(
            span, hir::HirAssign{payload_destination, moved}));
      } else {
        assigns.push_back(unit_.add_stmt(
            span, hir::HirAssign{payload_destination,
                                 read(payload_source, payload_type)}));
      }
    }
    hir::HirBlock body;
    body.stmts = std::move(assigns);
    const HirStmtId body_id = unit_.add_stmt(span, std::move(body));
    same_alternatives = unit_.add_stmt(
        span, hir::HirIf{condition_for(static_cast<std::uint32_t>(alt)), body_id,
                         same_alternatives});
  }
  hir::HirBlock same_block;
  same_block.stmts.push_back(same_alternatives);

  // Different alternative: release the old active payload, then the derived copy/move
  // constructor builds the new payload in place.
  std::vector<HirStmtId> different;
  different.push_back(unit_.add_stmt(span, hir::HirRelease{destination}));
  if (const auto hook = hook_for(type, source_is_move, false)) {
    const HirExprId slot_pointer = unit_.add_expr(types_.pointer_to(type), span,
                                                  hir::HirAddressOf{destination});
    const HirExprId argument = ref_argument(read(source, type), *hook, span);
    const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                          hir::HirCall{*hook, {slot_pointer, argument}});
    different.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
  } else {
    error(span, DiagId::SemaUnsupported,
          "this variant has no derived copy or move constructor");
  }
  hir::HirBlock different_block;
  different_block.stmts = std::move(different);

  // Tags are read before the different-alternative branch destroys the old payload. The
  // caller's source expression is reused for the source tag so it is not orphaned.
  const HirExprId destination_tag = tag_read(destination);
  HirExprId source_tag;
  if (reuse_value_expr) {
    unit_.expr(value).type = types_.int_type();
    unit_.expr(value).span = span;
    unit_.expr(value).data = hir::HirPlaceRead{with_tag(source)};
    source_tag = value;
  } else {
    source_tag = tag_read(source);
  }
  const HirExprId same_condition = unit_.add_expr(
      types_.bool_type(), span,
      hir::HirBinary{BinaryOp::Equal, destination_tag, source_tag});
  const HirStmtId same_id = unit_.add_stmt(span, std::move(same_block));
  const HirStmtId different_id = unit_.add_stmt(span, std::move(different_block));
  return unit_.add_stmt(span, hir::HirIf{same_condition, same_id, different_id});
}

}  // namespace muc
