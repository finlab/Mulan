// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      statement parsing and safety-comment checks
// not:       match and for-in statement parsing
// pass:      syntax
// concept:   statements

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

ast::Stmt* Parser::parse_statement() {
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  switch (peek().kind) {
    case TokenKind::LBrace: {
      const bool saved_elision = allow_trailing_semicolon_elision_;
      allow_trailing_semicolon_elision_ = false;
      ast::BlockStmt* block = parse_block();
      allow_trailing_semicolon_elision_ = saved_elision;
      return block;
    }
    case TokenKind::Semicolon: {
      const Token& token = advance();
      // A standalone `;` is not a statement (05 S05.1.R01.2); `for` header clauses are
      // parsed separately, so they are unaffected.
      error(token, DiagId::SemaUnsupported, "empty statement ';' is not supported");
      return program_.make<ast::EmptyStmt>(token.span);
    }
    case TokenKind::KwReturn: return parse_return_statement();
    case TokenKind::KwIf:
      if (value_block_context_ && if_expression_ends_block()) {
        const Span start = peek().span;
        ast::Expr* expr = parse_if_expression();
        if (expr == nullptr) return nullptr;
        if (!expect_statement_semicolon()) return nullptr;
        return program_.make<ast::ExprStmt>(finish(start), expr);
      }
      return parse_if_statement();
    case TokenKind::KwWhile: return parse_while_statement();
    case TokenKind::KwFor:
      return peek(1).kind == TokenKind::LParen ? parse_for_statement()
                                               : parse_for_in_statement();
    case TokenKind::KwUnsafe: return parse_unsafe_statement();
    case TokenKind::KwMatch:
      if (value_block_context_ && keyword_construct_ends_block()) {
        return parse_expr_statement();
      }
      return parse_match_statement();
    case TokenKind::KwBreak: {
      const Span start = peek().span;
      advance();
      if (!expect_statement_semicolon()) return nullptr;
      return program_.make<ast::BreakStmt>(finish(start));
    }
    case TokenKind::KwContinue: {
      const Span start = peek().span;
      advance();
      if (!expect_statement_semicolon()) return nullptr;
      return program_.make<ast::ContinueStmt>(finish(start));
    }
    case TokenKind::KwTry: return parse_try_statement();
    case TokenKind::KwThrow: return parse_throw_statement();
    case TokenKind::KwPara:
      if (para_postfix_expression_ahead() ||
          (value_block_context_ && keyword_construct_ends_block())) {
        return parse_expr_statement();
      }
      return parse_para_statement();
    case TokenKind::KwStatic:
      error(peek(), DiagId::SemaUnsupported,
            "'static' has been removed: local variables do not need it");
      skip_statement();
      return nullptr;
    case TokenKind::Hash:
      error(peek(), DiagId::ParseUnexpectedToken,
            "statement is not implemented yet: " + std::string(token_kind_name(peek().kind)));
      skip_statement();
      return nullptr;
    default: break;
  }
  // `lock` is a contextual keyword: only `lock { ... }` at statement position.
  if (at(TokenKind::Identifier) && token_text(peek()) == "lock" &&
      peek(1).kind == TokenKind::LBrace) {
    return parse_lock_statement();
  }
  // `type T = ...` is a unit-scope declaration; it is not a statement (05/02).
  if (at(TokenKind::Identifier) && token_text(peek()) == "type" &&
      peek(1).kind == TokenKind::Identifier && peek(2).kind == TokenKind::Equal) {
    error(peek(), DiagId::SemaUnsupported,
          "type aliases must be declared at unit scope");
    skip_statement();
    return nullptr;
  }
  if (at_decl_statement()) return parse_decl_statement();
  return parse_expr_statement();
}

bool Parser::expect_statement_semicolon() {
  if (match(TokenKind::Semicolon)) return true;
  if (allow_trailing_semicolon_elision_ && at(TokenKind::RBrace)) return true;
  return expect(TokenKind::Semicolon, "';'");
}

bool Parser::para_postfix_expression_ahead() const {
  if (peek().kind != TokenKind::KwPara) return false;
  if (peek(1).kind != TokenKind::LBrace) return false;
  int depth = 0;
  bool started = false;
  std::size_t after = tokens_.tokens.size();
  for (std::size_t i = pos_ + 1; i < tokens_.tokens.size(); ++i) {
    const TokenKind kind = tokens_.tokens[i].kind;
    if (kind == TokenKind::LBrace) {
      ++depth;
      started = true;
    } else if (kind == TokenKind::RBrace) {
      --depth;
      if (started && depth == 0) {
        after = i + 1;
        break;
      }
    } else if (kind == TokenKind::EndOfFile) {
      return false;
    }
  }
  if (after >= tokens_.tokens.size()) return false;
  switch (tokens_.tokens[after].kind) {
    case TokenKind::LBracket:
    case TokenKind::Dot:
    case TokenKind::Arrow:
    case TokenKind::LParen:
    case TokenKind::KwAs:
    case TokenKind::Question:
      return true;
    default:
      return false;
  }
}

bool Parser::if_expression_ends_block() const {
  const auto kind_at = [&](std::size_t index) -> TokenKind {
    return index < tokens_.tokens.size() ? tokens_.tokens[index].kind
                                         : TokenKind::EndOfFile;
  };
  // Returns the index of the `else` token that closes the `if` whose header begins at `start`,
  // or npos. A condition may itself contain top-level `match`/`para` brace groups; the then
  // block is the first top-level brace group immediately followed by `else`.
  const auto find_else = [&](std::size_t start) -> std::size_t {
    const std::size_t npos = tokens_.tokens.size();
    if (kind_at(start) != TokenKind::KwIf) return npos;
    int paren = 0;
    int bracket = 0;
    std::size_t i = start + 1;
    while (i < tokens_.tokens.size()) {
      const TokenKind kind = kind_at(i);
      if (kind == TokenKind::EndOfFile || kind == TokenKind::Semicolon) return npos;
      if (kind == TokenKind::LParen) {
        ++paren;
        ++i;
        continue;
      }
      if (kind == TokenKind::RParen) {
        if (paren == 0) return npos;
        --paren;
        ++i;
        continue;
      }
      if (kind == TokenKind::LBracket) {
        ++bracket;
        ++i;
        continue;
      }
      if (kind == TokenKind::RBracket) {
        if (bracket == 0) return npos;
        --bracket;
        ++i;
        continue;
      }
      if (kind == TokenKind::LBrace && paren == 0 && bracket == 0) {
        int depth = 0;
        std::size_t end = i;
        for (; end < tokens_.tokens.size(); ++end) {
          const TokenKind group_kind = kind_at(end);
          if (group_kind == TokenKind::EndOfFile) return npos;
          if (group_kind == TokenKind::LBrace) {
            ++depth;
          } else if (group_kind == TokenKind::RBrace) {
            --depth;
            if (depth == 0) {
              ++end;
              break;
            }
          }
        }
        if (depth != 0) return npos;
        if (end < tokens_.tokens.size() && kind_at(end) == TokenKind::KwElse) return end;
        i = end;
        continue;
      }
      ++i;
    }
    return npos;
  };
  const auto find_block_end = [&](std::size_t open) -> std::size_t {
    if (kind_at(open) != TokenKind::LBrace) return tokens_.tokens.size();
    int depth = 0;
    for (std::size_t i = open; i < tokens_.tokens.size(); ++i) {
      const TokenKind kind = kind_at(i);
      if (kind == TokenKind::EndOfFile) return tokens_.tokens.size();
      if (kind == TokenKind::LBrace) {
        ++depth;
      } else if (kind == TokenKind::RBrace) {
        --depth;
        if (depth == 0) return i + 1;
      }
    }
    return tokens_.tokens.size();
  };
  // Walk the whole `if ... else if ... else { ... }` chain; an `if` expression must have
  // a final `else { ... }` branch and end at the enclosing block's `}` (or `; }`).
  std::size_t i = pos_;
  while (true) {
    const std::size_t else_index = find_else(i);
    if (else_index >= tokens_.tokens.size()) return false;
    const TokenKind after_else = kind_at(else_index + 1);
    if (after_else == TokenKind::KwIf) {
      i = else_index + 1;
      continue;
    }
    if (after_else != TokenKind::LBrace) return false;
    const std::size_t end = find_block_end(else_index + 1);
    if (end >= tokens_.tokens.size()) return false;
    if (kind_at(end) == TokenKind::RBrace) return true;
    return kind_at(end) == TokenKind::Semicolon && kind_at(end + 1) == TokenKind::RBrace;
  }
}

bool Parser::keyword_construct_ends_block() const {
  std::size_t open = tokens_.tokens.size();
  for (std::size_t i = pos_; i < tokens_.tokens.size(); ++i) {
    const TokenKind kind = tokens_.tokens[i].kind;
    if (kind == TokenKind::LBrace) {
      open = i;
      break;
    }
    if (kind == TokenKind::Semicolon || kind == TokenKind::RBrace ||
        kind == TokenKind::EndOfFile) {
      return false;
    }
  }
  if (open == tokens_.tokens.size()) return false;
  int depth = 0;
  std::size_t after = tokens_.tokens.size();
  for (std::size_t i = open; i < tokens_.tokens.size(); ++i) {
    const TokenKind kind = tokens_.tokens[i].kind;
    if (kind == TokenKind::LBrace) {
      ++depth;
    } else if (kind == TokenKind::RBrace) {
      --depth;
      if (depth == 0) {
        after = i + 1;
        break;
      }
    } else if (kind == TokenKind::EndOfFile) {
      return false;
    }
  }
  if (after >= tokens_.tokens.size()) return false;
  if (tokens_.tokens[after].kind == TokenKind::RBrace) return true;
  return tokens_.tokens[after].kind == TokenKind::Semicolon &&
         after + 1 < tokens_.tokens.size() &&
         tokens_.tokens[after + 1].kind == TokenKind::RBrace;
}

ast::Expr* Parser::parse_value_expression() {
  if (at(TokenKind::KwIf)) return parse_if_expression();
  if (!at(TokenKind::KwUnsafe)) return parse_expression();
  if (unsafe_block_depth_ > 0) {
    error(peek(), DiagId::UnsafeValueContext,
          "an unsafe value block cannot be nested inside another unsafe block");
  }
  return parse_unsafe_value_expression();
}

ast::Expr* Parser::parse_unsafe_value_expression() {
  const Span start = peek().span;
  const SafetyComment safety = safety_comment_before(peek());
  advance();  // 'unsafe'
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after 'unsafe'");
    return nullptr;
  }
  ++unsafe_block_depth_;
  ast::BlockStmt* body = parse_block(/*value_block=*/true);
  --unsafe_block_depth_;
  if (body == nullptr) return nullptr;
  return program_.make<ast::UnsafeValueExpr>(finish(start), body,
                                             safety != SafetyComment::None,
                                             safety == SafetyComment::Empty);
}

ast::Stmt* Parser::parse_return_statement() {
  DirectiveStatementGuard directive_guard(*this, pos_, "a return statement");
  const Span start = peek().span;
  advance();  // 'return'
  ast::Expr* value = nullptr;
  const bool at_elided_end = allow_trailing_semicolon_elision_ && at(TokenKind::RBrace);
  if (!at(TokenKind::Semicolon) && !at_elided_end && !at_end()) {
    value = parse_value_expression();
  }
  if (!expect_statement_semicolon()) return nullptr;
  return program_.make<ast::ReturnStmt>(finish(start), value);
}

std::optional<std::int64_t> Parser::eval_int_constant(const ast::Expr& expr) const {
  switch (expr.kind) {
    case ast::NodeKind::IntLiteral: {
      const auto& literal = static_cast<const ast::IntLiteral&>(expr);
      if (literal.value > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return std::nullopt;
      }
      return static_cast<std::int64_t>(literal.value);
    }
    case ast::NodeKind::Paren:
      return eval_int_constant(*static_cast<const ast::ParenExpr&>(expr).inner);
    case ast::NodeKind::Identifier: {
      const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
      const auto found = manifest_values_.find(std::string(interner_.view(identifier.name)));
      if (found != manifest_values_.end()) return found->second;
      return std::nullopt;
    }
    case ast::NodeKind::Unary: {
      const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
      const auto operand = eval_int_constant(*unary.operand);
      if (!operand.has_value()) return std::nullopt;
      if (unary.op == UnaryOp::Negate) {
        if (*operand == std::numeric_limits<std::int64_t>::min()) return std::nullopt;
        return -*operand;
      }
      if (unary.op == UnaryOp::Positive) return *operand;
      return std::nullopt;
    }
    case ast::NodeKind::Binary: {
      const auto& binary = static_cast<const ast::BinaryExpr&>(expr);
      const auto lhs = eval_int_constant(*binary.lhs);
      const auto rhs = eval_int_constant(*binary.rhs);
      if (!lhs.has_value() || !rhs.has_value()) return std::nullopt;
      std::int64_t result = 0;
      switch (binary.op) {
        case BinaryOp::Add:
          if (__builtin_add_overflow(*lhs, *rhs, &result)) return std::nullopt;
          return result;
        case BinaryOp::Subtract:
          if (__builtin_sub_overflow(*lhs, *rhs, &result)) return std::nullopt;
          return result;
        case BinaryOp::Multiply:
          if (__builtin_mul_overflow(*lhs, *rhs, &result)) return std::nullopt;
          return result;
        case BinaryOp::Divide:
          if (*rhs == 0) return std::nullopt;
          if (*lhs == std::numeric_limits<std::int64_t>::min() && *rhs == -1) {
            return std::nullopt;
          }
          return *lhs / *rhs;
        case BinaryOp::Remainder:
          if (*rhs == 0) return std::nullopt;
          if (*lhs == std::numeric_limits<std::int64_t>::min() && *rhs == -1) {
            return std::nullopt;
          }
          return *lhs % *rhs;
        case BinaryOp::ShiftLeft: {
          if (*rhs < 0 || *rhs >= 64) return std::nullopt;
          const std::uint64_t shifted =
              static_cast<std::uint64_t>(*lhs) << static_cast<unsigned>(*rhs);
          return static_cast<std::int64_t>(shifted);
        }
        case BinaryOp::ShiftRight:
          if (*rhs < 0 || *rhs >= 64) return std::nullopt;
          return *lhs >> *rhs;
        case BinaryOp::BitAnd: return *lhs & *rhs;
        case BinaryOp::BitOr: return *lhs | *rhs;
        case BinaryOp::BitXor: return *lhs ^ *rhs;
        default: return std::nullopt;
      }
    }
    default: return std::nullopt;
  }
}

ast::Stmt* Parser::parse_decl_statement(bool consume_semicolon) {
  DirectiveStatementGuard directive_guard(*this, pos_, "a declaration statement");
  const Span start = peek().span;
  const std::size_t decl_start = pos_;
  bool is_const = false;
  bool is_ref = false;
  if (match(TokenKind::KwRef)) {
    is_ref = true;
  } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
    advance();
    advance();
    is_ref = true;
    is_const = true;
  } else {
    is_const = match(TokenKind::KwConst);
    if (is_const && !at(TokenKind::KwAuto)) {
      // Let the type carry the qualifier so `const T*` / `const T[]` qualify the
      // pointee/element and the variable itself stays mutable.
      pos_ = decl_start;
      is_const = false;
    }
  }

  if (match(TokenKind::KwAuto)) {
    if (is_ref) {
      error(peek(), DiagId::ParseExpectedToken, "'auto' cannot be used with a ref binding");
      skip_statement();
      return nullptr;
    }
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a variable name after 'auto'");
      skip_statement();
      return nullptr;
    }
    const InternedString name = intern(advance());
    ast::Expr* init = nullptr;
    if (match(TokenKind::Equal)) init = parse_value_expression();
    if (at(TokenKind::Comma)) {
      error(peek(), DiagId::SemaUnsupported,
            "'auto' declarations cannot declare multiple variables");
    }
    if (consume_semicolon && !expect_statement_semicolon()) return nullptr;
    return program_.make<ast::DeclStmt>(finish(start), nullptr, is_const, true, name, init);
  }

  ast::TypeExpr* type = parse_type();
  if (type == nullptr) {
    skip_statement();
    return nullptr;
  }
  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected a variable name");
    skip_statement();
    return nullptr;
  }
  const InternedString name = intern(advance());
  ast::Expr* init = nullptr;
  if (match(TokenKind::Equal)) {
    init = is_ref ? parse_expression() : parse_value_expression();
    if (init == nullptr && nesting_reported_) {
      // The nesting-limit error already reported; skip to the statement end instead of adding
      // a cascading "expected ';'" at the first token of the abandoned expression.
      skip_statement();
      return nullptr;
    }
  }
  auto* declaration = program_.make<ast::DeclStmt>(
      finish(start), type, is_const, false, name, init, is_ref);
  while (match(TokenKind::Comma)) {
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a variable name");
      break;
    }
    const InternedString extra_name = intern(advance());
    ast::Expr* extra_init = nullptr;
    if (match(TokenKind::Equal)) {
      extra_init = is_ref ? parse_expression() : parse_value_expression();
    } else {
      error(peek(), DiagId::SemaMissingInitializer,
            "each declaration in a declaration list needs an initializer");
    }
    declaration->extra_declarators.emplace_back(extra_name, extra_init);
  }
  if (consume_semicolon && !expect_statement_semicolon()) return nullptr;
  return declaration;
}

ast::Stmt* Parser::make_increment(ast::Expr* target, Span span, bool increment) {
  ast::IntLiteral* one =
      program_.make<ast::IntLiteral>(span, 1, "1", IntSuffix::None);
  return program_.make<ast::AssignStmt>(
      span, target, increment ? ast::AssignOp::Add : ast::AssignOp::Subtract, one);
}

ast::Stmt* Parser::parse_expr_statement(bool consume_semicolon) {
  DirectiveStatementGuard directive_guard(*this, pos_, "an expression statement");
  const Span start = peek().span;
  if (at(TokenKind::PlusPlus) || at(TokenKind::MinusMinus)) {
    const bool increment = advance().kind == TokenKind::PlusPlus;
    ast::Expr* target = parse_expression();
    if (target == nullptr) {
      skip_statement();
      return nullptr;
    }
    if (consume_semicolon && !expect_statement_semicolon()) return nullptr;
    return make_increment(target, finish(start), increment);
  }
  ast::Expr* expr = parse_expression();
  if (expr == nullptr) {
    skip_statement();
    return nullptr;
  }
  if (const auto op = assign_op(peek().kind)) {
    advance();
    ast::Expr* value =
        *op == ast::AssignOp::Assign ? parse_value_expression() : parse_expression();
    if (value == nullptr) {
      skip_statement();
      return nullptr;
    }
    if (consume_semicolon && !expect_statement_semicolon()) return nullptr;
    return program_.make<ast::AssignStmt>(finish(start), expr, *op, value);
  }
  if (at(TokenKind::PlusPlus) || at(TokenKind::MinusMinus)) {
    const bool increment = at(TokenKind::PlusPlus);
    advance();
    if (consume_semicolon && !expect_statement_semicolon()) return nullptr;
    return make_increment(expr, finish(start), increment);
  }
  if (consume_semicolon && !expect_statement_semicolon()) return nullptr;
  return program_.make<ast::ExprStmt>(finish(start), expr);
}

Parser::SafetyComment Parser::safety_comment_before(const Token& token) const {
  const muc::LineColumn target = sources_.line_column(token.span);
  SafetyComment result = SafetyComment::None;
  for (const Trivia& trivia : tokens_.trivia) {
    // Block-level SAFETY promises are `// SAFETY:` comments; `/// # Safety` documents
    // unsafe function declarations instead (SS.1.R07).
    if (!trivia.safety || trivia.documentation) continue;
    if (trivia.span.end > token.span.begin) continue;
    const muc::LineColumn comment = sources_.line_column(trivia.span.file, trivia.span.end);
    if (comment.line != target.line && comment.line + 1 != target.line) continue;
    if (trivia.safety_empty) {
      if (result == SafetyComment::None) result = SafetyComment::Empty;
    } else {
      result = SafetyComment::Present;
    }
  }
  return result;
}

bool Parser::has_safety_doc_before(const Token& token) const {
  const muc::LineColumn target = sources_.line_column(token.span);
  bool in_doc_block = false;
  bool saw_safety_heading = false;
  bool has_rationale = false;
  std::size_t last_doc_line = 0;
  for (const Trivia& trivia : tokens_.trivia) {
    if (trivia.span.end > token.span.begin) break;
    if (!trivia.documentation) {
      in_doc_block = false;
      saw_safety_heading = false;
      has_rationale = false;
      last_doc_line = 0;
      continue;
    }
    const muc::LineColumn comment = sources_.line_column(trivia.span.file, trivia.span.end);
    if (!in_doc_block || comment.line != last_doc_line + 1) {
      saw_safety_heading = false;
      has_rationale = false;
    }
    in_doc_block = true;
    last_doc_line = comment.line;
    if (trivia.safety) {
      saw_safety_heading = true;
      has_rationale = !trivia.safety_empty;
      continue;
    }
    if (saw_safety_heading && !has_rationale) {
      std::string_view text = sources_.text(trivia.span);
      if (text.size() >= 3) text.remove_prefix(3);
      while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
      }
      if (!text.empty()) has_rationale = true;
    }
  }
  return in_doc_block && saw_safety_heading && has_rationale &&
         last_doc_line + 1 == target.line;
}

void Parser::check_unsafe_fn_safety_doc(const Token& unsafe_token) {
  if (has_safety_doc_before(unsafe_token)) return;
  error(unsafe_token, DiagId::UnsafeFnSafetyDocMissing,
        "unsafe function declaration requires a '/// # Safety' doc comment");
}

ast::Expr* Parser::parse_lambda_expression() {
  const Span start = peek().span;
  if (!expect(TokenKind::KwLambda, "'lambda' to start a lambda")) return nullptr;
  std::vector<ast::LambdaCapture> captures;
  if (match(TokenKind::LBracket)) {
    while (!at(TokenKind::RBracket) && !at_end()) {
      ast::CaptureMode mode = ast::CaptureMode::Value;
      if (match(TokenKind::KwRef)) mode = ast::CaptureMode::Ref;
      if (match(TokenKind::KwWeak)) mode = ast::CaptureMode::Weak;
      if (match(TokenKind::KwThis)) {
        captures.push_back({InternedString{}, mode, true});
      } else {
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken,
                "expected a captured variable name");
          break;
        }
        captures.push_back({intern(advance()), mode, false});
      }
      if (!match(TokenKind::Comma)) break;
    }
    if (!expect(TokenKind::RBracket, "']'")) return nullptr;
  }
  if (!expect(TokenKind::LParen, "'('")) return nullptr;
  std::vector<ast::Param> params = parse_params();
  if (!expect(TokenKind::RParen, "')'")) return nullptr;
  const bool lambda_noexcept = match(TokenKind::KwNoexcept);
  if (!expect(TokenKind::FatArrow, "'=>' in a lambda")) return nullptr;
  if (at(TokenKind::LBrace)) {
    ast::BlockStmt* body_block = parse_block();
    if (body_block == nullptr) return nullptr;
    auto* lambda = program_.make<ast::LambdaExpr>(
        finish(start), std::move(params), nullptr, body_block);
    lambda->captures = std::move(captures);
    lambda->is_noexcept = lambda_noexcept;
    return lambda;
  }
  ast::Expr* body = parse_expression();
  if (body == nullptr) return nullptr;
  auto* lambda =
      program_.make<ast::LambdaExpr>(finish(start), std::move(params), body, nullptr);
  lambda->captures = std::move(captures);
  lambda->is_noexcept = lambda_noexcept;
  return lambda;
}

ast::Expr* Parser::parse_para_expression() {
  const Span start = peek().span;
  advance();  // 'para'
  if (at(TokenKind::KwFor)) {
    ast::Expr* value = nullptr;
    ast::Stmt* loop = parse_for_in_statement(/*is_para=*/true, &value);
    if (loop == nullptr) return nullptr;
    auto* loop_stmt = static_cast<ast::ForInStmt*>(loop);
    loop_stmt->para_value = value;
    return program_.make<ast::ParaForExpr>(finish(start), loop_stmt);
  }
  if (!expect(TokenKind::LBrace, "'{' after 'para'")) return nullptr;
  std::vector<ast::ParaSectionAst> sections;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if (!at(TokenKind::LBrace)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a para section block");
      skip_statement();
      continue;
    }
    ast::BlockStmt* block = parse_block(/*value_block=*/true);
    if (block == nullptr) return nullptr;
    ast::ParaSectionAst section;
    section.span = block->span;
    section.body = block;
    if (!block->stmts.empty() &&
        block->stmts.back()->kind == ast::NodeKind::ExprStmt) {
      section.value = static_cast<ast::ExprStmt*>(block->stmts.back())->expr;
      block->stmts.pop_back();
    }
    sections.push_back(section);
  }
  if (!expect(TokenKind::RBrace, "'}' after para sections")) return nullptr;
  if (sections.empty()) {
    error(peek(), DiagId::SemaUnsupported, "a 'para' expression needs at least one section");
  }
  return program_.make<ast::ParaExpr>(finish(start), std::move(sections));
}

ast::Stmt* Parser::parse_para_statement() {
  const Span start = peek().span;
  advance();  // 'para'
  if (at(TokenKind::KwFor)) {
    ast::Stmt* loop = parse_for_in_statement(/*is_para=*/true);
    if (loop != nullptr) (void)match(TokenKind::Semicolon);
    return loop;
  }
  if (!expect(TokenKind::LBrace, "'{' after 'para'")) {
    skip_statement();
    return nullptr;
  }
  std::vector<ast::BlockStmt*> sections;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if (!at(TokenKind::LBrace)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a para section block");
      skip_statement();
      continue;
    }
    ast::BlockStmt* section = parse_block();
    if (section != nullptr) sections.push_back(section);
  }
  if (!expect(TokenKind::RBrace, "'}'")) return nullptr;
  if (sections.empty()) {
    error(peek(), DiagId::SemaUnsupported, "'para' needs at least one section");
  }
  return program_.make<ast::ParaStmt>(finish(start), std::move(sections));
}

ast::Stmt* Parser::parse_try_statement() {
  const Span start = peek().span;
  advance();  // 'try'
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after 'try'");
    skip_statement();
    return nullptr;
  }
  ast::BlockStmt* body = parse_block();

  std::vector<ast::CatchClause> catches;
  while (match(TokenKind::KwCatch)) {
    ast::CatchClause clause;
    clause.span = peek().span;
    if (!expect(TokenKind::LParen, "'(' after 'catch'")) {
      skip_statement();
      continue;
    }
    if (at(TokenKind::Ellipsis)) {
      error(peek(), DiagId::CatchAllRemoved,
            "'catch (...)' is not supported; catch Exception or a specific type");
      while (!at(TokenKind::RParen) && !at(TokenKind::EndOfFile) && !at(TokenKind::Semicolon)) {
        advance();
      }
      match(TokenKind::RParen);
      if (at(TokenKind::LBrace)) skip_statement();
      continue;
    }
    clause.type = parse_type();
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a catch binding name");
      skip_statement();
      continue;
    }
    clause.name = intern(advance());
    if (!expect(TokenKind::RParen, "')'")) {
      skip_statement();
      continue;
    }
    if (!at(TokenKind::LBrace)) {
      error_expected("'{' for a catch body");
      skip_statement();
      continue;
    }
    clause.body = parse_block();
    catches.push_back(clause);
  }
  if (catches.empty()) {
    error(peek(), DiagId::ParseExpectedToken, "a 'try' statement needs at least one catch");
  }
  return program_.make<ast::TryStmt>(finish(start), body, std::move(catches));
}

ast::Stmt* Parser::parse_throw_statement() {
  DirectiveStatementGuard directive_guard(*this, pos_, "a throw statement");
  const Span start = peek().span;
  advance();  // 'throw'
  const bool at_elided_end = allow_trailing_semicolon_elision_ && at(TokenKind::RBrace);
  if (match(TokenKind::Semicolon) || at_elided_end) {
    return program_.make<ast::ThrowStmt>(finish(start), nullptr, true);
  }
  ast::Expr* value = parse_expression();
  if (!expect_statement_semicolon()) return nullptr;
  return program_.make<ast::ThrowStmt>(finish(start), value, false);
}

ast::Stmt* Parser::parse_lock_statement() {
  const Span start = peek().span;
  advance();  // contextual 'lock'
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after 'lock'");
    skip_statement();
    return nullptr;
  }
  ast::BlockStmt* body = parse_block();
  if (body == nullptr) return nullptr;
  return program_.make<ast::LockStmt>(finish(start), body);
}

ast::Stmt* Parser::parse_unsafe_statement() {
  const Span start = peek().span;
  const SafetyComment safety = safety_comment_before(peek());
  advance();  // 'unsafe'
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after 'unsafe'");
    skip_statement();
    return nullptr;
  }
  ++unsafe_block_depth_;
  ast::BlockStmt* body = parse_block();
  --unsafe_block_depth_;
  if (body == nullptr) return nullptr;
  return program_.make<ast::UnsafeStmt>(finish(start), body, safety != SafetyComment::None,
                                       safety == SafetyComment::Empty);
}

ast::Stmt* Parser::parse_for_statement() {
  const Span start = peek().span;
  advance();  // 'for'
  if (!expect(TokenKind::LParen, "'('")) {
    skip_statement();
    return nullptr;
  }

  ast::Stmt* init = nullptr;
  if (!at(TokenKind::Semicolon)) {
    init = at_decl_statement() ? parse_decl_statement(false) : parse_expr_statement(false);
  }
  if (!expect(TokenKind::Semicolon, "';'")) {
    skip_statement();
    return nullptr;
  }

  ast::Expr* condition = nullptr;
  if (!at(TokenKind::Semicolon)) condition = parse_expression();
  if (!expect(TokenKind::Semicolon, "';'")) {
    skip_statement();
    return nullptr;
  }

  ast::Stmt* step = nullptr;
  if (!at(TokenKind::RParen)) step = parse_expr_statement(false);
  if (!expect(TokenKind::RParen, "')'")) {
    skip_statement();
    return nullptr;
  }
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after the 'for' header");
    skip_statement();
    return nullptr;
  }
  ast::BlockStmt* body = parse_block();
  if (body == nullptr) return nullptr;
  return program_.make<ast::ForStmt>(finish(start), init, condition, step, body);
}

ast::Expr* Parser::parse_if_expression() {
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  const Span start = peek().span;
  if (!expect(TokenKind::KwIf, "'if'")) return nullptr;
  ast::Expr* condition = parse_expression();
  if (condition == nullptr) return nullptr;
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after the 'if' expression condition");
    return nullptr;
  }
  ast::BlockStmt* then_branch = parse_block(/*value_block=*/true);
  if (then_branch == nullptr) return nullptr;
  if (!match(TokenKind::KwElse)) {
    error(peek(), DiagId::ParseExpectedToken,
          "expected 'else' after the 'if' expression branch");
    return nullptr;
  }
  if (at(TokenKind::KwIf)) {
    ast::Expr* nested = parse_if_expression();
    if (nested == nullptr) return nullptr;
    ast::IfExpr* else_if = static_cast<ast::IfExpr*>(nested);
    return program_.make<ast::IfExpr>(finish(start), condition, then_branch, else_if, nullptr);
  }
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after 'else'");
    return nullptr;
  }
  ast::BlockStmt* else_branch = parse_block(/*value_block=*/true);
  if (else_branch == nullptr) return nullptr;
  return program_.make<ast::IfExpr>(finish(start), condition, then_branch, nullptr,
                                    else_branch);
}

ast::Stmt* Parser::parse_if_statement() {
  const Span start = peek().span;
  advance();  // 'if'
  ast::Expr* condition = parse_expression();
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after the 'if' condition");
    skip_statement();
    return nullptr;
  }
  ast::BlockStmt* then_branch = parse_block();

  ast::Stmt* else_branch = nullptr;
  if (match(TokenKind::KwElse)) {
    if (at(TokenKind::KwIf)) {
      // Re-enter through parse_statement so each else-if contributes to the nesting limit.
      else_branch = parse_statement();
    } else if (at(TokenKind::LBrace)) {
      else_branch = parse_block();
    } else {
      error_expected("'if' or '{' after 'else'");
      skip_statement();
    }
  }

  if (condition == nullptr || then_branch == nullptr) return nullptr;
  return program_.make<ast::IfStmt>(finish(start), condition, then_branch, else_branch);
}

ast::Stmt* Parser::parse_while_statement() {
  const Span start = peek().span;
  advance();  // 'while'
  ast::Expr* condition = parse_expression();
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after the 'while' condition");
    skip_statement();
    return nullptr;
  }
  ast::BlockStmt* body = parse_block();
  if (condition == nullptr || body == nullptr) return nullptr;
  return program_.make<ast::WhileStmt>(finish(start), condition, body);
}
}  // namespace muc
