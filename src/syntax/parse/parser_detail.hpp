// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      shared token-classification helpers for the parser implementation files
// not:       Parser methods (see syntax/parse/parser.hpp)
// pass:      syntax (support)
// concept:   parser internals

#pragma once

#include <optional>
#include <string_view>

#include "syntax/ast/ast.hpp"
#include "syntax/lex/token.hpp"

namespace muc {
namespace parser_detail {

inline bool is_primitive_kind(TokenKind kind) noexcept {
  switch (kind) {
    case TokenKind::KwVoid:
    case TokenKind::KwBool:
    case TokenKind::KwByte:
    case TokenKind::KwChar:
    case TokenKind::KwShort:
    case TokenKind::KwUShort:
    case TokenKind::KwInt:
    case TokenKind::KwUInt:
    case TokenKind::KwLong:
    case TokenKind::KwULong:
    case TokenKind::KwFloat:
    case TokenKind::KwDouble:
    case TokenKind::KwUsize:
    case TokenKind::KwIsize: return true;
    default: return false;
  }
}

inline std::optional<ast::AssignOp> assign_op(TokenKind kind) {
  switch (kind) {
    case TokenKind::Equal: return ast::AssignOp::Assign;
    case TokenKind::PlusEqual: return ast::AssignOp::Add;
    case TokenKind::MinusEqual: return ast::AssignOp::Subtract;
    case TokenKind::StarEqual: return ast::AssignOp::Multiply;
    case TokenKind::SlashEqual: return ast::AssignOp::Divide;
    case TokenKind::PercentEqual: return ast::AssignOp::Remainder;
    case TokenKind::ShiftLeftEqual: return ast::AssignOp::ShiftLeft;
    case TokenKind::ShiftRightEqual: return ast::AssignOp::ShiftRight;
    case TokenKind::AmpersandEqual: return ast::AssignOp::BitAnd;
    case TokenKind::PipeEqual: return ast::AssignOp::BitOr;
    case TokenKind::CaretEqual: return ast::AssignOp::BitXor;
    default: return std::nullopt;
  }
}

inline std::optional<ast::BinaryOp> comparison_op(TokenKind kind) {
  switch (kind) {
    case TokenKind::Less: return ast::BinaryOp::Less;
    case TokenKind::LessEqual: return ast::BinaryOp::LessEqual;
    case TokenKind::Greater: return ast::BinaryOp::Greater;
    case TokenKind::GreaterEqual: return ast::BinaryOp::GreaterEqual;
    case TokenKind::EqualEqual: return ast::BinaryOp::Equal;
    case TokenKind::BangEqual: return ast::BinaryOp::NotEqual;
    default: return std::nullopt;
  }
}

inline const char* operator_symbol_text(TokenKind kind) {
  switch (kind) {
    case TokenKind::Plus: return "+";
    case TokenKind::Minus: return "-";
    case TokenKind::Star: return "*";
    case TokenKind::Slash: return "/";
    case TokenKind::Percent: return "%";
    case TokenKind::Ampersand: return "&";
    case TokenKind::Pipe: return "|";
    case TokenKind::Caret: return "^";
    case TokenKind::Tilde: return "~";
    case TokenKind::ShiftLeft: return "<<";
    case TokenKind::ShiftRight: return ">>";
    case TokenKind::EqualEqual: return "==";
    case TokenKind::BangEqual: return "!=";
    case TokenKind::Less: return "<";
    case TokenKind::LessEqual: return "<=";
    case TokenKind::Greater: return ">";
    case TokenKind::GreaterEqual: return ">=";
    case TokenKind::PlusEqual: return "+=";
    case TokenKind::MinusEqual: return "-=";
    case TokenKind::StarEqual: return "*=";
    case TokenKind::SlashEqual: return "/=";
    case TokenKind::PercentEqual: return "%=";
    case TokenKind::AmpersandEqual: return "&=";
    case TokenKind::PipeEqual: return "|=";
    case TokenKind::CaretEqual: return "^=";
    case TokenKind::ShiftLeftEqual: return "<<=";
    case TokenKind::ShiftRightEqual: return ">>=";
    case TokenKind::Equal: return "=";
    default: return nullptr;
  }
}

inline bool binary_operator_symbol(std::string_view symbol) {
  return symbol == "+" || symbol == "-" || symbol == "*" || symbol == "/" ||
         symbol == "%" || symbol == "&" || symbol == "|" || symbol == "^" ||
         symbol == "<<" || symbol == ">>" || symbol == "==" || symbol == "!=" ||
         symbol == "<" || symbol == "<=" || symbol == ">" || symbol == ">=";
}

}  // namespace parser_detail
}  // namespace muc
