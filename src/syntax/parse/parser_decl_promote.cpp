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

  if (at(TokenKind::LBrace)) {
    error(peek(), DiagId::SemaPromoteTarget,
          "'promote' selections '{...}' are not supported; the promoted set is the field "
          "type's public methods (or all public members with 'all')");
    skip_statement();
    return false;
  }

  if (!expect(TokenKind::Semicolon, "';'")) return false;
  promotes.push_back(std::move(declaration));
  return true;
}

}  // namespace muc
