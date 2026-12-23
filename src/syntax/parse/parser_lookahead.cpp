// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      lookahead predicates that disambiguate lambdas, generics, and declarations
// not:       actual parsing of the constructs they detect
// pass:      syntax
// concept:   parser lookahead

#include "syntax/parse/parser.hpp"
#include "syntax/parse/parser_detail.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "syntax/lex/lexer.hpp"

namespace muc {

using namespace parser_detail;

bool Parser::lambda_ahead() const {
  std::size_t start = pos_;
  if (at(TokenKind::LBracket)) {
    int bracket_depth = 0;
    for (; start < tokens_.tokens.size(); ++start) {
      const TokenKind kind = tokens_.tokens[start].kind;
      if (kind == TokenKind::LBracket) {
        ++bracket_depth;
      } else if (kind == TokenKind::RBracket) {
        if (--bracket_depth == 0) {
          ++start;
          break;
        }
      } else if (kind == TokenKind::EndOfFile) {
        return false;
      }
    }
    if (start >= tokens_.tokens.size() ||
        tokens_.tokens[start].kind != TokenKind::LParen) {
      return false;
    }
  } else if (!at(TokenKind::LParen)) {
    return false;
  }
  int depth = 0;
  for (std::size_t i = start; i < tokens_.tokens.size(); ++i) {
    const TokenKind kind = tokens_.tokens[i].kind;
    if (kind == TokenKind::LParen || kind == TokenKind::LBracket ||
        kind == TokenKind::LBrace) {
      ++depth;
    } else if (kind == TokenKind::RParen || kind == TokenKind::RBracket ||
               kind == TokenKind::RBrace) {
      --depth;
      if (depth == 0) {
        if (i + 1 < tokens_.tokens.size() &&
            tokens_.tokens[i + 1].kind == TokenKind::FatArrow) {
          return true;
        }
        // `(params) noexcept => ...` is a lambda as well.
        return i + 2 < tokens_.tokens.size() &&
               tokens_.tokens[i + 1].kind == TokenKind::KwNoexcept &&
               tokens_.tokens[i + 2].kind == TokenKind::FatArrow;
      }
    } else if (kind == TokenKind::EndOfFile) {
      return false;
    }
  }
  return false;
}

bool Parser::at_greater() const {
  return pending_greater_ > 0 || at(TokenKind::Greater) || at(TokenKind::ShiftRight);
}

bool Parser::generic_call_ahead() const {
  if (!at(TokenKind::Less)) return false;
  int depth = 0;
  for (std::size_t i = pos_; i < tokens_.tokens.size(); ++i) {
    const TokenKind kind = tokens_.tokens[i].kind;
    // Statements cannot appear inside a type-argument list; seeing one means this `<` is a
    // comparison whose matching `>` belongs to a later declaration.
    if (kind == TokenKind::RParen || kind == TokenKind::Semicolon ||
        kind == TokenKind::LBrace || kind == TokenKind::RBrace ||
        kind == TokenKind::Equal) {
      return false;
    }
    if (kind == TokenKind::Less) {
      ++depth;
    } else if (kind == TokenKind::Greater) {
      --depth;
    } else if (kind == TokenKind::ShiftRight) {
      depth -= 2;
    }
    if (depth <= 0) {
      return i + 1 < tokens_.tokens.size() &&
             tokens_.tokens[i + 1].kind == TokenKind::LParen;
    }
  }
  return false;
}

bool Parser::generic_type_access_ahead(std::size_t ahead) const {
  if (peek(ahead).kind != TokenKind::Less) return false;
  int depth = 0;
  for (std::size_t i = pos_ + ahead; i < tokens_.tokens.size(); ++i) {
    const TokenKind kind = tokens_.tokens[i].kind;
    if (kind == TokenKind::RParen || kind == TokenKind::Semicolon ||
        kind == TokenKind::LBrace || kind == TokenKind::RBrace ||
        kind == TokenKind::Equal) {
      return false;
    }
    if (kind == TokenKind::Less) {
      ++depth;
    } else if (kind == TokenKind::Greater) {
      --depth;
    } else if (kind == TokenKind::ShiftRight) {
      depth -= 2;
    }
    if (depth <= 0) {
      return i + 2 < tokens_.tokens.size() &&
             tokens_.tokens[i + 1].kind == TokenKind::Dot &&
             tokens_.tokens[i + 2].kind == TokenKind::Identifier;
    }
  }
  return false;
}

bool Parser::consume_greater() {
  if (pending_greater_ > 0) {
    --pending_greater_;
    return true;
  }
  if (match(TokenKind::Greater)) return true;
  if (at(TokenKind::ShiftRight)) {
    advance();
    pending_greater_ = 1;
    return true;
  }
  return false;
}

bool Parser::at_function_start() const {
  const TokenKind kind = peek().kind;
  // 'dynamic' starts a dynamic-interface type (`dynamic I`), which may be a top-level return type.
  return is_primitive_kind(kind) || kind == TokenKind::Identifier || kind == TokenKind::KwSelf ||
         kind == TokenKind::KwRef || kind == TokenKind::KwConst || kind == TokenKind::KwDynamic;
}
}  // namespace muc
