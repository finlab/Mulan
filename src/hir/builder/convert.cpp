// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      implicit conversion and default-value synthesis
// not:       argument passing and reference handling
// pass:      sema → hir
// concept:   expression conversion

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

HirExprId HirBuilder::make_error(Span span) {
  return unit_.add_expr(types_.error_type(), span, hir::HirError{});
}

HirExprId HirBuilder::default_field_value(TypeId type, Span span) {
  if (const auto ctor = default_constructor_for(type, span); ctor.has_value()) {
    return unit_.add_expr(type, span, hir::HirConstruct{*ctor, {}});
  }
  if (types_.valid(type) && types_.kind(type) == TypeKind::Array) {
    // Array elements receive the same default initialization as a struct field.
    const auto& array = types_.info(type);
    std::vector<HirExprId> elements;
    elements.reserve(static_cast<std::size_t>(array.length));
    for (std::uint64_t i = 0; i < array.length; ++i) {
      elements.push_back(default_field_value(array.element, span));
    }
    return unit_.add_expr(type, span, hir::HirArrayLiteral{std::move(elements)});
  }
  return zero_expr(type, span);
}

HirExprId HirBuilder::zero_expr(TypeId type, Span span) {
  if (types_.valid(type) && types_.kind(type) == TypeKind::Struct) {
    if (dtor_ids_.contains(type.value())) {
      // A manually managed struct's fields are the destructor's responsibility; zeroing the
      // whole value avoids field-wise releases running on an uninitialized temporary.
      return unit_.add_expr(type, span, hir::HirZero{});
    }
    const TypeInfo& info = types_.info(type);
    std::vector<HirExprId> fields;
    fields.reserve(info.fields.size());
    for (const StructField& field : info.fields) {
      fields.push_back(zero_expr(field.type, span));
    }
    return unit_.add_expr(type, span, hir::HirStructLiteral{std::move(fields)});
  }
  return unit_.add_expr(type, span, hir::HirZero{});
}

bool HirBuilder::convert_to(HirExprId& value, TypeId expected) {
  if (!value.valid() || !expected.valid()) return true;
  const TypeId actual = unit_.expr(value).type;
  if (actual == expected || types_.is_error(actual) || types_.is_error(expected)) return true;
  // A string literal initializes a `char[N]`: copy the bytes, append NUL, zero the rest.
  if (actual == string_type_ && types_.kind(expected) == TypeKind::Array &&
      types_.info(expected).element == types_.char_type()) {
    if (std::get_if<hir::HirStringLiteral>(&unit_.expr(value).data) == nullptr) return false;
    std::string bytes(interner_.view(
        std::get<hir::HirStringLiteral>(unit_.expr(value).data).value));
    const std::uint32_t length = types_.info(expected).length;
    std::vector<HirExprId> elements;
    elements.reserve(length);
    const Span span = unit_.expr(value).span;
    for (std::uint32_t i = 0; i < length; ++i) {
      const std::uint8_t byte =
          i < bytes.size() ? static_cast<std::uint8_t>(bytes[i]) : std::uint8_t{0};
      elements.push_back(unit_.add_expr(types_.char_type(), span,
                                        hir::HirCharLiteral{byte}));
    }
    hir::HirExpr& node = unit_.expr(value);
    node.type = expected;
    node.data = hir::HirArrayLiteral{std::move(elements)};
    return true;
  }
  if ((types_.is_dynamic_interface(expected) || types_.is_interface(expected)) &&
      (types_.is_dynamic_interface(actual) || types_.is_interface(actual))) {
    const TypeId target_base = types_.unqualified(expected);
    const TypeId source_base = types_.unqualified(actual);
    const TypeId target = types_.is_dynamic_interface(target_base)
                              ? types_.info(target_base).element
                              : target_base;
    const TypeId source = types_.is_dynamic_interface(source_base)
                              ? types_.info(source_base).element
                              : source_base;
    if (actual == expected) return true;
    std::vector<TypeId> supers;
    collect_supers(source, supers);
    if (source != target &&
        std::find(supers.begin(), supers.end(), target) == supers.end()) {
      return false;
    }
    const Span span = unit_.expr(value).span;
    value = unit_.add_expr(expected, span, hir::HirDynamicUpcast{value, target});
    return true;
  }
  if (types_.is_dynamic_interface(expected) || types_.is_interface(expected)) {
    const TypeId expected_base = types_.unqualified(expected);
    const TypeId interface_type = types_.is_dynamic_interface(expected_base)
                                      ? types_.info(expected_base).element
                                      : expected_base;
    const auto found = class_interfaces_.find(actual.value());
    if (!types_.is_class(actual) || found == class_interfaces_.end() ||
        std::find(found->second.begin(), found->second.end(), interface_type) ==
            found->second.end()) {
      return false;
    }
    const std::vector<InterfaceSig>* signatures =
        dispatchable_signatures(interface_type);
    if (signatures == nullptr) return false;
    const Span span = unit_.expr(value).span;
    std::vector<FuncId> methods;
    for (const InterfaceSig& signature : *signatures) {
      if (signature.is_operator) {
        const auto operators =
            operator_ids_.find(method_key(actual, signature.operator_symbol));
        if (operators == operator_ids_.end()) return false;
        bool found_match = false;
        for (FuncId candidate : operators->second) {
          const hir::HirFunction& function = unit_.function(candidate);
          if (function.params.size() != signature.params.size() + 1) continue;
          bool matches = function.is_const_method == signature.is_const &&
                         function.returns_ref == signature.returns_ref;
          for (std::size_t i = 0; matches && i < signature.params.size(); ++i) {
            const TypeId required = signature.params[i] == types_.self_type()
                                        ? actual
                                        : signature.params[i];
            const hir::HirLocal& parameter =
                function.locals[function.params[i + 1].value()];
            const TypeId value_type =
                parameter.is_ref && types_.is_pointer(parameter.type)
                    ? types_.info(parameter.type).element
                    : parameter.type;
            matches = value_type == required;
          }
          if (matches) {
            methods.push_back(candidate);
            found_match = true;
            break;
          }
        }
        if (!found_match) return false;
        continue;
      }
      const std::uint64_t method_key_value = method_key(actual, signature.name);
      if (is_extension_method(method_key_value)) return false;
      const auto method = method_ids_.find(method_key_value);
      if (method == method_ids_.end()) return false;
      methods.push_back(method->second);
    }
    value = unit_.add_expr(expected, span,
                           hir::HirMakeDynamic{value, std::move(methods)});
    return true;
  }
  if (types_.is_delegate(expected) && types_.is_function_pointer(actual)) {
    const TypeInfo& source = types_.info(actual);
    const TypeInfo& target = types_.info(expected);
    bool same = source.element == target.element &&
                source.fields.size() == target.fields.size();
    for (std::size_t i = 0; same && i < source.fields.size(); ++i) {
      same = source.fields[i].type == target.fields[i].type;
    }
    if (!same) return false;
    const auto* function_value =
        std::get_if<hir::HirFunctionValue>(&unit_.expr(value).data);
    if (function_value == nullptr) {
      error(unit_.expr(value).span, DiagId::SemaUnsupported,
            "converting a function pointer to delegate needs a named function");
      return false;
    }
    const Span span = unit_.expr(value).span;
    value = unit_.add_expr(
        expected, span, hir::HirMakeDelegate{value, function_value->function});
    return true;
  }
  if (!types_.implicitly_convertible(actual, expected)) return false;
  const Span span = unit_.expr(value).span;
  value = unit_.add_expr(expected, span, hir::HirConvert{value});
  return true;
}
}  // namespace muc
