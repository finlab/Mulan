// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the keyword table and token-kind display names
// not:       see syntax/lex/token.hpp
// pass:      syntax
// concept:   token

#include "syntax/lex/token.hpp"

#include <array>
#include <utility>

namespace muc {
namespace {

struct KeywordEntry {
  std::string_view text;
  TokenKind kind;
};

// Keep in sync with the keyword table in spec/lang_spec/zh/01-lexical.md §3 (S01.3.R01).
constexpr std::array<KeywordEntry, 69> kKeywords{{
    {"and", TokenKind::KwAnd},
    {"as", TokenKind::KwAs},
    {"auto", TokenKind::KwAuto},
    {"bool", TokenKind::KwBool},
    {"break", TokenKind::KwBreak},
    {"builtin", TokenKind::KwBuiltin},
    {"byte", TokenKind::KwByte},
    {"catch", TokenKind::KwCatch},
    {"char", TokenKind::KwChar},
    {"class", TokenKind::KwClass},
    {"const", TokenKind::KwConst},
    {"continue", TokenKind::KwContinue},
    {"double", TokenKind::KwDouble},
    {"dynamic", TokenKind::KwDynamic},
    {"else", TokenKind::KwElse},
    {"enum", TokenKind::KwEnum},
    {"export", TokenKind::KwExport},
    {"extend", TokenKind::KwExtend},
    {"extern", TokenKind::KwExtern},
    {"false", TokenKind::KwFalse},
    {"final", TokenKind::KwFinal},
    {"float", TokenKind::KwFloat},
    {"for", TokenKind::KwFor},
    {"if", TokenKind::KwIf},
    {"implicit", TokenKind::KwImplicit},
    {"in", TokenKind::KwIn},
    {"int", TokenKind::KwInt},
    {"interface", TokenKind::KwInterface},
    {"internal", TokenKind::KwInternal},
    {"is", TokenKind::KwIs},
    {"isize", TokenKind::KwIsize},
    {"lambda", TokenKind::KwLambda},
    {"long", TokenKind::KwLong},
    {"match", TokenKind::KwMatch},
    {"move", TokenKind::KwMove},
    {"new", TokenKind::KwNew},
    {"noexcept", TokenKind::KwNoexcept},
    {"not", TokenKind::KwNot},
    {"null", TokenKind::KwNull},
    {"or", TokenKind::KwOr},
    {"override", TokenKind::KwOverride},
    {"packed", TokenKind::KwPacked},
    {"para", TokenKind::KwPara},
    {"private", TokenKind::KwPrivate},
    {"public", TokenKind::KwPublic},
    {"ref", TokenKind::KwRef},
    {"return", TokenKind::KwReturn},
    {"Self", TokenKind::KwSelf},
    {"shared", TokenKind::KwShared},
    {"short", TokenKind::KwShort},
    {"static", TokenKind::KwStatic},
    {"struct", TokenKind::KwStruct},
    {"throw", TokenKind::KwThrow},
    {"this", TokenKind::KwThis},
    {"true", TokenKind::KwTrue},
    {"try", TokenKind::KwTry},
    {"uint", TokenKind::KwUInt},
    {"ulong", TokenKind::KwULong},
    {"union", TokenKind::KwUnion},
    {"unit", TokenKind::KwUnit},
    {"unsafe", TokenKind::KwUnsafe},
    {"use", TokenKind::KwUse},
    {"ushort", TokenKind::KwUShort},
    {"usize", TokenKind::KwUsize},
    {"variant", TokenKind::KwVariant},
    {"virtual", TokenKind::KwVirtual},
    {"void", TokenKind::KwVoid},
    {"weak", TokenKind::KwWeak},
    {"while", TokenKind::KwWhile},
}};

constexpr TokenKind kFirstKeyword = TokenKind::KwAnd;
constexpr TokenKind kLastKeyword = TokenKind::KwWhile;

}  // namespace

std::optional<TokenKind> keyword_from(std::string_view text) noexcept {
  for (const KeywordEntry& entry : kKeywords) {
    if (entry.text == text) return entry.kind;
  }
  return std::nullopt;
}

bool is_keyword(TokenKind kind) noexcept { return kind >= kFirstKeyword && kind <= kLastKeyword; }

std::string_view token_kind_name(TokenKind kind) noexcept {
  switch (kind) {
    case TokenKind::EndOfFile: return "end of file";
    case TokenKind::Identifier: return "identifier";
    case TokenKind::IntegerLiteral: return "integer literal";
    case TokenKind::FloatLiteral: return "float literal";
    case TokenKind::CharLiteral: return "character literal";
    case TokenKind::StringLiteral: return "string literal";

    case TokenKind::KwAnd: return "'and'";
    case TokenKind::KwAs: return "'as'";
    case TokenKind::KwAuto: return "'auto'";
    case TokenKind::KwBool: return "'bool'";
    case TokenKind::KwBreak: return "'break'";
    case TokenKind::KwBuiltin: return "'builtin'";
    case TokenKind::KwByte: return "'byte'";
    case TokenKind::KwCatch: return "'catch'";
    case TokenKind::KwChar: return "'char'";
    case TokenKind::KwClass: return "'class'";
    case TokenKind::KwConst: return "'const'";
    case TokenKind::KwContinue: return "'continue'";
    case TokenKind::KwDouble: return "'double'";
    case TokenKind::KwDynamic: return "'dynamic'";
    case TokenKind::KwElse: return "'else'";
    case TokenKind::KwEnum: return "'enum'";
    case TokenKind::KwExport: return "'export'";
    case TokenKind::KwExtend: return "'extend'";
    case TokenKind::KwExtern: return "'extern'";
    case TokenKind::KwFalse: return "'false'";
    case TokenKind::KwFinal: return "'final'";
    case TokenKind::KwFloat: return "'float'";
    case TokenKind::KwFor: return "'for'";
    case TokenKind::KwIf: return "'if'";
    case TokenKind::KwImplicit: return "'implicit'";
    case TokenKind::KwIn: return "'in'";
    case TokenKind::KwInt: return "'int'";
    case TokenKind::KwInterface: return "'interface'";
    case TokenKind::KwInternal: return "'internal'";
    case TokenKind::KwIs: return "'is'";
    case TokenKind::KwIsize: return "'isize'";
    case TokenKind::KwLambda: return "'lambda'";
    case TokenKind::KwLong: return "'long'";
    case TokenKind::KwMatch: return "'match'";
    case TokenKind::KwMove: return "'move'";
    case TokenKind::KwNew: return "'new'";
    case TokenKind::KwNoexcept: return "'noexcept'";
    case TokenKind::KwNot: return "'not'";
    case TokenKind::KwNull: return "'null'";
    case TokenKind::KwOr: return "'or'";
    case TokenKind::KwOverride: return "'override'";
    case TokenKind::KwPacked: return "'packed'";
    case TokenKind::KwPara: return "'para'";
    case TokenKind::KwPrivate: return "'private'";
    case TokenKind::KwPublic: return "'public'";
    case TokenKind::KwRef: return "'ref'";
    case TokenKind::KwReturn: return "'return'";
    case TokenKind::KwSelf: return "'Self'";
    case TokenKind::KwShared: return "'shared'";
    case TokenKind::KwShort: return "'short'";
    case TokenKind::KwStatic: return "'static'";
    case TokenKind::KwStruct: return "'struct'";
    case TokenKind::KwThrow: return "'throw'";
    case TokenKind::KwThis: return "'this'";
    case TokenKind::KwTrue: return "'true'";
    case TokenKind::KwTry: return "'try'";
    case TokenKind::KwUInt: return "'uint'";
    case TokenKind::KwULong: return "'ulong'";
    case TokenKind::KwUnion: return "'union'";
    case TokenKind::KwUnit: return "'unit'";
    case TokenKind::KwUnsafe: return "'unsafe'";
    case TokenKind::KwUse: return "'use'";
    case TokenKind::KwUShort: return "'ushort'";
    case TokenKind::KwUsize: return "'usize'";
    case TokenKind::KwVariant: return "'variant'";
    case TokenKind::KwVirtual: return "'virtual'";
    case TokenKind::KwVoid: return "'void'";
    case TokenKind::KwWeak: return "'weak'";
    case TokenKind::KwWhile: return "'while'";

    case TokenKind::LParen: return "'('";
    case TokenKind::RParen: return "')'";
    case TokenKind::LBrace: return "'{'";
    case TokenKind::RBrace: return "'}'";
    case TokenKind::LBracket: return "'['";
    case TokenKind::RBracket: return "']'";
    case TokenKind::Semicolon: return "';'";
    case TokenKind::Comma: return "','";
    case TokenKind::Dot: return "'.'";
    case TokenKind::DotDot: return "'..'";
    case TokenKind::DotDotEqual: return "'..='";
    case TokenKind::Ellipsis: return "'...'";
    case TokenKind::Colon: return "':'";
    case TokenKind::Arrow: return "'->'";
    case TokenKind::FatArrow: return "'=>'";
    case TokenKind::Question: return "'?'";
    case TokenKind::Hash: return "'#'";
    case TokenKind::Plus: return "'+'";
    case TokenKind::Minus: return "'-'";
    case TokenKind::Star: return "'*'";
    case TokenKind::Slash: return "'/'";
    case TokenKind::Percent: return "'%'";
    case TokenKind::Tilde: return "'~'";
    case TokenKind::Ampersand: return "'&'";
    case TokenKind::Pipe: return "'|'";
    case TokenKind::Caret: return "'^'";
    case TokenKind::Bang: return "'!'";
    case TokenKind::Equal: return "'='";
    case TokenKind::EqualEqual: return "'=='";
    case TokenKind::BangEqual: return "'!='";
    case TokenKind::Less: return "'<'";
    case TokenKind::LessEqual: return "'<='";
    case TokenKind::Greater: return "'>'";
    case TokenKind::GreaterEqual: return "'>='";
    case TokenKind::ShiftLeft: return "'<<'";
    case TokenKind::ShiftRight: return "'>>'";
    case TokenKind::PlusEqual: return "'+='";
    case TokenKind::MinusEqual: return "'-='";
    case TokenKind::StarEqual: return "'*='";
    case TokenKind::SlashEqual: return "'/='";
    case TokenKind::PercentEqual: return "'%='";
    case TokenKind::ShiftLeftEqual: return "'<<='";
    case TokenKind::ShiftRightEqual: return "'>>='";
    case TokenKind::AmpersandEqual: return "'&='";
    case TokenKind::PipeEqual: return "'|='";
    case TokenKind::CaretEqual: return "'^='";
    case TokenKind::PlusPlus: return "'++'";
    case TokenKind::MinusMinus: return "'--'";
  }
  return "unknown token";
}

}  // namespace muc
