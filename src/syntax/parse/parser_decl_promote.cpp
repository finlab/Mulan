// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      `promote` member declarations (03 S03.2.R03)
// not:       other aggregate members or type bodies
// pass:      syntax
// concept:   field member promotion

#include "syntax/parse/parser.hpp"

#include <string>
#include <utility>
#include <vector>

#include "syntax/parse/parser_detail.hpp"

namespace muc {

using namespace parser_detail;

bool Parser::parse_promote_decl(std::vector<ast::PromoteDecl>& promotes,
                                bool is_private, bool is_unsafe, Span start) {
  ast::PromoteDecl declaration;
  declaration.span = start;
  declaration.unsafe_span = start;
  declaration.is_unsafe = is_unsafe;
  if (is_private) {
    error(peek(), DiagId::SemaPromoteTarget,
          "'promote' must be declared in a public section; it is public by nature");
  }

  advance();  // 'promote'

  // `all` is contextual only when followed by the target field name (or its `*` marker);
  // `promote all;` promotes a field literally named `all`.
  if (at(TokenKind::Identifier) && token_text(peek()) == "all" &&
      (peek(1).kind == TokenKind::Identifier || peek(1).kind == TokenKind::Star)) {
    declaration.is_all = true;
    advance();
  }

  // Pointer targets are written `*field`; the marker is required for pointer fields and
  // rejected on non-pointer fields (03 S03.2.R03.2).
  if (match(TokenKind::Star)) declaration.is_pointer_target = true;

  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken,
          "expected the field name after 'promote'");
    return false;
  }
  declaration.field = intern(advance());

  bool saw_delta = false;
  if (match(TokenKind::LBrace)) {
    declaration.has_selection = true;
    if (at(TokenKind::RBrace)) {
      error(peek(), DiagId::SemaPromoteTarget, "promote selection cannot be empty");
      advance();
      return false;
    }
    while (!at(TokenKind::RBrace) && !at_end()) {
      ast::PromoteItem item;
      item.span = peek().span;
      if (match(TokenKind::Plus)) {
        saw_delta = true;
        item.kind = ast::PromoteItemKind::Add;
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken, "expected a member name after '+'");
          skip_statement();
          return false;
        }
        item.name = intern(advance());
      } else if (match(TokenKind::Minus)) {
        saw_delta = true;
        item.kind = ast::PromoteItemKind::Remove;
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken, "expected a member name after '-'");
          skip_statement();
          return false;
        }
        item.name = intern(advance());
      } else if (match(TokenKind::Equal)) {
        saw_delta = true;
        item.from_equal = true;
        if (at(TokenKind::KwThis)) {
          advance();
          if (!expect(TokenKind::Dot, "'.'")) {
            skip_statement();
            return false;
          }
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken,
                  "expected a member name after 'this.'");
            skip_statement();
            return false;
          }
          item.kind = ast::PromoteItemKind::ThisClaim;
          item.name = intern(advance());
        } else if (at(TokenKind::Identifier)) {
          item.kind = ast::PromoteItemKind::FieldClaim;
          item.field = intern(advance());
          if (!expect(TokenKind::Dot, "'.'")) {
            skip_statement();
            return false;
          }
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken,
                  "expected a member name after the field path");
            skip_statement();
            return false;
          }
          item.name = intern(advance());
        } else {
          error(peek(), DiagId::ParseExpectedToken,
                "expected 'this.' or a field path after '='");
          skip_statement();
          return false;
        }
      } else if (at(TokenKind::KwThis)) {
        // Absolute whitelist path without '='.
        advance();
        if (!expect(TokenKind::Dot, "'.'")) {
          skip_statement();
          return false;
        }
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken,
                "expected a member name after 'this.'");
          skip_statement();
          return false;
        }
        item.kind = ast::PromoteItemKind::ThisClaim;
        item.name = intern(advance());
      } else if (at(TokenKind::Identifier)) {
        const InternedString first = intern(advance());
        if (match(TokenKind::Dot)) {
          item.kind = ast::PromoteItemKind::FieldClaim;
          item.field = first;
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken,
                  "expected a member name after the field path");
            skip_statement();
            return false;
          }
          item.name = intern(advance());
        } else {
          item.kind = ast::PromoteItemKind::Name;
          item.name = first;
        }
      } else {
        error(peek(), DiagId::ParseExpectedToken,
              "expected a member name, '+', '-', '=' or a field path in 'promote'");
        skip_statement();
        return false;
      }
      declaration.items.push_back(std::move(item));
      if (!match(TokenKind::Comma)) break;
    }
    if (!expect(TokenKind::RBrace, "'}'")) return false;
  }

  declaration.is_incremental = declaration.is_all || saw_delta;
  const bool all_with_absolute =
      declaration.is_all && declaration.has_selection && !saw_delta;
  if (all_with_absolute) {
    // One precise diagnostic; do not also complain about the absolute entries.
    error(declaration.span, DiagId::SemaPromoteTarget,
          "'promote all' cannot be combined with an absolute selection; "
          "use '+'/'-'/'=' or omit the selection");
  } else if (declaration.is_incremental) {
    for (const ast::PromoteItem& item : declaration.items) {
      if (item.kind == ast::PromoteItemKind::Name) {
        error(item.span, DiagId::SemaPromoteTarget,
              "bare member names are only allowed in an absolute promote selection; "
              "use '+name' in an incremental selection");
      } else if ((item.kind == ast::PromoteItemKind::ThisClaim ||
                  item.kind == ast::PromoteItemKind::FieldClaim) &&
                 !item.from_equal) {
        error(item.span, DiagId::SemaPromoteTarget,
              "a path claim in an incremental promote selection requires '='");
      }
    }
  } else {
    for (const ast::PromoteItem& item : declaration.items) {
      if (item.kind == ast::PromoteItemKind::Add ||
          item.kind == ast::PromoteItemKind::Remove || item.from_equal) {
        error(item.span, DiagId::SemaPromoteTarget,
              "'+'/'-'/'=' are only allowed in an incremental promote selection");
      }
    }
  }

  if (!expect(TokenKind::Semicolon, "';'")) return false;
  promotes.push_back(std::move(declaration));
  return true;
}

}  // namespace muc
