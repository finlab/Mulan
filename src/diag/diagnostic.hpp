// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      stable diagnostic IDs, severities, and the in-memory diagnostic record
// not:       collecting/rendering (diag/diagnostic_sink.hpp) or spans (source/span.hpp)
// pass:      diag onwards
// concept:   diagnostic

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "source/span.hpp"

namespace muc {

enum class Severity : std::uint8_t { Error, Warning, Note, Hint };

[[nodiscard]] std::string_view severity_name(Severity severity) noexcept;

// The public, greppable identifier is `DiagInfo::code`; tests and messages match on it.
// Adding an ID means adding a table row in diagnostic.cpp and updating Count last.
enum class DiagId : std::uint16_t {
  InvalidTarget,
  UnsupportedTarget,
  EhDisabled,
  CAbiType,
  AtomicUnsupported,
  DsoBoundary,
  DebugAssertInNoexcept,
  SourceNotFound,
  SourceIo,
  InternalError,
  LexInvalidCharacter,
  LexUnterminatedComment,
  LexUnterminatedLiteral,
  LexInvalidNumber,
  LexInvalidEscape,
  LexInvalidLiteral,
  LexInvalidEncoding,
  ParseExpectedToken,
  ParseUnexpectedToken,
  ParseNestingTooDeep,
  SemaUnknownName,
  SemaDuplicateName,
  SemaAmbiguous,
  SemaUnknownType,
  SemaTypeMismatch,
  SemaZeroSizePointerDiff,
  SemaInvalidOperand,
  SemaArgumentCount,
  SemaUnsupported,
  SemaThrowNull,
  SemaReturnType,
  SemaMissingInitializer,
  SemaLiteralRange,
  SemaNotConstant,
  SemaVoidValue,
  SemaConstAssignment,
  SemaLoopControl,
  SemaParaControl,
  SemaParaSectionType,
  SemaParaForResult,
  MatchArmNoValue,
  IfExprContext,
  IfExprNoValue,
  UnsafeValueContext,
  UnsafeValueMissing,
  SemaUnsafeRequired,
  UnsafeSafetyCommentMissing,
  UnsafeSafetyCommentEmpty,
  UnsafeFnSafetyDocMissing,
  SemaNonExhaustive,
  SemaConstMethod,
  SemaConstClassMember,
  SemaConstClassMutation,
  SemaThrowableNotConst,
  SemaPrivateAccess,
  SemaPromoteTarget,
  SemaPromotePointerSafe,
  SemaPromoteUnsafeNonPointer,
  SemaPromoteNoEffect,
  SemaPromoteConflict,
  SemaPromoteSafetyDocMissing,
  AssertBuiltinSignature,
  AssertAsValue,
  DirectiveError,
  MemIntrinsicViolation,
  HintLargeArrayCopy,
  HintUnionNoZeroValue,
  SemaCustomForRefUnsafe,
  SynthConstField,
  StructBodyless,
  ClassBase,
  ClassInherit,
  ClassLegacyModifier,
  ClassCtorSyntax,
  NamedArgNonCtor,
  NamedArgMismatch,
  BorrowEscape,
  BorrowRootMoved,
  NoCommonType,
  EnumValue,
  UnionReadUnsafe,
  RefLeftMoved,
  BorrowHandleMember,
  DynamicRefSafe,
  VariantPayloadRefEscape,
  RefReturnFromParamInMethod,
  RefReturnMultiRoot,
  RefReturnNoRoot,
  RefReturnMoveRef,
  RefReturnRoot,
  RefReturnAliasable,
  NothrowRequired,
  MemberInternal,
  InternalCrossLibrary,
  SignatureVisibilityLeak,
  SealedIfaceEvidence,
  ExtendOrphan,
  UnitFileOutsideLibrary,
  FlatUnitFile,
  UnitHeaderNameMismatch,
  UnitHeaderPosition,
  UnitNameInvalid,
  UnitDuplicate,
  UnitVisibilityUse,
  UseRelativeEscape,
  SyncPayloadNotSendable,
  ThreadCaptureNotSendable,
  ShareMutableNotSync,
  SyncGuardEscape,
  ThreadJoinRequired,
  PointerExplosionUnsafe,
  UnsafeUnused,
  IfaceOverrideFinal,
  IfaceFinalNoBody,
  FinalOutsideIfaceOverride,
  CatchAllRemoved,
  ThrowableRemoved,
  CatchTargetInvalid,
  ThrowNotThrowable,
  IfaceSingleRedeclare,
  IfaceMultiUnresolved,
  IfaceMixedRequiresOverride,
  IfaceOverrideInvalid,
  IfaceOverrideNonvirtual,
  IfaceExplicitCallTarget,
  UnsafeUnitVarMissing,
  UnsafeUnitVarType,
  UnsafeUnitVarAccess,
  UnitInitPosition,
  UnitInitForwardDependency,
  UnitInitParallel,
  UseFilesystemPath,
  LayoutTarget,
  LayoutDuplicate,
  AlignConst,
  AlignPow2,
  AlignRange,
  AlignNatural,
  PackedFieldUnsafe,
  PackedRef,
  AssertFalse,
  DirectiveMessage,
  WarnDirectiveWarning,
  NoteDirectiveHint,
  IfaceImplVisibility,
  CatchUnreachable,
  MatchSealedInexhaustive,
  MatchOpenNoElse,
  MatchNullMissing,
  MatchArmPosition,
  RecursiveTypeAlias,
  LambdaCaptureMissing,
  WarnCatchRethrowOnly,
  DefaultParamNonTrailing,
  DefaultParamNonConst,
  DefaultParamKind,
  DefaultParamContext,
  QuestionOnNonResult,
  QuestionErrorMismatch,
  QuestionOptionInResult,
  QuestionResultInOption,
  QuestionOutsideResultFn,
  SourceTooLarge,
  LexTooManyTokens,
  UnitLimit,
  LimitExceeded,
  Count,
};

struct DiagInfo {
  DiagId id;
  Severity severity;
  std::string_view code;
  std::string_view message;  // default message; callers may pass a more specific one
};

// INVARIANT: `id` has a table row; an out-of-range ID is an internal error.
[[nodiscard]] const DiagInfo& diag_info(DiagId id) noexcept;

struct Diagnostic {
  DiagId id = DiagId::InternalError;
  Severity severity = Severity::Error;
  std::string message;
  std::optional<Span> primary;
  std::vector<Span> secondary;
  std::vector<std::string> notes;
  std::optional<std::string> help;
};

// Severity and the default message come from the registry; a non-empty `message` overrides it.
[[nodiscard]] Diagnostic make_diagnostic(DiagId id, std::string message = {});

}  // namespace muc
