// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the token vocabulary, token/trivia records, and token-kind names
// not:       scanning (syntax/lex/lexer.hpp) or keyword classification policy
// pass:      syntax
// concept:   token

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "source/span.hpp"

namespace muc {

// Hard keywords only. `delegate`, `step`, `with`, `type`, `align`, `sealed`, and `open` are
// contextual (S01.3) and stay Identifier tokens; the parser decides by position.
enum class TokenKind : std::uint16_t {
  EndOfFile,
  Identifier,
  IntegerLiteral,
  FloatLiteral,
  CharLiteral,
  StringLiteral,

  // keywords
  KwAnd,
  KwAs,
  KwAuto,
  KwBool,
  KwBreak,
  KwBuiltin,
  KwByte,
  KwCatch,
  KwChar,
  KwClass,
  KwConst,
  KwContinue,
  KwDouble,
  KwDynamic,
  KwElse,
  KwEnum,
  KwExport,
  KwExtend,
  KwExtern,
  KwFalse,
  KwFinal,
  KwFloat,
  KwFor,
  KwIf,
  KwImplicit,
  KwIn,
  KwInt,
  KwInterface,
  KwInternal,
  KwIs,
  KwIsize,
  KwLambda,
  KwLong,
  KwMatch,
  KwMove,
  KwNew,
  KwNoexcept,
  KwNot,
  KwNull,
  KwOr,
  KwOverride,
  KwPacked,
  KwPara,
  KwPrivate,
  KwPublic,
  KwRef,
  KwReturn,
  KwSelf,
  KwShared,
  KwShort,
  KwStatic,
  KwStruct,
  KwThrow,
  KwThis,
  KwTrue,
  KwTry,
  KwUInt,
  KwULong,
  KwUShort,
  KwUnion,
  KwUnit,
  KwUnsafe,
  KwUse,
  KwUsize,
  KwVariant,
  KwVirtual,
  KwVoid,
  KwWeak,
  KwWhile,

  // punctuators
  LParen,
  RParen,
  LBrace,
  RBrace,
  LBracket,
  RBracket,
  Semicolon,
  Comma,
  Dot,
  DotDot,
  DotDotEqual,
  Ellipsis,
  Colon,
  Arrow,
  FatArrow,
  Question,
  Hash,
  Plus,
  Minus,
  Star,
  Slash,
  Percent,
  Tilde,
  Ampersand,
  Pipe,
  Caret,
  Bang,
  Equal,
  EqualEqual,
  BangEqual,
  Less,
  LessEqual,
  Greater,
  GreaterEqual,
  ShiftLeft,
  ShiftRight,
  PlusEqual,
  MinusEqual,
  StarEqual,
  SlashEqual,
  PercentEqual,
  ShiftLeftEqual,
  ShiftRightEqual,
  AmpersandEqual,
  PipeEqual,
  CaretEqual,
  PlusPlus,
  MinusMinus,
};

enum class StringPrefix : std::uint8_t { None, C, B, Raw, F };
enum class IntSuffix : std::uint8_t { None, U, L, UL };

struct Token {
  TokenKind kind = TokenKind::EndOfFile;
  Span span;
  // Only meaningful for StringLiteral.
  StringPrefix prefix = StringPrefix::None;
  bool block_string = false;
  // The lexer already diagnosed an invalid escape inside this literal; lowering must not
  // report the same escape condition a second time.
  bool invalid_escape = false;
  // Filled by the lexer for the corresponding literal kinds.
  std::uint64_t int_value = 0;
  double float_value = 0.0;
  std::uint8_t char_value = 0;
  IntSuffix int_suffix = IntSuffix::None;  // suffix fixes the type; no context adaptation
  bool is_float32 = false;                 // `f`/`F` suffix
  // Non-zero when the token was selected from a `#if`/`#elif`/`#else` arm; 0 = unconditional.
  // Parser checks reject constructs split across arms (18 S18.4.R02.5-7).
  std::uint32_t directive_arm = 0;
};

enum class TriviaKind : std::uint8_t { LineComment, BlockComment };

struct Trivia {
  TriviaKind kind = TriviaKind::LineComment;
  Span span;
  // `// SAFETY: ...` and `/// # Safety ...`; the safety lint consumes these later (SS.1).
  bool safety = false;
  // The SAFETY marker is present but has no rationale after it (S06.1.R08/SS.1.R07).
  bool safety_empty = false;
  bool documentation = false;
};

struct TokenStream {
  FileId file;
  std::vector<Token> tokens;
  std::vector<Trivia> trivia;
  // Active `#if` arms whose selected content was empty (source span of the arm braces);
  // the parser rejects these in match arm lists (18 S18.4.R02).
  std::vector<Span> empty_directive_arms;
};

// Display name used in parser diagnostics: "'int'", "';'", "identifier", "integer literal".
[[nodiscard]] std::string_view token_kind_name(TokenKind kind) noexcept;

[[nodiscard]] bool is_keyword(TokenKind kind) noexcept;

// Returns the hard keyword spelling mapped to its kind, if any.
[[nodiscard]] std::optional<TokenKind> keyword_from(std::string_view text) noexcept;

}  // namespace muc
