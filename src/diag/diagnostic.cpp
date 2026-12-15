// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the diagnostic ID registry and Diagnostic construction
// not:       see diag/diagnostic.hpp
// pass:      diag onwards
// concept:   diagnostic

#include "diag/diagnostic.hpp"

#include <cassert>
#include <cstddef>
#include <utility>

namespace muc {
namespace {

constexpr DiagInfo kDiagnostics[] = {
    {DiagId::InvalidTarget, Severity::Error, "E_INVALID_TARGET", "invalid target triple"},
    {DiagId::UnsupportedTarget, Severity::Error, "E_UNSUPPORTED_TARGET", "unsupported target"},
    {DiagId::EhDisabled, Severity::Error, "E_EH_DISABLED",
     "exceptions are disabled for this target"},
    {DiagId::CAbiType, Severity::Error, "E_C_ABI_TYPE", "type is not C ABI compatible"},
    {DiagId::AtomicUnsupported, Severity::Error, "E_ATOMIC_UNSUPPORTED",
     "atomic width is not supported on this target"},
    {DiagId::DsoBoundary, Severity::Error, "E_DSO_BOUNDARY",
     "operation crosses a dynamic library boundary"},
    {DiagId::DebugAssertInNoexcept, Severity::Error, "E_DEBUG_ASSERT_IN_NOEXCEPT",
     "'debug_assert' is not allowed in a 'noexcept' function"},
    {DiagId::SourceNotFound, Severity::Error, "E_SOURCE_NOT_FOUND", "source file not found"},
    {DiagId::SourceIo, Severity::Error, "E_SOURCE_IO", "cannot read source file"},
    {DiagId::WarningDirective, Severity::Warning, "W_WARNING_DIRECTIVE", "warning"},
    {DiagId::HintDirective, Severity::Hint, "H_HINT_DIRECTIVE", "hint"},
    {DiagId::AssertFailed, Severity::Error, "E_ASSERT_FAILED", "assertion failed"},
    {DiagId::InternalError, Severity::Error, "E_INTERNAL", "internal compiler error"},
    {DiagId::LexInvalidCharacter, Severity::Error, "E_LEX_INVALID_CHARACTER",
     "invalid character in source"},
    {DiagId::LexUnterminatedComment, Severity::Error, "E_LEX_UNTERMINATED_COMMENT",
     "unterminated block comment"},
    {DiagId::LexUnterminatedLiteral, Severity::Error, "E_LEX_UNTERMINATED_LITERAL",
     "unterminated literal"},
    {DiagId::LexInvalidNumber, Severity::Error, "E_LEX_INVALID_NUMBER",
     "invalid number literal"},
    {DiagId::LexInvalidEscape, Severity::Error, "E_LEX_INVALID_ESCAPE", "invalid escape sequence"},
    {DiagId::LexInvalidLiteral, Severity::Error, "E_LEX_INVALID_LITERAL", "invalid literal"},
    {DiagId::LexInvalidEncoding, Severity::Error, "E_LEX_INVALID_ENCODING",
     "source is not valid UTF-8"},
    {DiagId::ParseExpectedToken, Severity::Error, "E_PARSE_EXPECTED_TOKEN",
     "unexpected token"},
    {DiagId::ParseUnexpectedToken, Severity::Error, "E_PARSE_UNEXPECTED_TOKEN",
     "unexpected token"},
    {DiagId::ParseNestingTooDeep, Severity::Error, "E_PARSE_NESTING_TOO_DEEP",
     "nesting exceeds the 48-level limit"},
    {DiagId::SemaUnknownName, Severity::Error, "E_SEMA_UNKNOWN_NAME", "unknown name"},
    {DiagId::SemaDuplicateName, Severity::Error, "E_SEMA_DUPLICATE_NAME",
     "duplicate declaration"},
    {DiagId::SemaUnknownType, Severity::Error, "E_SEMA_UNKNOWN_TYPE", "unknown type"},
    {DiagId::SemaTypeMismatch, Severity::Error, "E_SEMA_TYPE_MISMATCH", "type mismatch"},
    {DiagId::SemaZeroSizePointerDiff, Severity::Error, "E_SEMA_ZST_POINTER_DIFF",
     "pointer subtraction requires a non-zero-sized pointee"},
    {DiagId::SemaInvalidOperand, Severity::Error, "E_SEMA_INVALID_OPERAND",
     "invalid operand type"},
    {DiagId::SemaArgumentCount, Severity::Error, "E_SEMA_ARGUMENT_COUNT",
     "wrong number of arguments"},
    {DiagId::SemaUnsupported, Severity::Error, "E_SEMA_UNSUPPORTED", "not supported yet"},
    {DiagId::SemaThrowNull, Severity::Error, "E_THROW_NULL",
     "'throw null' is not allowed; throw a concrete error object"},
    {DiagId::SemaReturnType, Severity::Error, "E_SEMA_RETURN_TYPE", "return type mismatch"},
    {DiagId::SemaMissingInitializer, Severity::Error, "E_SEMA_MISSING_INITIALIZER",
     "missing initializer"},
    {DiagId::SemaLiteralRange, Severity::Error, "E_SEMA_LITERAL_RANGE",
     "integer literal is out of range"},
    {DiagId::SemaNotConstant, Severity::Error, "E_SEMA_NOT_CONSTANT",
     "expected a constant expression"},
    {DiagId::SemaVoidValue, Severity::Error, "E_SEMA_VOID_VALUE", "void cannot be used here"},
    {DiagId::SemaConstAssignment, Severity::Error, "E_SEMA_CONST_ASSIGNMENT",
     "cannot assign to a const local"},
    {DiagId::SemaLoopControl, Severity::Error, "E_SEMA_LOOP_CONTROL",
     "loop control outside a loop"},
    {DiagId::SemaParaControl, Severity::Error, "E_SEMA_PARA_CONTROL",
     "control flow leaving a para section"},
    {DiagId::SemaParaSectionType, Severity::Error, "E_PARA_SECTION_TYPE",
     "para expression sections need a common non-void type"},
    {DiagId::SemaParaForResult, Severity::Error, "E_PARA_FOR_RESULT",
     "para for expression body needs a non-void value"},
    {DiagId::SemaUnsafeRequired, Severity::Error, "E_SEMA_UNSAFE_REQUIRED",
     "operation requires an unsafe block"},
    {DiagId::UnsafeSafetyCommentMissing, Severity::Error, "E_UNSAFE_SAFETY_COMMENT_MISSING",
     "unsafe block requires a non-empty // SAFETY: comment"},
    {DiagId::UnsafeSafetyCommentEmpty, Severity::Error, "E_UNSAFE_SAFETY_COMMENT_EMPTY",
     "unsafe block's // SAFETY: comment must state why the preconditions hold"},
    {DiagId::UnsafeFnSafetyDocMissing, Severity::Error, "E_UNSAFE_FN_SAFETY_DOC_MISSING",
     "unsafe function declaration requires a '/// # Safety' doc comment"},
    {DiagId::SemaNonExhaustive, Severity::Error, "E_SEMA_NON_EXHAUSTIVE",
     "match is not exhaustive"},
    {DiagId::SemaConstMethod, Severity::Error, "E_SEMA_CONST_METHOD",
     "const method cannot modify the receiver"},
    {DiagId::SemaConstClassMember, Severity::Error, "E_CONST_CLASS_MEMBER",
     "const class/struct requires public instance fields and methods to be const"},
    {DiagId::SemaConstClassMutation, Severity::Error, "E_CONST_CLASS_MUTATION",
     "const class/struct instance is read-only after construction"},
    {DiagId::SemaThrowableNotConst, Severity::Error, "E_THROWABLE_NOT_CONST",
     "a concrete exception must be declared as a const class"},
    {DiagId::SemaPrivateAccess, Severity::Error, "E_SEMA_PRIVATE_ACCESS",
     "cannot access a private member"},
    {DiagId::SemaPromoteTarget, Severity::Error, "E_PROMOTE_TARGET",
     "invalid promote declaration"},
    {DiagId::SemaPromotePointerSafe, Severity::Error, "E_PROMOTE_POINTER_SAFE",
     "a pointer field requires 'unsafe promote *p'"},
    {DiagId::SemaPromoteUnsafeNonPointer, Severity::Error,
     "E_PROMOTE_UNSAFE_NON_POINTER", "'unsafe promote' requires a pointer field"},
    {DiagId::SemaPromoteNoEffect, Severity::Error, "E_PROMOTE_NO_EFFECT",
     "promote declaration promotes no member"},
    {DiagId::SemaPromoteConflict, Severity::Error, "E_PROMOTE_CONFLICT",
     "promote name conflict"},
    {DiagId::SemaPromoteSafetyDocMissing, Severity::Error,
     "E_PROMOTE_SAFETY_DOC_MISSING",
     "'unsafe promote *p' requires a '/// # Safety' doc comment"},
    {DiagId::AssertBuiltinSignature, Severity::Error, "E_ASSERT_BUILTIN_SIGNATURE",
     "assert builtin signature mismatch"},
    {DiagId::AssertAsValue, Severity::Error, "E_ASSERT_AS_VALUE",
     "assert cannot be used as a value"},
    {DiagId::DirectiveError, Severity::Error, "E_DIRECTIVE", "invalid directive"},
    {DiagId::MemIntrinsicViolation, Severity::Error, "E_MEM_INTRINSIC",
     "invalid memory intrinsic call"},
    {DiagId::HintLargeArrayCopy, Severity::Hint, "H_LARGE_ARRAY_COPY",
     "copying a large static array"},
    {DiagId::HintUnionNoZeroValue, Severity::Hint, "H_UNION_NO_ZERO_VALUE",
     "union has no valid zero-valued member representation"},
    {DiagId::SemaCustomForRefUnsafe, Severity::Error, "E_CUSTOM_FOR_REF_UNSAFE",
     "a borrowed for-in over a custom container requires a borrow guard or 'unsafe'"},
};

static_assert(sizeof(kDiagnostics) / sizeof(kDiagnostics[0]) ==
              static_cast<std::size_t>(DiagId::Count));

}  // namespace

std::string_view severity_name(Severity severity) noexcept {
  switch (severity) {
    case Severity::Error: return "error";
    case Severity::Warning: return "warning";
    case Severity::Note: return "note";
    case Severity::Hint: return "hint";
  }
  return "unknown";
}

const DiagInfo& diag_info(DiagId id) noexcept {
  const auto index = static_cast<std::size_t>(id);
  assert(index < sizeof(kDiagnostics) / sizeof(kDiagnostics[0]));
  return kDiagnostics[index];
}

Diagnostic make_diagnostic(DiagId id, std::string message) {
  const DiagInfo& info = diag_info(id);
  Diagnostic diagnostic;
  diagnostic.id = id;
  diagnostic.severity = info.severity;
  diagnostic.message = message.empty() ? std::string(info.message) : std::move(message);
  return diagnostic;
}

}  // namespace muc
