// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the recursive-descent parser implementation
// not:       see syntax/parse/parser.hpp
// pass:      syntax
// concept:   parsing

#include "syntax/parse/parser.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

#include "base/string_interner.hpp"
#include "syntax/lex/lexer.hpp"

namespace muc {
namespace {

bool is_primitive_kind(TokenKind kind) noexcept {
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

std::optional<ast::AssignOp> assign_op(TokenKind kind) {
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

std::optional<ast::BinaryOp> comparison_op(TokenKind kind) {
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

const char* operator_symbol_text(TokenKind kind) {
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

bool binary_operator_symbol(std::string_view symbol) {
  return symbol == "+" || symbol == "-" || symbol == "*" || symbol == "/" ||
         symbol == "%" || symbol == "&" || symbol == "|" || symbol == "^" ||
         symbol == "<<" || symbol == ">>" || symbol == "==" || symbol == "!=" ||
         symbol == "<" || symbol == "<=" || symbol == ">" || symbol == ">=";
}

}  // namespace

Parser::Parser(const TokenStream& tokens, const SourceManager& sources, StringInterner& interner,
               DiagnosticSink& diag, std::uint32_t max_nesting,
               const std::vector<std::string>& imported_types)
    : max_nesting_(max_nesting == 0 ? 1 : max_nesting), tokens_(tokens), sources_(sources),
      interner_(interner), diag_(diag) {
  program_.file = tokens.file;
  // Imported type names disambiguate `T[] x` / `T* p` from expressions at statement start.
  declared_types_.insert(imported_types.begin(), imported_types.end());
}

bool Parser::enter_nesting() {
  if (nesting_reported_) return false;
  if (++nesting_depth_ > max_nesting_) {
    error(peek(), DiagId::ParseNestingTooDeep,
          "nesting exceeds the " + std::to_string(max_nesting_) + "-level limit");
    nesting_reported_ = true;
    return false;
  }
  return true;
}

void Parser::leave_nesting() {
  if (nesting_depth_ > 0) --nesting_depth_;
}

const Token& Parser::peek(std::size_t ahead) const {
  const std::size_t index = pos_ + ahead;
  return index < tokens_.tokens.size() ? tokens_.tokens[index] : tokens_.tokens.back();
}

bool Parser::at(TokenKind kind) const { return peek().kind == kind; }

bool Parser::at_end() const { return at(TokenKind::EndOfFile); }

const Token& Parser::advance() {
  previous_ = pos_;
  if (pos_ + 1 < tokens_.tokens.size()) ++pos_;
  return tokens_.tokens[previous_];
}

bool Parser::match(TokenKind kind) {
  if (!at(kind)) return false;
  advance();
  return true;
}

const Token& Parser::previous_token() const { return tokens_.tokens[previous_]; }

bool Parser::expect(TokenKind kind, std::string_view what) {
  if (match(kind)) return true;
  error_expected(what);
  return false;
}

Span Parser::finish(Span start) const {
  return Span{start.file, start.begin, previous_token().span.end};
}

std::string_view Parser::token_text(const Token& token) const {
  return sources_.text(token.span);
}

Parser::ScopedTypeParams::ScopedTypeParams(
    Parser& parser, const std::vector<InternedString>& parameters,
    const StringInterner& interner)
    : parser_(parser) {
  parser_.saved_type_params_.push_back(parser_.scoped_type_params_);
  for (InternedString parameter : parameters) {
    parser_.scoped_type_params_.insert(std::string(interner.view(parameter)));
  }
}

Parser::ScopedTypeParams::~ScopedTypeParams() {
  parser_.scoped_type_params_ = std::move(parser_.saved_type_params_.back());
  parser_.saved_type_params_.pop_back();
}

InternedString Parser::intern(const Token& token) {
  const std::string_view text = token_text(token);
  if (text == "where" || text == "typeof") {
    error(token, DiagId::SemaUnsupported,
          "`" + std::string(text) +
              "` is reserved for a future extension and cannot be used as an identifier");
  }
  return interner_.intern(text);
}

void Parser::error(const Token& token, DiagId id, std::string message) {
  Diagnostic diagnostic = make_diagnostic(id, std::move(message));
  diagnostic.primary = token.span;
  diag_.report(std::move(diagnostic));
}

void Parser::error_expected(std::string_view what) {
  error(peek(), DiagId::ParseExpectedToken,
        "expected " + std::string(what) + ", found " + std::string(token_kind_name(peek().kind)));
}

ast::Program Parser::parse_program() {
  while (!at_end()) {
    const std::size_t before = pos_;
    parse_top_item();
    if (pos_ == before) advance();
  }
  return std::move(program_);
}

ast::Expr* Parser::parse_fragment(Span range) {
  const TokenStream tokens = Lexer(sources_, range, diag_).tokenize();
  Parser sub(tokens, sources_, interner_, diag_, max_nesting_);
  sub.nesting_depth_ = nesting_depth_;
  ast::Expr* expression = sub.parse_expression();
  if (!sub.at_end()) sub.error_expected("the end of the interpolated expression");
  program_.embedded_programs.push_back(
      std::make_shared<ast::Program>(std::move(sub.program_)));
  return expression;
}

ast::FString* Parser::parse_fstring(const Token& token, std::string_view source) {
  std::size_t open = 0;
  std::size_t close = 0;
  if (source.size() >= 7 && source.compare(0, 4, "f\"\"\"") == 0 &&
      source.compare(source.size() - 3, 3, "\"\"\"") == 0) {
    open = 4;
    close = 3;
  } else if (source.size() >= 3 && source.compare(0, 2, "f\"") == 0 &&
             source.back() == '"') {
    open = 2;
    close = 1;
  } else {
    error(token, DiagId::SemaUnsupported, "malformed f-string literal");
    return program_.make<ast::FString>(token.span, std::vector<ast::FStringPart>{});
  }
  const std::size_t end = source.size() - close;

  const auto decode = [](std::string_view raw) {
    std::string out;
    for (std::size_t i = 0; i < raw.size(); ++i) {
      const char current = raw[i];
      if (current != '\\' || i + 1 >= raw.size()) {
        out += current;
        continue;
      }
      const char escaped = raw[++i];
      switch (escaped) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case '0': out += '\0'; break;
        case '\\': out += '\\'; break;
        case '"': out += '"'; break;
        case '\'': out += '\''; break;
        case '{': out += '{'; break;
        case '}': out += '}'; break;
        case 'x': {
          if (i + 2 < raw.size()) {
            const auto hex = [](char digit) -> int {
              if (digit >= '0' && digit <= '9') return digit - '0';
              if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
              if (digit >= 'A' && digit <= 'F') return digit - 'A' + 10;
              return 0;
            };
            out += static_cast<char>((hex(raw[i + 1]) << 4) | hex(raw[i + 2]));
            i += 2;
          }
          break;
        }
        case 'u': {
          if (i + 1 < raw.size() && raw[i + 1] == '{') {
            std::size_t j = i + 2;
            std::uint32_t code = 0;
            while (j < raw.size() && raw[j] != '}') {
              const char digit = raw[j];
              code = code * 16 +
                     (digit >= '0' && digit <= '9'
                          ? static_cast<std::uint32_t>(digit - '0')
                          : static_cast<std::uint32_t>((digit | 0x20) - 'a' + 10));
              ++j;
            }
            if (code <= 0x7F) {
              out += static_cast<char>(code);
            } else if (code <= 0x7FF) {
              out += static_cast<char>(0xC0 | (code >> 6));
              out += static_cast<char>(0x80 | (code & 0x3F));
            } else if (code <= 0xFFFF) {
              out += static_cast<char>(0xE0 | (code >> 12));
              out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
              out += static_cast<char>(0x80 | (code & 0x3F));
            } else if (code <= 0x10FFFF) {
              out += static_cast<char>(0xF0 | (code >> 18));
              out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
              out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
              out += static_cast<char>(0x80 | (code & 0x3F));
            }
            i = j;
          }
          break;
        }
        default: out += escaped; break;
      }
    }
    return out;
  };

  std::vector<ast::FStringPart> parts;
  std::string literal;
  const auto flush = [&]() {
    if (!literal.empty()) {
      parts.push_back(ast::FStringPart{false, decode(literal), nullptr, std::string()});
      literal.clear();
    }
  };

  for (std::size_t i = open; i < end; ++i) {
    const char current = source[i];
    if (current == '\\' && i + 1 < end) {
      // The lexer validates escapes. Keep their bytes together until decode(), including
      // the braces in a Unicode escape, which do not open an interpolation.
      const std::size_t begin = i++;
      if (source[i] == 'u' && i + 1 < end && source[i + 1] == '{') {
        while (i + 1 < end && source[i] != '}') ++i;
      }
      literal.append(source.substr(begin, i + 1 - begin));
      continue;
    }
    if (current == '{' && i + 1 < end && source[i + 1] == '{') {
      literal += '{';
      ++i;
      continue;
    }
    if (current == '}' && i + 1 < end && source[i + 1] == '}') {
      literal += '}';
      ++i;
      continue;
    }
    if (current == '}') {
      error(token, DiagId::SemaUnsupported, "unmatched '}' in f-string");
      continue;
    }
    if (current != '{') {
      literal += current;
      continue;
    }
    flush();
    std::size_t j = i + 1;
    int depth = 1;
    char quote = 0;
    bool format_spec = false;
    std::size_t spec_start = 0;
    for (; j < end; ++j) {
      const char c = source[j];
      if (quote != 0) {
        if (c == '\\') {
          ++j;
        } else if (c == quote) {
          quote = 0;
        }
        continue;
      }
      // Braces inside comments are ordinary text, not interpolation delimiters.
      if (c == '/' && j + 1 < end && source[j + 1] == '*') {
        j += 2;
        int comment_depth = 1;
        while (j < end && comment_depth > 0) {
          if (j + 1 < end && source[j] == '/' && source[j + 1] == '*') {
            ++comment_depth;
            j += 2;
          } else if (j + 1 < end && source[j] == '*' && source[j + 1] == '/') {
            --comment_depth;
            j += 2;
          } else {
            ++j;
          }
        }
        if (comment_depth > 0) break;
        --j;
        continue;
      }
      if (c == '/' && j + 1 < end && source[j + 1] == '/') {
        while (j < end && source[j] != '\n') ++j;
        continue;
      }
      if (c == '"' || c == '\'') {
        quote = c;
      } else if (c == '{') {
        ++depth;
      } else if (c == '}') {
        if (--depth == 0) break;
      } else if (c == ':' && depth == 1) {
        format_spec = true;
        spec_start = j + 1;
        while (j < end && source[j] != '}') ++j;
        break;
      }
    }
    if (j >= end) {
      error(token, DiagId::SemaUnsupported, "unterminated interpolation in f-string");
      break;
    }
    const std::size_t expression_end = format_spec ? spec_start - 1 : j;
    const Span expression_span{token.span.file, token.span.begin + static_cast<std::uint32_t>(i + 1),
                               token.span.begin + static_cast<std::uint32_t>(expression_end)};
    ast::FStringPart part{true, std::string(), parse_fragment(expression_span),
                          std::string()};
    if (format_spec) {
      part.format = std::string(source.substr(spec_start, j - spec_start));
    }
    parts.push_back(std::move(part));
    i = j;
  }
  flush();
  if (parts.empty()) {
    parts.push_back(ast::FStringPart{false, std::string(), nullptr, std::string()});
  }
  return program_.make<ast::FString>(token.span, std::move(parts));
}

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
        return i + 1 < tokens_.tokens.size() &&
               tokens_.tokens[i + 1].kind == TokenKind::FatArrow;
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
  return is_primitive_kind(kind) || kind == TokenKind::Identifier || kind == TokenKind::KwSelf ||
         kind == TokenKind::KwRef || kind == TokenKind::KwConst;
}

void Parser::parse_top_item() {
  ast::Visibility visibility = ast::Visibility::None;
  switch (peek().kind) {
    case TokenKind::KwPublic: visibility = ast::Visibility::Public; advance(); break;
    case TokenKind::KwPrivate: visibility = ast::Visibility::Private; advance(); break;
    case TokenKind::KwInternal: visibility = ast::Visibility::Internal; advance(); break;
    default: break;
  }
  // Contextual `builtin` marks a toolchain-provided function declaration (S18.5.R10).
  const bool is_builtin = match(TokenKind::KwBuiltin);
  // Contextual `type` introduces a unit-level type alias (S10.3.R06).
  if (type_alias_ahead()) {
    parse_type_alias(visibility);
    return;
  }
  // Contextual `sealed` / `open` before `interface` (S09.3.R01.2); `open` is the default.
  if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::KwInterface) {
    const std::string_view modifier = token_text(peek());
    if (modifier == "sealed" || modifier == "open") {
      const bool is_sealed = modifier == "sealed";
      advance();
      parse_interface_decl(visibility, is_sealed);
      return;
    }
  }
  if (at(TokenKind::KwUnit) || at(TokenKind::KwUse)) {
    const bool is_use = at(TokenKind::KwUse);
    advance();
    if (is_use) match(TokenKind::Dot);  // `use .relative;`
    std::string name;
    // `unit;` / `public unit;` omit the name (it defaults to the file stem, S15.3.R01.3).
    if (is_use || !at(TokenKind::Semicolon)) {
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken,
              is_use ? "expected a unit name after 'use'"
                     : "expected a unit name or ';' after 'unit'");
        skip_top_item();
        return;
      }
      name = std::string(token_text(peek()));
      advance();
      while (match(TokenKind::Dot)) {
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken,
                "expected a unit name segment after '.'");
          skip_top_item();
          return;
        }
        name += ".";
        name += std::string(token_text(peek()));
        advance();
      }
    }
    if (is_use) {
      program_.uses.push_back(std::move(name));
      // `use a.b, c.d, ...;` — a comma list with an accepted trailing comma (S15.3.R02.1).
      while (match(TokenKind::Comma)) {
        if (at(TokenKind::Semicolon)) break;
        match(TokenKind::Dot);  // `use .relative;`-style relative entry
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken,
                "expected a unit name after ','");
          skip_top_item();
          return;
        }
        std::string next(token_text(peek()));
        advance();
        while (match(TokenKind::Dot)) {
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken,
                  "expected a unit name segment after '.'");
            skip_top_item();
            return;
          }
          next += ".";
          next += std::string(token_text(peek()));
          advance();
        }
        program_.uses.push_back(std::move(next));
      }
      if (!expect(TokenKind::Semicolon, "';'")) {
        skip_top_item();
      }
      return;
    }
    if (!expect(TokenKind::Semicolon, "';'")) {
      skip_top_item();
      return;
    }
    program_.unit_name = std::move(name);
    if (visibility == ast::Visibility::Public) {
      program_.unit_visibility = ast::Visibility::Public;
    } else if (visibility == ast::Visibility::Private) {
      program_.unit_visibility = ast::Visibility::Private;
    }
    return;
  }

  const Token unsafe_token = peek();
  const bool is_unsafe = match(TokenKind::KwUnsafe);
  if (at(TokenKind::KwConst) && peek(1).kind != TokenKind::KwRef) {
    // Distinguish a unit-level const declaration from a function whose return type is
    // const-qualified (`const int X = 5;` vs `const S* f() { ... }`).
    const std::size_t saved = pos_;
    ast::TypeExpr* probe = parse_type();
    if (probe != nullptr && at(TokenKind::Identifier)) {
      const std::size_t after_name = pos_ + 1;
      const TokenKind after_kind =
          after_name < tokens_.tokens.size() ? tokens_.tokens[after_name].kind
                                             : TokenKind::EndOfFile;
      if (after_kind != TokenKind::LParen && after_kind != TokenKind::Less) {
        pos_ = saved;
        match(TokenKind::KwConst);  // manifest constants are immutable already
        ast::TypeExpr* type = parse_type();
        if (type == nullptr) {
          skip_top_item();
          return;
        }
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken, "expected a constant name");
          skip_top_item();
          return;
        }
        const Token& name_token = peek();
        const InternedString name = intern(advance());
        if (!match(TokenKind::Equal)) {
          error(peek(), DiagId::ParseExpectedToken,
                "a unit-level const requires an initializer");
          skip_top_item();
          return;
        }
        ast::Expr* init = parse_expression();
        if (!expect(TokenKind::Semicolon, "';'")) {
          skip_top_item();
          return;
        }
        if (init == nullptr) return;
        program_.global_consts.push_back(program_.make<ast::GlobalConstDecl>(
            finish(name_token.span), visibility, name, type, init));
        if (const auto constant = eval_int_constant(*init); constant.has_value()) {
          manifest_values_[std::string(interner_.view(name))] = *constant;
        }
        return;
      }
    }
    // A function declaration with a const-qualified return type.
    pos_ = saved;
    pending_greater_ = 0;
  }

  if (match(TokenKind::KwExtend)) {
    ast::TypeExpr* target = parse_type();
    if (target == nullptr) {
      skip_top_item();
      return;
    }
    if (at(TokenKind::LBrace)) {
      std::vector<ast::FuncDecl*> methods = parse_extend_methods();
      program_.extends.push_back(program_.make<ast::ExtendDecl>(
          finish(peek().span), target, std::vector<ast::TypeExpr*>{},
          std::move(methods)));
      return;
    }
    if (!(at(TokenKind::Identifier) && token_text(peek()) == "with")) {
      error(peek(), DiagId::ParseExpectedToken,
            "expected '{' (extension methods) or 'with' after the extended type");
      skip_top_item();
      return;
    }
    advance();
    std::vector<ast::TypeExpr*> interfaces;
    do {
      ast::TypeExpr* interface = parse_type();
      if (interface == nullptr) {
        skip_top_item();
        return;
      }
      interfaces.push_back(interface);
    } while (match(TokenKind::Comma));
    if (!expect(TokenKind::Semicolon, "';'")) {
      skip_top_item();
      return;
    }
    program_.extends.push_back(
        program_.make<ast::ExtendDecl>(finish(peek().span), target, std::move(interfaces)));
    return;
  }

  bool is_nocopy = false;
  bool is_nomove = false;
  while (at(TokenKind::Identifier) &&
         (token_text(peek()) == "nocopy" || token_text(peek()) == "nomove")) {
    if (token_text(peek()) == "nocopy") {
      if (is_nocopy) error(peek(), DiagId::SemaDuplicateName, "duplicate 'nocopy' modifier");
      is_nocopy = true;
    } else {
      if (is_nomove) error(peek(), DiagId::SemaDuplicateName, "duplicate 'nomove' modifier");
      is_nomove = true;
    }
    advance();
  }

  ast::LayoutSpec layout;
  while (at(TokenKind::KwPacked) ||
         (at(TokenKind::Identifier) && token_text(peek()) == "align" &&
          peek(1).kind == TokenKind::LParen)) {
    if (match(TokenKind::KwPacked)) {
      if (layout.packed) {
        error(peek(), DiagId::SemaDuplicateName, "duplicate 'packed' layout modifier");
      }
      layout.packed = true;
    } else {
      advance();  // 'align'
      advance();  // '('
      const Token* value_token = nullptr;
      std::optional<std::uint32_t> align_value;
      if (at(TokenKind::IntegerLiteral)) {
        value_token = &peek();
        align_value = static_cast<std::uint32_t>(value_token->int_value);
        advance();
      } else if (at(TokenKind::Identifier)) {
        value_token = &peek();
        const auto found =
            manifest_values_.find(std::string(token_text(*value_token)));
        if (found != manifest_values_.end()) {
          align_value = static_cast<std::uint32_t>(found->second);
        }
        advance();
      } else {
        error(peek(), DiagId::ParseExpectedToken,
              "'align' requires a positive integer constant");
        skip_top_item();
        return;
      }
      if (!align_value.has_value()) {
        error(*value_token, DiagId::ParseExpectedToken,
              "'align' requires a positive integer constant");
        skip_top_item();
        return;
      }
      if (layout.align != 0) {
        error(*value_token, DiagId::SemaDuplicateName,
              "duplicate 'align(N)' layout modifier");
      }
      layout.align = *align_value;
      if (!expect(TokenKind::RParen, "')'")) {
        skip_top_item();
        return;
      }
    }
  }

  if (at(TokenKind::KwStruct)) {
    auto* declaration = parse_struct_decl(visibility, layout);
    if (declaration != nullptr) {
      declaration->is_nocopy = is_nocopy;
      declaration->is_nomove = is_nomove;
    }
    return;
  }
  if (at(TokenKind::KwClass)) {
    if (layout.packed || layout.align != 0) {
      error(peek(), DiagId::SemaUnsupported,
            "layout modifiers are not allowed on classes");
    }
    if (is_nocopy || is_nomove) {
      error(peek(), DiagId::SemaUnsupported,
            "nocopy/nomove modifiers are not allowed on classes");
    }
    parse_struct_decl(visibility, ast::LayoutSpec{}, true);
    return;
  }
  if (at(TokenKind::KwEnum)) {
    if (layout.packed || layout.align != 0) {
      error(peek(), DiagId::SemaUnsupported,
            "layout modifiers are not allowed on enums");
    }
    parse_enum_decl(visibility);
    return;
  }
  if (at(TokenKind::KwUnion)) {
    parse_union_decl(visibility, layout);
    return;
  }
  if (at(TokenKind::KwVariant)) {
    parse_variant_decl(visibility, layout);
    return;
  }
  if (at(TokenKind::KwInterface)) {
    if (layout.packed || layout.align != 0) {
      error(peek(), DiagId::SemaUnsupported,
            "layout modifiers are not allowed on interfaces");
    }
    parse_interface_decl(visibility);
    return;
  }
  if (layout.packed || layout.align != 0) {
    error(peek(), DiagId::SemaUnsupported,
          "layout modifiers apply only to struct or union declarations");
    skip_top_item();
    return;
  }

  if (match(TokenKind::KwExport)) {
    const std::size_t saved = pos_;
    ast::TypeExpr* type = parse_type();
    if (type != nullptr && at(TokenKind::Identifier)) {
      const Token& name_token = peek();
      const InternedString name = intern(advance());
      ast::Expr* initializer = nullptr;
      if (match(TokenKind::Equal)) {
        initializer = parse_expression();
      }
      if (match(TokenKind::Semicolon)) {
        auto* declaration = program_.make<ast::ExportVarDecl>(
            finish(name_token.span), visibility, name, type);
        declaration->initializer = initializer;
        program_.export_vars.push_back(declaration);
        return;
      }
    }
    pos_ = saved;
    pending_greater_ = 0;
    if (is_unsafe) check_unsafe_fn_safety_doc(unsafe_token);
    parse_function(visibility, is_unsafe, false, true);
    return;
  }
  if (match(TokenKind::KwExtern)) {
    const std::size_t saved = pos_;
    ast::TypeExpr* type = parse_type();
    if (type != nullptr && at(TokenKind::Identifier)) {
      const Token& name_token = peek();
      const InternedString name = intern(advance());
      if (match(TokenKind::Semicolon)) {
        auto* declaration = program_.make<ast::ExternVarDecl>(
            finish(name_token.span), visibility, name, type);
        program_.extern_vars.push_back(declaration);
        return;
      }
    }
    pos_ = saved;
    pending_greater_ = 0;
    if (is_unsafe) check_unsafe_fn_safety_doc(unsafe_token);
    parse_function(visibility, is_unsafe, true);
    return;
  }
  if (!at(TokenKind::KwRef) &&
      !(at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef)) {
    const std::size_t saved = pos_;
    ast::TypeExpr* type = parse_type();
    if (type != nullptr && at(TokenKind::Identifier)) {
      const Token& name_token = peek();
      const InternedString name = intern(advance());
      if (match(TokenKind::Semicolon)) {
        if (!is_unsafe) {
          error(name_token, DiagId::SemaUnsupported,
                "unit-level variables must be declared unsafe");
        }
        program_.global_vars.push_back(program_.make<ast::GlobalVarDecl>(
            finish(name_token.span), visibility, name, type, is_unsafe));
        return;
      }
      if (match(TokenKind::Equal)) {
        error(name_token, DiagId::SemaUnsupported,
              "an unsafe unit variable is zero-initialized and cannot have an initializer");
        (void)parse_expression();
        (void)expect(TokenKind::Semicolon, "';'");
        return;
      }
    }
    pos_ = saved;
    pending_greater_ = 0;
  }
  if (at_function_start()) {
    if (is_unsafe) check_unsafe_fn_safety_doc(unsafe_token);
    parse_function(visibility, is_unsafe, false, false, is_builtin);
    return;
  }

  error(peek(), DiagId::ParseUnexpectedToken,
        "expected a function declaration, found " + std::string(token_kind_name(peek().kind)) +
            " (only functions are parsed at this stage)");
  skip_top_item();
}

void Parser::parse_function(ast::Visibility visibility, bool is_unsafe,
                            bool is_extern, bool is_export, bool is_builtin) {
  const Span start = peek().span;

  bool returns_ref = false;
  bool returns_const_ref = false;
  if (match(TokenKind::KwRef)) {
    returns_ref = true;
  } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
    advance();
    advance();
    returns_ref = true;
    returns_const_ref = true;
  }

  ast::TypeExpr* return_type = parse_type();
  if (return_type == nullptr) {
    skip_top_item();
    return;
  }
  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken,
          "expected a function name, found " + std::string(token_kind_name(peek().kind)));
    skip_top_item();
    return;
  }
  const InternedString name = intern(advance());

  std::vector<InternedString> type_params;
  std::vector<ast::ConstraintExpr*> type_constraints;
  std::vector<bool> value_params;
  if (match(TokenKind::Less)) {
    do {
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a type parameter name");
        break;
      }
      type_params.push_back(intern(advance()));
      bool is_value_param = false;
      if (match(TokenKind::Colon)) {
        // `<N: isize>` declares a compile-time value parameter (S10.3.R10).
        if (at(TokenKind::KwIsize) &&
            (peek(1).kind == TokenKind::Comma || peek(1).kind == TokenKind::Greater)) {
          advance();
          is_value_param = true;
          type_constraints.push_back(nullptr);
        } else {
          type_constraints.push_back(parse_constraint());
        }
      } else {
        type_constraints.push_back(nullptr);
      }
      value_params.push_back(is_value_param);
    } while (match(TokenKind::Comma));
    if (!consume_greater()) {
      error_expected("'>'");
      skip_top_item();
      return;
    }
  }

  ScopedTypeParams type_param_scope(*this, type_params, interner_);

  if (!expect(TokenKind::LParen, "'('")) {
    skip_top_item();
    return;
  }
  bool is_variadic = false;
  std::vector<ast::Param> params = parse_params(&is_variadic);
  if (!expect(TokenKind::RParen, "')'")) {
    skip_top_item();
    return;
  }
  const bool is_noexcept = match(TokenKind::KwNoexcept);

  ast::BlockStmt* body = nullptr;
  if (match(TokenKind::Semicolon)) {
    body = nullptr;
  } else if (is_extern) {
    error(peek(), DiagId::SemaUnsupported,
          "an extern declaration cannot have a body");
    skip_top_item();
    return;
  } else if (at(TokenKind::LBrace)) {
    body = parse_block();
  } else {
    error_expected("'{' or ';'");
    skip_top_item();
    return;
  }

  auto* function = program_.make<ast::FuncDecl>(finish(start), visibility, is_unsafe, returns_ref,
                                                return_type, name, std::move(params), body);
  function->is_extern = is_extern;
  function->is_export = is_export;
  function->is_builtin = is_builtin;
  if (is_builtin && body != nullptr) {
    error(peek(), DiagId::SemaUnsupported,
          "a builtin declaration cannot have a body");
    function->body = nullptr;
  }
  function->returns_const_ref = returns_const_ref;
  function->is_noexcept = is_noexcept;
  function->is_variadic = is_variadic;
  if (is_variadic && !is_extern) {
    error(peek(), DiagId::SemaUnsupported,
          "variadic parameters are only allowed on extern functions");
  }
  function->type_params = std::move(type_params);
  function->type_constraints = std::move(type_constraints);
  function->value_params = std::move(value_params);
  program_.functions.push_back(function);
}

ast::StructDecl* Parser::parse_struct_decl(ast::Visibility visibility,
                                           ast::LayoutSpec layout, bool is_class) {
  const Span start = peek().span;
  advance();  // 'struct' or 'class'

  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken,
          "expected a struct name, found " + std::string(token_kind_name(peek().kind)));
    skip_top_item();
    return nullptr;
  }
  const InternedString name = intern(advance());

  std::vector<InternedString> type_params;
  std::vector<ast::ConstraintExpr*> type_constraints;
  std::vector<bool> value_params;
  if (match(TokenKind::Less)) {
    do {
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a type parameter name");
        break;
      }
      type_params.push_back(intern(advance()));
      bool is_value_param = false;
      if (match(TokenKind::Colon)) {
        // `<N: isize>` declares a compile-time value parameter (S10.3.R10).
        if (at(TokenKind::KwIsize) &&
            (peek(1).kind == TokenKind::Comma || peek(1).kind == TokenKind::Greater)) {
          advance();
          is_value_param = true;
          type_constraints.push_back(nullptr);
        } else {
          type_constraints.push_back(parse_constraint());
        }
      } else {
        type_constraints.push_back(nullptr);
      }
      value_params.push_back(is_value_param);
    } while (match(TokenKind::Comma));
    if (!expect(TokenKind::Greater, "'>'")) {
      skip_top_item();
      return nullptr;
    }
  }

  ScopedTypeParams type_param_scope(*this, type_params, interner_);

  std::vector<ast::TypeExpr*> interfaces;
  if (match(TokenKind::Colon)) {
    do {
      ast::TypeExpr* interface = parse_type();
      if (interface == nullptr) break;
      interfaces.push_back(interface);
    } while (match(TokenKind::Comma));
  }

  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_top_item();
    return nullptr;
  }

  std::vector<ast::FieldDecl> fields;
  std::vector<ast::FuncDecl*> methods;
  bool section_private = false;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if ((at(TokenKind::KwPublic) || at(TokenKind::KwPrivate)) &&
        peek(1).kind == TokenKind::Colon) {
      section_private = at(TokenKind::KwPrivate);
      advance();
      advance();
      continue;
    }
    // Member-level visibility prefix (`private int x;`, `public int f() {}`, S06/07).
    bool member_private = section_private;
    if ((at(TokenKind::KwPublic) || at(TokenKind::KwPrivate)) &&
        peek(1).kind != TokenKind::Colon) {
      member_private = at(TokenKind::KwPrivate);
      advance();
    }
    bool member_is_static = false;
    Span member_static_start;
    if (match(TokenKind::KwStatic)) {
      member_is_static = true;
      member_static_start = tokens_.tokens[pos_ - 1].span;
      if (at(TokenKind::Tilde)) {
        error(peek(), DiagId::SemaUnsupported,
              "a destructor cannot be static");
        skip_statement();
        continue;
      }
      if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::LParen &&
          token_text(peek()) == interner_.view(name)) {
        error(peek(), DiagId::SemaUnsupported,
              "a constructor cannot be static");
        skip_statement();
        continue;
      }
    }
    if (at(TokenKind::KwStruct)) break;
    if (at(TokenKind::Tilde)) {
      const Span dtor_start = peek().span;
      advance();  // '~'
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected the type name after '~'");
        skip_statement();
        continue;
      }
      const Token& dtor_name = advance();
      if (interner_.view(intern(dtor_name)) != interner_.view(name)) {
        error(dtor_name, DiagId::SemaTypeMismatch,
              "a destructor must use the enclosing type name");
      }
      if (!expect(TokenKind::LParen, "'('")) {
        skip_statement();
        continue;
      }
      if (!at(TokenKind::RParen)) {
        error(peek(), DiagId::SemaArgumentCount, "a destructor takes no parameters");
        while (!at(TokenKind::RParen) && !at_end()) advance();
      }
      advance();  // ')'
      const bool dtor_noexcept = match(TokenKind::KwNoexcept);
      if (!at(TokenKind::LBrace)) {
        error_expected("'{' for a destructor body");
        skip_statement();
        continue;
      }
      ast::BlockStmt* body = parse_block();
      if (body == nullptr) continue;
      ast::FuncDecl* dtor = program_.make<ast::FuncDecl>(
          finish(dtor_start), ast::Visibility::None, false, false, nullptr, name,
          std::vector<ast::Param>{}, body);
      dtor->is_destructor = true;
      dtor->is_noexcept = dtor_noexcept;
      dtor->is_private = member_private;
      methods.push_back(dtor);
      continue;
    }
    // `Name(...)` at member position is a constructor.
    if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::LParen &&
        token_text(peek()) == interner_.view(name)) {
      const Span ctor_start = peek().span;
      advance();  // the type name
      if (!expect(TokenKind::LParen, "'('")) {
        skip_statement();
        continue;
      }
      std::vector<ast::Param> params = parse_params();
      if (!expect(TokenKind::RParen, "')'")) {
        skip_statement();
        continue;
      }
      const bool ctor_noexcept = match(TokenKind::KwNoexcept);
      std::vector<ast::MemberInit> member_inits;
      if (match(TokenKind::Colon)) {
        do {
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken,
                  "expected a field name in the initializer list");
            break;
          }
          ast::MemberInit init;
          init.span = peek().span;
          init.name = intern(advance());
          if (!expect(TokenKind::LParen, "'('")) break;
          // `field()` is the C++ zero-argument in-place construction spelling.
          if (!at(TokenKind::RParen)) {
            init.value = parse_expression();
            if (init.value == nullptr) break;
          }
          if (!expect(TokenKind::RParen, "')'")) break;
          member_inits.push_back(init);
        } while (match(TokenKind::Comma));
      }
      if (!at(TokenKind::LBrace)) {
        error_expected("'{' for a constructor body");
        skip_statement();
        continue;
      }
      ast::BlockStmt* body = parse_block();
      if (body == nullptr) continue;
      ast::FuncDecl* ctor = program_.make<ast::FuncDecl>(
          finish(ctor_start), ast::Visibility::None, false, false, nullptr, name,
          std::move(params), body);
      ctor->is_constructor = true;
      if (ctor->params.size() == 1) {
        if (ctor->params[0].mode == ast::ParamMode::ConstRef ||
            ctor->params[0].mode == ast::ParamMode::Ref) {
          ctor->is_copy_constructor = true;
        } else if (ctor->params[0].mode == ast::ParamMode::Move) {
          ctor->is_move_constructor = true;
        }
      }
      ctor->is_noexcept = ctor_noexcept;
      ctor->member_inits = std::move(member_inits);
      ctor->is_private = member_private;
      methods.push_back(ctor);
      continue;
    }

    const Span member_start = member_is_static ? member_static_start : peek().span;
    const Token unsafe_token = peek();
    const bool member_is_unsafe = match(TokenKind::KwUnsafe);
    if (member_is_unsafe) check_unsafe_fn_safety_doc(unsafe_token);
    bool member_returns_ref = false;
    bool member_returns_const_ref = false;
    if (match(TokenKind::KwRef)) {
      member_returns_ref = true;
    } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
      advance();
      advance();
      member_returns_ref = true;
      member_returns_const_ref = true;
    }
    // `const T field;` marks the field itself const; const return types are unsupported.
    const bool member_is_const =
        at(TokenKind::KwConst) && peek(1).kind != TokenKind::KwRef;
    if (member_is_const) advance();
    ast::TypeExpr* type = parse_type();
    if (type == nullptr) {
      skip_statement();
      continue;
    }
    if (member_is_static && at(TokenKind::Identifier) &&
        token_text(peek()) != "operator" && peek(1).kind != TokenKind::Less &&
        peek(1).kind != TokenKind::LParen) {
      error(peek(), DiagId::SemaUnsupported, "static fields are not supported");
      skip_statement();
      continue;
    }
    if (at(TokenKind::Identifier) && token_text(peek()) == "operator") {
      if (member_is_unsafe) {
        error(unsafe_token, DiagId::SemaUnsupported,
              "operators cannot be declared unsafe");
        skip_statement();
        continue;
      }
      if (member_is_const) {
        error(peek(), DiagId::SemaUnsupported,
              "const return types are not implemented yet");
        skip_statement();
        continue;
      }
      std::string symbol;
      std::size_t symbol_tokens = 0;
      if (peek(1).kind == TokenKind::LBracket && peek(2).kind == TokenKind::RBracket) {
        symbol = "[]";
        symbol_tokens = 3;
      } else if (const char* text = operator_symbol_text(peek(1).kind);
                 text != nullptr) {
        symbol = text;
        symbol_tokens = 2;
      }
      if (!symbol.empty()) {
        advance();  // 'operator'
        for (std::size_t i = 1; i < symbol_tokens; ++i) advance();
        if (!expect(TokenKind::LParen, "'('")) {
          skip_statement();
          continue;
        }
        std::vector<ast::Param> params = parse_params();
        if (!expect(TokenKind::RParen, "')'")) {
          skip_statement();
          continue;
        }
        const bool op_const = match(TokenKind::KwConst);
        const bool op_noexcept = match(TokenKind::KwNoexcept);
        if (!at(TokenKind::LBrace)) {
          error_expected("'{' for an operator body");
          skip_statement();
          continue;
        }
        ast::BlockStmt* body = parse_block();
        if (body == nullptr) continue;
        if (member_is_static) {
          if (!binary_operator_symbol(symbol)) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static operator must be a binary arithmetic, bit, shift, or comparison operator");
            continue;
          }
          if (params.size() != 2) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static binary operator must take exactly two parameters");
            continue;
          }
          if (op_const) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static operator cannot be const");
            continue;
          }
        } else {
          const bool unary_sign =
              params.empty() && (symbol == "+" || symbol == "-");
          if (binary_operator_symbol(symbol) && !unary_sign) {
            error(peek(), DiagId::SemaUnsupported,
                  "binary operators must be static; declare a two-parameter static operator instead");
            continue;
          }
        }
        ast::FuncDecl* op = program_.make<ast::FuncDecl>(
            finish(member_start), ast::Visibility::None, false, false, type,
            interner_.intern("operator" + symbol), std::move(params), body);
        op->is_operator = true;
        op->operator_symbol = interner_.intern(symbol);
        op->is_static_method = member_is_static;
        if (symbol == "=" && !op->params.empty()) {
          if (op->params[0].mode == ast::ParamMode::ConstRef ||
              op->params[0].mode == ast::ParamMode::Ref) {
            op->is_copy_assignment = true;
          } else if (op->params[0].mode == ast::ParamMode::Move) {
            op->is_move_assignment = true;
          }
        }
        op->is_const_method = op_const;
        op->returns_ref = member_returns_ref;
        op->returns_const_ref = member_returns_const_ref;
        op->is_noexcept = op_noexcept;
        op->is_private = member_private;
        methods.push_back(op);
        continue;
      }
    }
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a field or method name");
      skip_statement();
      continue;
    }
    if (peek(1).kind == TokenKind::LParen || peek(1).kind == TokenKind::Less) {
      if (member_is_const) {
        error(peek(), DiagId::SemaUnsupported,
              "const return types are not implemented yet");
        skip_statement();
        continue;
      }
      const InternedString method_name = intern(advance());
      std::vector<InternedString> method_type_params;
      std::vector<ast::ConstraintExpr*> method_type_constraints;
      std::vector<bool> method_value_params;
      if (match(TokenKind::Less)) {
        do {
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken,
                  "expected a method type parameter name");
            break;
          }
          method_type_params.push_back(intern(advance()));
          bool is_value_param = false;
          if (match(TokenKind::Colon)) {
            if (at(TokenKind::KwIsize) &&
                (peek(1).kind == TokenKind::Comma ||
                 peek(1).kind == TokenKind::Greater)) {
              advance();
              is_value_param = true;
              method_type_constraints.push_back(nullptr);
            } else {
              method_type_constraints.push_back(parse_constraint());
            }
          } else {
            method_type_constraints.push_back(nullptr);
          }
          method_value_params.push_back(is_value_param);
        } while (match(TokenKind::Comma));
        if (!consume_greater()) {
          error_expected("'>'");
          skip_statement();
          continue;
        }
      }
      ScopedTypeParams method_type_params_scope(*this, method_type_params, interner_);
      if (!expect(TokenKind::LParen, "'('")) {
        skip_statement();
        continue;
      }
      std::vector<ast::Param> params = parse_params();
      if (!expect(TokenKind::RParen, "')'")) {
        skip_statement();
        continue;
      }
      const bool is_const_method = match(TokenKind::KwConst);
      const bool method_noexcept = match(TokenKind::KwNoexcept);
      const bool is_move_method = match(TokenKind::KwMove);
      if (is_move_method && is_const_method) {
        error(peek(), DiagId::SemaUnsupported,
              "a method cannot be both const and move");
      }
      if (is_move_method && member_is_static) {
        error(peek(), DiagId::SemaUnsupported,
              "a static method cannot have a move receiver");
      }
      if (!at(TokenKind::LBrace)) {
        error_expected("'{' for a method body");
        skip_statement();
        continue;
      }
      ast::BlockStmt* body = parse_block();
      if (body == nullptr) continue;
      if (member_is_static && is_const_method) {
        error(peek(), DiagId::SemaUnsupported, "a static method cannot be const");
        continue;
      }
      ast::FuncDecl* method = program_.make<ast::FuncDecl>(
          finish(member_start), ast::Visibility::None, member_is_unsafe, false, type,
          method_name, std::move(params), body);
      method->type_params = std::move(method_type_params);
      method->type_constraints = std::move(method_type_constraints);
      method->value_params = std::move(method_value_params);
      method->is_const_method = is_const_method;
      method->is_move_method = is_move_method;
      method->is_static_method = member_is_static;
      method->returns_ref = member_returns_ref;
      method->returns_const_ref = member_returns_const_ref;
      method->is_noexcept = method_noexcept;
      method->is_private = member_private;
      methods.push_back(method);
      continue;
    }

    if (member_is_static) {
      error(peek(), DiagId::SemaUnsupported, "static fields are not supported");
      skip_statement();
      continue;
    }

    do {
      const Token& field_name = advance();
      ast::FieldDecl field;
      field.span = field_name.span;
      field.type = type;
      field.name = intern(field_name);
      field.is_private = member_private;
      field.is_const = member_is_const;
      if (match(TokenKind::Equal)) {
        field.default_init = parse_expression();
        if (field.default_init == nullptr) break;
      }
      fields.push_back(field);
    } while (match(TokenKind::Comma));
    if (!expect(TokenKind::Semicolon, "';'")) {
      skip_statement();
    }
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
    return nullptr;
  }
  match(TokenKind::Semicolon);  // tolerate an optional trailing semicolon

  auto* declaration = program_.make<ast::StructDecl>(
      finish(start), visibility, name, std::move(fields), std::move(methods), layout,
      is_class, std::move(interfaces), std::move(type_params));
  declaration->type_constraints = std::move(type_constraints);
  declaration->value_params = std::move(value_params);
  program_.structs.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}

bool Parser::type_alias_ahead() const {
  if (!at(TokenKind::Identifier) || token_text(peek()) != "type") return false;
  if (peek(1).kind != TokenKind::Identifier) return false;
  std::size_t i = 2;
  if (peek(i).kind == TokenKind::Less) {
    int depth = 0;
    bool done = false;
    while (!done) {
      const TokenKind kind = peek(i).kind;
      if (kind == TokenKind::EndOfFile) return false;
      if (kind == TokenKind::Less) {
        ++depth;
      } else if (kind == TokenKind::Greater) {
        --depth;
        if (depth == 0) done = true;
      } else if (kind == TokenKind::ShiftRight) {
        depth -= 2;
        if (depth <= 0) done = true;
      }
      ++i;
    }
  }
  return peek(i).kind == TokenKind::Equal;
}

ast::TypeAliasDecl* Parser::parse_type_alias(ast::Visibility visibility) {
  const Span start = peek().span;
  advance();  // 'type'
  const InternedString name = intern(advance());
  std::vector<InternedString> type_params;
  std::vector<ast::ConstraintExpr*> type_constraints;
  std::vector<bool> value_params;
  if (match(TokenKind::Less)) {
    do {
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a type parameter name");
        break;
      }
      type_params.push_back(intern(advance()));
      bool is_value_param = false;
      if (match(TokenKind::Colon)) {
        // `<N: isize>` declares a compile-time value parameter (S10.3.R10).
        if (at(TokenKind::KwIsize) &&
            (peek(1).kind == TokenKind::Comma || peek(1).kind == TokenKind::Greater)) {
          advance();
          is_value_param = true;
          type_constraints.push_back(nullptr);
        } else {
          type_constraints.push_back(parse_constraint());
        }
      } else {
        type_constraints.push_back(nullptr);
      }
      value_params.push_back(is_value_param);
    } while (match(TokenKind::Comma));
    if (!expect(TokenKind::Greater, "'>'")) {
      skip_top_item();
      return nullptr;
    }
  }
  if (!expect(TokenKind::Equal, "'=' in a type alias")) {
    skip_top_item();
    return nullptr;
  }
  ast::TypeExpr* target = parse_type();
  if (target == nullptr) {
    skip_top_item();
    return nullptr;
  }
  if (!expect(TokenKind::Semicolon, "';'")) {
    skip_top_item();
    return nullptr;
  }
  auto* declaration = program_.make<ast::TypeAliasDecl>(
      finish(start), visibility, name, target);
  declaration->type_params = std::move(type_params);
  declaration->type_constraints = std::move(type_constraints);
  declaration->value_params = std::move(value_params);
  program_.type_aliases.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}

std::vector<ast::FuncDecl*> Parser::parse_extend_methods() {
  std::vector<ast::FuncDecl*> methods;
  if (!expect(TokenKind::LBrace, "'{'")) return methods;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if (at(TokenKind::KwStatic)) {
      error(peek(), DiagId::SemaUnsupported,
            "an extension cannot declare a static method");
      skip_statement();
      continue;
    }
    const Span member_start = peek().span;
    bool returns_ref = false;
    bool returns_const_ref = false;
    if (match(TokenKind::KwRef)) {
      returns_ref = true;
    } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
      advance();  // 'const'
      advance();  // 'ref'
      returns_ref = true;
      returns_const_ref = true;
    }
    ast::TypeExpr* type = parse_type();
    if (type == nullptr) {
      skip_statement();
      continue;
    }
    if (at(TokenKind::Identifier) && token_text(peek()) == "operator") {
      error(peek(), DiagId::SemaUnsupported,
            "operators cannot be declared in an extension");
      skip_statement();
      continue;
    }
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected an extension method name");
      skip_statement();
      continue;
    }
    if (peek(1).kind != TokenKind::LParen && peek(1).kind != TokenKind::Less) {
      error(peek(), DiagId::ParseExpectedToken,
            "expected '(' or '<' after the method name");
      skip_statement();
      continue;
    }
    const InternedString method_name = intern(advance());
    std::vector<InternedString> method_type_params;
    std::vector<ast::ConstraintExpr*> method_type_constraints;
    std::vector<bool> method_value_params;
    if (match(TokenKind::Less)) {
      do {
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken,
                "expected a method type parameter name");
          break;
        }
        method_type_params.push_back(intern(advance()));
        bool is_value_param = false;
        if (match(TokenKind::Colon)) {
          if (at(TokenKind::KwIsize) &&
              (peek(1).kind == TokenKind::Comma ||
               peek(1).kind == TokenKind::Greater)) {
            advance();
            is_value_param = true;
            method_type_constraints.push_back(nullptr);
          } else {
            method_type_constraints.push_back(parse_constraint());
          }
        } else {
          method_type_constraints.push_back(nullptr);
        }
        method_value_params.push_back(is_value_param);
      } while (match(TokenKind::Comma));
      if (!consume_greater()) {
        error_expected("'>'");
        skip_statement();
        continue;
      }
    }
    ScopedTypeParams method_type_params_scope(*this, method_type_params, interner_);
    advance();  // '('
    std::vector<ast::Param> params = parse_params();
    if (!expect(TokenKind::RParen, "')'")) {
      skip_statement();
      continue;
    }
    const bool is_const_method = match(TokenKind::KwConst);
    const bool method_noexcept = match(TokenKind::KwNoexcept);
    const bool is_move_method = match(TokenKind::KwMove);
    if (is_move_method && is_const_method) {
      error(peek(), DiagId::SemaUnsupported,
            "a method cannot be both const and move");
    }
    if (!at(TokenKind::LBrace)) {
      error_expected("'{' for an extension method body");
      skip_statement();
      continue;
    }
    ast::BlockStmt* body = parse_block();
    if (body == nullptr) continue;
    ast::FuncDecl* method = program_.make<ast::FuncDecl>(
        finish(member_start), ast::Visibility::None, false, false, type, method_name,
        std::move(params), body);
    method->type_params = std::move(method_type_params);
    method->type_constraints = std::move(method_type_constraints);
    method->value_params = std::move(method_value_params);
    method->is_const_method = is_const_method;
    method->is_move_method = is_move_method;
    method->returns_ref = returns_ref;
    method->returns_const_ref = returns_const_ref;
    method->is_noexcept = method_noexcept;
    methods.push_back(method);
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
  }
  match(TokenKind::Semicolon);
  return methods;
}

ast::InterfaceDecl* Parser::parse_interface_decl(ast::Visibility visibility,
                                                    bool is_sealed) {
  const Span start = peek().span;
  advance();  // 'interface'
  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected an interface name");
    skip_top_item();
    return nullptr;
  }
  const InternedString name = intern(advance());

  std::vector<InternedString> type_params;
  if (match(TokenKind::Less)) {
    do {
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a type parameter name");
        break;
      }
      type_params.push_back(intern(advance()));
    } while (match(TokenKind::Comma));
    if (!consume_greater()) {
      error_expected("'>'");
      skip_top_item();
      return nullptr;
    }
  }

  std::vector<ast::TypeExpr*> supers;
  if (match(TokenKind::Colon)) {
    do {
      ast::TypeExpr* super = parse_type();
      if (super == nullptr) break;
      supers.push_back(super);
    } while (match(TokenKind::Comma));
  }
  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_top_item();
    return nullptr;
  }

  std::vector<ast::InterfaceMethodDecl> methods;
  while (!at(TokenKind::RBrace) && !at_end()) {
    bool modifier_static = false;
    if (match(TokenKind::KwStatic)) modifier_static = true;
    bool modifier_virtual = false;
    bool modifier_override = false;
    bool modifier_final = false;
    while (at(TokenKind::KwVirtual) || at(TokenKind::KwOverride) ||
           at(TokenKind::KwFinal)) {
      if (at(TokenKind::KwVirtual)) modifier_virtual = true;
      if (at(TokenKind::KwOverride)) modifier_override = true;
      if (at(TokenKind::KwFinal)) modifier_final = true;
      advance();
    }
    if (modifier_static && (modifier_virtual || modifier_override || modifier_final)) {
      error(peek(), DiagId::SemaUnsupported,
            "a static interface member cannot be virtual, override, or final");
      skip_statement();
      continue;
    }
    ast::InterfaceMethodDecl method;
    method.span = peek().span;
    method.is_static = modifier_static;
    method.is_virtual = modifier_virtual;
    method.is_override = modifier_override;
    method.is_final = modifier_final;
    if (match(TokenKind::KwRef)) {
      method.returns_ref = true;
    } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
      advance();
      advance();
      method.returns_ref = true;
      method.returns_const_ref = true;
    }
    method.return_type = parse_type();
    if (method.return_type == nullptr) {
      skip_statement();
      continue;
    }
    if (at(TokenKind::Identifier) && token_text(peek()) == "operator") {
      std::string symbol;
      std::size_t symbol_tokens = 0;
      if (peek(1).kind == TokenKind::LBracket && peek(2).kind == TokenKind::RBracket) {
        symbol = "[]";
        symbol_tokens = 3;
      } else if (const char* text = operator_symbol_text(peek(1).kind);
                 text != nullptr) {
        symbol = text;
        symbol_tokens = 2;
      }
      if (!symbol.empty()) {
        advance();  // 'operator'
        for (std::size_t i = 1; i < symbol_tokens; ++i) advance();
        if (!expect(TokenKind::LParen, "'('")) {
          skip_statement();
          continue;
        }
        method.params = parse_params();
        if (!expect(TokenKind::RParen, "')'")) {
          skip_statement();
          continue;
        }
        const bool method_const = match(TokenKind::KwConst);
        method.is_const = method_const;
        if (modifier_static) {
          if (!binary_operator_symbol(symbol)) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static interface operator must be a binary arithmetic, bit, shift, or comparison operator");
            skip_statement();
            continue;
          }
          if (method.params.size() != 2) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static interface binary operator must take exactly two parameters");
            skip_statement();
            continue;
          }
          if (method_const) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static interface operator cannot be const");
            skip_statement();
            continue;
          }
          if (at(TokenKind::LBrace)) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static interface member cannot have a default body");
            (void)parse_block();
            continue;
          }
          if (!expect(TokenKind::Semicolon, "';'")) {
            skip_statement();
            continue;
          }
        } else {
          const bool unary_sign =
              method.params.empty() && (symbol == "+" || symbol == "-");
          if (binary_operator_symbol(symbol) && !unary_sign) {
            error(peek(), DiagId::SemaUnsupported,
                  "binary interface operators must be static");
            skip_statement();
            continue;
          }
          if (at(TokenKind::LBrace)) {
            method.body = parse_block();
          } else if (!expect(TokenKind::Semicolon, "';'")) {
            skip_statement();
          }
        }
        method.name = interner_.intern("operator" + symbol);
        method.is_operator = true;
        method.operator_symbol = interner_.intern(symbol);
        methods.push_back(method);
        continue;
      }
    }
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected an interface method name");
      skip_statement();
      continue;
    }
    method.name = intern(advance());
    std::vector<InternedString> method_type_params;
    std::vector<ast::ConstraintExpr*> method_type_constraints;
    std::vector<bool> method_value_params;
    if (at(TokenKind::Less)) {
      if (!modifier_static) {
        error(peek(), DiagId::SemaUnsupported,
              "interface method-level type parameters are only supported on static methods");
        skip_statement();
        continue;
      }
      advance();  // '<'
      do {
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken,
                "expected a method type parameter name");
          break;
        }
        method_type_params.push_back(intern(advance()));
        bool is_value_param = false;
        if (match(TokenKind::Colon)) {
          if (at(TokenKind::KwIsize) &&
              (peek(1).kind == TokenKind::Comma ||
               peek(1).kind == TokenKind::Greater)) {
            advance();
            is_value_param = true;
            method_type_constraints.push_back(nullptr);
          } else {
            method_type_constraints.push_back(parse_constraint());
          }
        } else {
          method_type_constraints.push_back(nullptr);
        }
        method_value_params.push_back(is_value_param);
      } while (match(TokenKind::Comma));
      if (!consume_greater()) {
        error_expected("'>'");
        skip_statement();
        continue;
      }
    }
    ScopedTypeParams method_type_params_scope(*this, method_type_params, interner_);
    if (!expect(TokenKind::LParen, "'('")) {
      skip_statement();
      continue;
    }
    method.params = parse_params();
    if (!expect(TokenKind::RParen, "')'")) {
      skip_statement();
      continue;
    }
    const bool method_const = match(TokenKind::KwConst);
    method.is_const = method_const;
    if (modifier_static) {
      if (method_const) {
        error(peek(), DiagId::SemaUnsupported,
              "a static interface method cannot be const");
        skip_statement();
        continue;
      }
      if (at(TokenKind::LBrace)) {
        method.body = parse_block();
      } else if (!expect(TokenKind::Semicolon, "';'")) {
        skip_statement();
      }
    } else if (at(TokenKind::LBrace)) {
      method.body = parse_block();
    } else if (!expect(TokenKind::Semicolon, "';'")) {
      skip_statement();
    }
    method.type_params = std::move(method_type_params);
    method.type_constraints = std::move(method_type_constraints);
    method.value_params = std::move(method_value_params);
    methods.push_back(method);
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
    return nullptr;
  }
  match(TokenKind::Semicolon);

  auto* declaration = program_.make<ast::InterfaceDecl>(
      finish(start), visibility, name, std::move(methods), std::move(supers),
      std::move(type_params));
  declaration->is_sealed = is_sealed;
  program_.interfaces.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}

ast::VariantDecl* Parser::parse_variant_decl(ast::Visibility visibility,
                                             ast::LayoutSpec layout) {
  const Span start = peek().span;
  advance();  // 'variant'
  if (layout.packed || layout.align != 0) {
    error(peek(), DiagId::SemaUnsupported,
          "layout modifiers are not allowed on variants");
  }
  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected a variant name");
    skip_top_item();
    return nullptr;
  }
  const InternedString name = intern(advance());
  std::vector<InternedString> type_params;
  std::vector<ast::ConstraintExpr*> type_constraints;
  if (match(TokenKind::Less)) {
    do {
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a type parameter name");
        break;
      }
      type_params.push_back(intern(advance()));
      if (match(TokenKind::Colon)) {
        type_constraints.push_back(parse_constraint());
      } else {
        type_constraints.push_back(nullptr);
      }
    } while (match(TokenKind::Comma));
    if (!consume_greater()) {
      error_expected("'>'");
      skip_top_item();
      return nullptr;
    }
  }
  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_top_item();
    return nullptr;
  }

  std::vector<ast::VariantAltDecl> alternatives;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected an alternative name");
      skip_statement();
      continue;
    }
    ast::VariantAltDecl alternative;
    alternative.span = peek().span;
    alternative.name = intern(advance());
    if (!at(TokenKind::Semicolon)) {
      do {
        ast::TypeExpr* type = parse_type();
        if (type == nullptr) break;
        alternative.payload.push_back(type);
      } while (match(TokenKind::Comma));
    }
    if (!expect(TokenKind::Semicolon, "';'")) skip_statement();
    alternatives.push_back(alternative);
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
    return nullptr;
  }
  match(TokenKind::Semicolon);
  if (alternatives.size() < 2) {
    error(peek(), DiagId::SemaTypeMismatch, "a variant needs at least two alternatives");
  }

  auto* declaration = program_.make<ast::VariantDecl>(finish(start), visibility, name,
                                                     std::move(alternatives));
  declaration->type_params = std::move(type_params);
  declaration->type_constraints = std::move(type_constraints);
  program_.variants.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}

ast::UnionDecl* Parser::parse_union_decl(ast::Visibility visibility,
                                         ast::LayoutSpec layout) {
  const Span start = peek().span;
  advance();  // 'union'

  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected a union name");
    skip_top_item();
    return nullptr;
  }
  const InternedString name = intern(advance());
  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_top_item();
    return nullptr;
  }

  std::vector<ast::FieldDecl> fields;
  bool section_private = false;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if ((at(TokenKind::KwPublic) || at(TokenKind::KwPrivate)) &&
        peek(1).kind == TokenKind::Colon) {
      section_private = at(TokenKind::KwPrivate);
      advance();
      advance();
      continue;
    }
    const Token member_start = peek();
    ast::TypeExpr* type = parse_type();
    if (type == nullptr) {
      skip_statement();
      continue;
    }
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a union member name");
      skip_statement();
      continue;
    }
    if (peek(1).kind == TokenKind::LParen) {
      error(member_start, DiagId::SemaUnsupported, "unions cannot declare methods");
      skip_statement();
      continue;
    }
    do {
      const Token& field_name = advance();
      ast::FieldDecl field;
      field.span = field_name.span;
      field.type = type;
      field.name = intern(field_name);
      field.is_private = section_private;
      fields.push_back(field);
    } while (match(TokenKind::Comma));
    if (!expect(TokenKind::Semicolon, "';'")) skip_statement();
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
    return nullptr;
  }
  match(TokenKind::Semicolon);

  auto* declaration = program_.make<ast::UnionDecl>(finish(start), visibility, name,
                                                    std::move(fields), layout);
  program_.unions.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}

ast::EnumDecl* Parser::parse_enum_decl(ast::Visibility visibility) {
  const Span start = peek().span;
  advance();  // 'enum'

  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected an enum name");
    skip_top_item();
    return nullptr;
  }
  const InternedString name = intern(advance());
  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_top_item();
    return nullptr;
  }

  std::vector<ast::EnumVariantDecl> variants;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected an enum variant name");
      skip_statement();
      continue;
    }
    const Token& variant_token = advance();
    ast::EnumVariantDecl variant;
    variant.span = variant_token.span;
    variant.name = intern(variant_token);
    if (match(TokenKind::Equal)) {
      bool negative = false;
      if (at(TokenKind::Minus)) {
        negative = true;
        advance();
      } else {
        match(TokenKind::Plus);
      }
      if (!at(TokenKind::IntegerLiteral)) {
        error(peek(), DiagId::ParseExpectedToken,
              "enum value must be an integer literal");
        skip_statement();
        continue;
      }
      const Token& value = advance();
      variant.has_value = true;
      variant.value = negative ? -static_cast<std::int64_t>(value.int_value)
                               : static_cast<std::int64_t>(value.int_value);
    }
    variants.push_back(variant);
    if (!match(TokenKind::Comma)) break;
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
    return nullptr;
  }
  match(TokenKind::Semicolon);

  auto* declaration = program_.make<ast::EnumDecl>(finish(start), visibility, name,
                                                  std::move(variants));
  program_.enums.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}

void Parser::skip_top_item() {
  int depth = 0;
  while (!at_end()) {
    const TokenKind kind = peek().kind;
    if (kind == TokenKind::LBrace) {
      ++depth;
      advance();
      continue;
    }
    if (kind == TokenKind::RBrace) {
      advance();
      if (depth > 0) --depth;
      if (depth == 0) return;
      continue;
    }
    if (kind == TokenKind::Semicolon && depth == 0) {
      advance();
      return;
    }
    advance();
  }
}

void Parser::skip_statement() {
  int depth = 0;
  while (!at_end()) {
    const TokenKind kind = peek().kind;
    if (kind == TokenKind::LBrace) {
      ++depth;
      advance();
      continue;
    }
    if (kind == TokenKind::RBrace) {
      if (depth == 0) return;  // leave the enclosing block's '}' for parse_block
      --depth;
      advance();
      if (depth == 0) return;
      continue;
    }
    if (kind == TokenKind::Semicolon && depth == 0) {
      advance();
      return;
    }
    advance();
  }
}

bool Parser::at_primitive_type() const { return is_primitive_kind(peek().kind); }

ast::ConstraintExpr* Parser::parse_constraint() {
  ast::ConstraintExpr* left = parse_constraint_term();
  while (left != nullptr && match(TokenKind::Pipe)) {
    ast::ConstraintExpr* right = parse_constraint_term();
    if (right == nullptr) return nullptr;
    left = program_.make<ast::ConstraintExpr>(
        finish(left->span), ast::ConstraintExpr::Kind::Or, nullptr, left, right);
  }
  return left;
}

ast::ConstraintExpr* Parser::parse_constraint_term() {
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  ast::ConstraintExpr* left = nullptr;
  if (match(TokenKind::LParen)) {
    left = parse_constraint();
    if (left == nullptr) return nullptr;
    if (!expect(TokenKind::RParen, "')'")) return nullptr;
  } else if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::LParen) {
    const Token& name = peek();
    const InternedString predicate = intern(advance());
    advance();  // '('
    ast::TypeExpr* argument = parse_type();
    if (argument == nullptr) return nullptr;
    if (!expect(TokenKind::RParen, "')'")) return nullptr;
    left = program_.make<ast::ConstraintExpr>(
        name.span, ast::ConstraintExpr::Kind::Atom, nullptr, nullptr, nullptr);
    left->predicate = predicate;
    left->predicate_arg = argument;
  } else {
    ast::TypeExpr* atom = parse_type();
    if (atom == nullptr) return nullptr;
    left = program_.make<ast::ConstraintExpr>(
        atom->span, ast::ConstraintExpr::Kind::Atom, atom, nullptr, nullptr);
  }
  while (left != nullptr && match(TokenKind::Ampersand)) {
    ast::ConstraintExpr* right = parse_constraint_term();
    if (right == nullptr) return nullptr;
    left = program_.make<ast::ConstraintExpr>(
        left->span, ast::ConstraintExpr::Kind::And, nullptr, left, right);
  }
  return left;
}

ast::TypeExpr* Parser::parse_type() {
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  const Span start = peek().span;
  bool is_const = false;
  bool is_weak = false;
  bool is_dynamic = false;
  bool is_unsafe = false;
  bool is_delegate = false;
  if (at(TokenKind::Identifier) && token_text(peek()) == "delegate" &&
      peek(1).kind == TokenKind::LParen) {
    advance();
    is_delegate = true;
  }
  while (true) {
    if (match(TokenKind::KwConst)) {
      is_const = true;
    } else if (match(TokenKind::KwWeak)) {
      is_weak = true;
    } else if (match(TokenKind::KwDynamic)) {
      is_dynamic = true;
    } else if (match(TokenKind::KwUnsafe)) {
      is_unsafe = true;
    } else {
      break;
    }
  }

  ast::TypeExpr* type = parse_type_core();
  if (type == nullptr) return nullptr;
  if (is_const) {
    // A leading `const` qualifies the pointee/element for pointer/array types
    // (`const T*` / `const T[]`), otherwise the type itself.
    ast::TypeExpr* target = type;
    while (true) {
      if (target->kind == ast::NodeKind::PointerType) {
        target = static_cast<ast::PointerType*>(target)->element;
      } else if (target->kind == ast::NodeKind::ArrayType) {
        target = static_cast<ast::ArrayType*>(target)->element;
      } else {
        break;
      }
    }
    if (target != nullptr) target->is_const = true;
  }
  type->is_weak = is_weak || type->is_weak;
  type->is_dynamic = is_dynamic || type->is_dynamic;
  if (is_unsafe) {
    if (type->kind != ast::NodeKind::FunctionType) {
      error(peek(), DiagId::SemaUnsupported,
            "'unsafe' applies only to function types");
    } else {
      static_cast<ast::FunctionType*>(type)->is_unsafe = true;
    }
  }
  if (is_delegate) {
    if (type->kind != ast::NodeKind::FunctionType) {
      error(peek(), DiagId::SemaUnsupported,
            "'delegate' applies only to function types");
    } else {
      static_cast<ast::FunctionType*>(type)->is_delegate = true;
    }
  }

  std::size_t suffix_depth = 0;
  // Array suffixes are collected per pointer segment and folded outermost-first, so
  // `T[2][4]` is two `T[4]` rows and `[]` may only be the first array suffix.
  std::vector<ast::Node*> pending_lengths;
  const auto flush_arrays = [&]() {
    if (pending_lengths.empty()) return;
    for (std::size_t i = 0; i < pending_lengths.size(); ++i) {
      if (pending_lengths[i] == nullptr && i != 0) {
        error(peek(), DiagId::ParseUnexpectedToken,
              "'[]' must be the first (outermost) array suffix");
      }
    }
    ast::TypeExpr* built = type;
    for (std::size_t i = pending_lengths.size(); i-- > 0;) {
      built = program_.make<ast::ArrayType>(finish(start), built, pending_lengths[i]);
    }
    type = built;
    pending_lengths.clear();
  };
  while (!at_end()) {
    if (match(TokenKind::Star)) {
      if (++suffix_depth > max_nesting_) {
        error(peek(), DiagId::ParseNestingTooDeep,
              "nesting exceeds the " + std::to_string(max_nesting_) + "-level limit");
        return nullptr;
      }
      flush_arrays();
      type = program_.make<ast::PointerType>(finish(start), type);
      continue;
    }
    if (match(TokenKind::LBracket)) {
      if (++suffix_depth > max_nesting_) {
        error(peek(), DiagId::ParseNestingTooDeep,
              "nesting exceeds the " + std::to_string(max_nesting_) + "-level limit");
        return nullptr;
      }
      if (at(TokenKind::RBracket)) {
        // `T[]`: one-dimensional RC array; only valid as the first array suffix.
        advance();
        pending_lengths.push_back(nullptr);
        continue;
      }
      if (at(TokenKind::Comma)) {
        error(peek(), DiagId::ParseUnexpectedToken,
              "dynamic arrays are one-dimensional; write 'T[][N]' for rows of static arrays");
        while (!at_end() && !at(TokenKind::RBracket)) advance();
        if (!expect(TokenKind::RBracket, "']'")) return type;
        pending_lengths.push_back(nullptr);
        continue;
      }
      ast::Expr* length = parse_expression();
      if (length == nullptr) return type;
      if (at(TokenKind::Comma)) {
        error(peek(), DiagId::ParseUnexpectedToken,
              "a static array type takes one length per bracket; write 'T[2][3]'");
        while (!at_end() && !at(TokenKind::RBracket)) advance();
      }
      if (!expect(TokenKind::RBracket, "']'")) return type;
      pending_lengths.push_back(length);
      continue;
    }
    if (match(TokenKind::KwConst)) {
      // Trailing const qualifies the pointer/array itself (`T* const`).
      flush_arrays();
      type->is_const = true;
      continue;
    }
    break;
  }
  flush_arrays();
  return type;
}

ast::TypeExpr* Parser::parse_type_core() {
  const Span start = peek().span;
  if (match(TokenKind::LParen)) {
    std::vector<ast::TypeExpr*> params;
    if (!at(TokenKind::RParen)) {
      do {
        ast::TypeExpr* param = parse_type();
        if (param == nullptr) break;
        params.push_back(param);
      } while (match(TokenKind::Comma));
    }
    if (!expect(TokenKind::RParen, "')'")) return nullptr;
    if (!expect(TokenKind::FatArrow, "'=>' in a function type")) return nullptr;
    ast::TypeExpr* return_type = parse_type();
    if (return_type == nullptr) return nullptr;
    const bool is_noexcept = match(TokenKind::KwNoexcept);
    return program_.make<ast::FunctionType>(finish(start), std::move(params),
                                            return_type, false, is_noexcept);
  }
  if (at_primitive_type() || at(TokenKind::KwSelf)) {
    const Token& token = peek();
    const InternedString name = intern(token);
    advance();
    return program_.make<ast::NamedType>(token.span, name, true);
  }
  if (at(TokenKind::Identifier)) {
    const Token& token = peek();
    std::string dotted(token_text(token));
    InternedString name = intern(token);
    advance();
    // Unit-qualified type name (`a.b.T`, S15.3.R03): dots are part of the logical name.
    while (at(TokenKind::Dot) && peek(1).kind == TokenKind::Identifier) {
      advance();
      dotted += ".";
      dotted += std::string(token_text(peek()));
      advance();
    }
    if (dotted.find('.') != std::string::npos) {
      name = interner_.intern(dotted);
    }
    if (match(TokenKind::Less)) {
      std::vector<ast::TypeExpr*> args;
      std::vector<ast::Expr*> value_args;
      if (!at_greater()) {
        do {
          // A value argument starts with an integer literal (S10.3.R10); the declaration
          // decides per position whether it is a type or a value.
          if (at(TokenKind::IntegerLiteral) ||
              (at(TokenKind::Minus) && peek(1).kind == TokenKind::IntegerLiteral)) {
            // parse_unary stops before binary operators so  terminates the list.
            ast::Expr* value = parse_unary();
            if (value == nullptr) break;
            args.push_back(nullptr);
            value_args.push_back(value);
            continue;
          }
          ast::TypeExpr* argument = parse_type();
          if (argument == nullptr) break;
          args.push_back(argument);
          value_args.push_back(nullptr);
        } while (match(TokenKind::Comma));
      }
      if (!consume_greater()) {
        error_expected("'>'");
        return nullptr;
      }
      auto* generic = program_.make<ast::GenericType>(finish(token.span), name,
                                                      std::move(args));
      generic->value_args = std::move(value_args);
      return generic;
    }
    return program_.make<ast::NamedType>(token.span, name, false);
  }
  error(peek(), DiagId::ParseExpectedToken,
        "expected a type, found " + std::string(token_kind_name(peek().kind)));
  return nullptr;
}

std::vector<ast::Param> Parser::parse_params(bool* variadic) {
  std::vector<ast::Param> params;
  if (at(TokenKind::RParen)) return params;

  do {
    if (at(TokenKind::Ellipsis)) {
      advance();
      if (variadic != nullptr) *variadic = true;
      break;
    }
    ast::Param param;
    param.span = peek().span;
    if (match(TokenKind::KwRef)) {
      param.mode = ast::ParamMode::Ref;
    } else if (match(TokenKind::KwMove)) {
      param.mode = match(TokenKind::KwRef) ? ast::ParamMode::MoveRef : ast::ParamMode::Move;
    } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
      advance();
      advance();
      param.mode = ast::ParamMode::ConstRef;
    } else if (match(TokenKind::KwConst)) {
      param.mode = ast::ParamMode::Const;
    }

    param.type = parse_type();
    if (param.type == nullptr) {
      // Skip to the end of the parameter list so parsing can continue.
      while (!at_end() && !at(TokenKind::RParen) && !at(TokenKind::Comma)) advance();
    } else if (at(TokenKind::Identifier)) {
      param.name = intern(advance());
      param.span = finish(param.span);
      if (match(TokenKind::Equal)) param.default_value = parse_expression();
    } else {
      error(peek(), DiagId::ParseExpectedToken,
            "expected a parameter name, found " + std::string(token_kind_name(peek().kind)));
      while (!at_end() && !at(TokenKind::RParen) && !at(TokenKind::Comma)) advance();
    }
    params.push_back(param);
  } while (match(TokenKind::Comma));

  return params;
}

ast::BlockStmt* Parser::parse_block() {
  const Span start = peek().span;
  if (!expect(TokenKind::LBrace, "'{'")) return nullptr;

  auto* block = program_.make<ast::BlockStmt>(start);
  while (!at(TokenKind::RBrace) && !at_end()) {
    const std::size_t before = pos_;
    ast::Stmt* statement = parse_statement();
    if (statement != nullptr) block->stmts.push_back(statement);
    if (pos_ == before) advance();
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    block->span = finish(start);
    return block;
  }
  block->span = finish(start);
  return block;
}

bool Parser::generic_decl_ahead(std::size_t less_pos) const {
  // `G<...> name` at statement start, where G may be a generic type from another unit.
  int depth = 0;
  std::size_t i = less_pos;
  while (true) {
    const TokenKind kind = peek(i).kind;
    if (kind == TokenKind::EndOfFile) return false;
    if (kind == TokenKind::Less) {
      ++depth;
    } else if (kind == TokenKind::Greater) {
      --depth;
      if (depth == 0) {
        ++i;
        break;
      }
    } else if (kind == TokenKind::ShiftRight) {
      depth -= 2;
      if (depth <= 0) {
        ++i;
        break;
      }
    }
    ++i;
  }
  if (peek(i).kind != TokenKind::Identifier) return false;
  const TokenKind after = peek(i + 1).kind;
  return after == TokenKind::Equal || after == TokenKind::Semicolon ||
         after == TokenKind::Comma || after == TokenKind::LBracket ||
         after == TokenKind::Star;
}

bool Parser::at_decl_statement() const {
  const TokenKind kind = peek().kind;
  if (kind == TokenKind::KwConst || kind == TokenKind::KwAuto ||
      kind == TokenKind::KwDynamic) {
    return true;
  }
  if (is_primitive_kind(kind) || kind == TokenKind::KwSelf) return true;
  if (kind != TokenKind::Identifier) return false;
  if (token_text(peek()) == "delegate" && peek(1).kind == TokenKind::LParen) {
    return true;
  }
  // In a dotted name the token after the last component distinguishes a qualified
  // declaration from a member call, even when the first component is a known type.
  if (peek(1).kind == TokenKind::Dot) {
    std::size_t look = 1;
    while (peek(look).kind == TokenKind::Dot && peek(look + 1).kind == TokenKind::Identifier) {
      look += 2;
    }
    if (peek(look).kind == TokenKind::Less) return generic_decl_ahead(look);
    if (declared_types_.contains(std::string(token_text(peek(look - 1))))) {
      // `obj.Item[i] = value` can still be a field access when Item is also a type.
      // Walk complete type suffixes, then look for the declaration's variable name.
      while (true) {
        if (peek(look).kind == TokenKind::Star || peek(look).kind == TokenKind::KwConst) {
          ++look;
        } else if (peek(look).kind == TokenKind::LBracket) {
          std::size_t depth = 1;
          while (depth != 0) {
            const TokenKind next = peek(++look).kind;
            if (next == TokenKind::EndOfFile || next == TokenKind::Semicolon) return false;
            if (next == TokenKind::LBracket) ++depth;
            if (next == TokenKind::RBracket) --depth;
          }
          ++look;
        } else {
          break;
        }
      }
    }
    return peek(look).kind == TokenKind::Identifier;
  }
  if (peek(1).kind == TokenKind::LParen || generic_type_access_ahead(1)) return false;
  // A known user type or a generic type parameter starts a declaration, including
  // pointer/array declarators (`P* q`, `T[] a`).
  const std::string type_name(token_text(peek()));
  if (declared_types_.contains(type_name) || scoped_type_params_.contains(type_name)) {
    return true;
  }
  // Builtin value/error type names are not in `declared_types_` but still start a
  // declaration with pointer/array declarators (`String[] parts`).
  if (type_name == "String" || type_name == "Error" || type_name == "Exception" ||
      type_name == "IndexError" || type_name == "NullReferenceError" ||
      type_name == "TypeCastError" || type_name == "WeakExpiredError" ||
      type_name == "BorrowConflictError" || type_name == "InvalidOperationError" ||
      type_name == "ArithmeticError" || type_name == "OutOfMemoryError" ||
      type_name == "ThreadStartError") {
    return true;
  }
  // Generic type names (local or imported) start a declaration: `G<int> value = ...`.
  if (peek(1).kind == TokenKind::Less && generic_decl_ahead(1)) return true;
  return peek(1).kind == TokenKind::Identifier;
}

ast::Stmt* Parser::parse_statement() {
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  switch (peek().kind) {
    case TokenKind::LBrace: return parse_block();
    case TokenKind::Semicolon: {
      const Token& token = advance();
      return program_.make<ast::EmptyStmt>(token.span);
    }
    case TokenKind::KwReturn: return parse_return_statement();
    case TokenKind::KwIf: return parse_if_statement();
    case TokenKind::KwWhile: return parse_while_statement();
    case TokenKind::KwFor:
      return peek(1).kind == TokenKind::LParen ? parse_for_statement()
                                               : parse_for_in_statement();
    case TokenKind::KwUnsafe: return parse_unsafe_statement();
    case TokenKind::KwMatch: return parse_match_statement();
    case TokenKind::KwBreak: {
      const Span start = peek().span;
      advance();
      if (!expect(TokenKind::Semicolon, "';'")) return nullptr;
      return program_.make<ast::BreakStmt>(finish(start));
    }
    case TokenKind::KwContinue: {
      const Span start = peek().span;
      advance();
      if (!expect(TokenKind::Semicolon, "';'")) return nullptr;
      return program_.make<ast::ContinueStmt>(finish(start));
    }
    case TokenKind::KwTry: return parse_try_statement();
    case TokenKind::KwThrow: return parse_throw_statement();
    case TokenKind::KwPara: return parse_para_statement();
    case TokenKind::Hash:
      error(peek(), DiagId::ParseUnexpectedToken,
            "statement is not implemented yet: " + std::string(token_kind_name(peek().kind)));
      skip_statement();
      return nullptr;
    default: break;
  }
  if (at_decl_statement()) return parse_decl_statement();
  return parse_expr_statement();
}

ast::Stmt* Parser::parse_return_statement() {
  const Span start = peek().span;
  advance();  // 'return'
  ast::Expr* value = nullptr;
  if (!at(TokenKind::Semicolon) && !at_end()) value = parse_expression();
  if (!expect(TokenKind::Semicolon, "';'")) return nullptr;
  return program_.make<ast::ReturnStmt>(finish(start), value);
}

std::optional<std::int64_t> Parser::eval_int_constant(const ast::Expr& expr) const {
  switch (expr.kind) {
    case ast::NodeKind::IntLiteral:
      return static_cast<std::int64_t>(
          static_cast<const ast::IntLiteral&>(expr).value);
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
  const Span start = peek().span;
  const std::size_t const_start = pos_;
  bool is_const = match(TokenKind::KwConst);
  if (is_const && !at(TokenKind::KwAuto)) {
    // Let the type carry the qualifier so `const T*` / `const T[]` qualify the
    // pointee/element and the variable itself stays mutable.
    pos_ = const_start;
    is_const = false;
  }

  if (match(TokenKind::KwAuto)) {
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a variable name after 'auto'");
      skip_statement();
      return nullptr;
    }
    const InternedString name = intern(advance());
    ast::Expr* init = nullptr;
    if (match(TokenKind::Equal)) init = parse_expression();
    if (at(TokenKind::Comma)) {
      error(peek(), DiagId::SemaUnsupported,
            "'auto' declarations cannot declare multiple variables");
    }
    if (consume_semicolon && !expect(TokenKind::Semicolon, "';'")) return nullptr;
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
  if (match(TokenKind::Equal)) init = parse_expression();
  auto* declaration = program_.make<ast::DeclStmt>(
      finish(start), type, is_const, false, name, init);
  while (match(TokenKind::Comma)) {
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a variable name");
      break;
    }
    const InternedString extra_name = intern(advance());
    ast::Expr* extra_init = nullptr;
    if (match(TokenKind::Equal)) {
      extra_init = parse_expression();
    } else {
      error(peek(), DiagId::SemaMissingInitializer,
            "each declaration in a declaration list needs an initializer");
    }
    declaration->extra_declarators.emplace_back(extra_name, extra_init);
  }
  if (consume_semicolon && !expect(TokenKind::Semicolon, "';'")) return nullptr;
  return declaration;
}

ast::Stmt* Parser::make_increment(ast::Expr* target, Span span, bool increment) {
  ast::IntLiteral* one =
      program_.make<ast::IntLiteral>(span, 1, "1", IntSuffix::None);
  return program_.make<ast::AssignStmt>(
      span, target, increment ? ast::AssignOp::Add : ast::AssignOp::Subtract, one);
}

ast::Stmt* Parser::parse_expr_statement(bool consume_semicolon) {
  const Span start = peek().span;
  if (at(TokenKind::PlusPlus) || at(TokenKind::MinusMinus)) {
    const bool increment = advance().kind == TokenKind::PlusPlus;
    ast::Expr* target = parse_expression();
    if (target == nullptr) {
      skip_statement();
      return nullptr;
    }
    if (consume_semicolon && !expect(TokenKind::Semicolon, "';'")) return nullptr;
    return make_increment(target, finish(start), increment);
  }
  ast::Expr* expr = parse_expression();
  if (expr == nullptr) {
    skip_statement();
    return nullptr;
  }
  if (const auto op = assign_op(peek().kind)) {
    advance();
    ast::Expr* value = parse_expression();
    if (value == nullptr) {
      skip_statement();
      return nullptr;
    }
    if (consume_semicolon && !expect(TokenKind::Semicolon, "';'")) return nullptr;
    return program_.make<ast::AssignStmt>(finish(start), expr, *op, value);
  }
  if (at(TokenKind::PlusPlus) || at(TokenKind::MinusMinus)) {
    const bool increment = at(TokenKind::PlusPlus);
    advance();
    if (consume_semicolon && !expect(TokenKind::Semicolon, "';'")) return nullptr;
    return make_increment(expr, finish(start), increment);
  }
  if (consume_semicolon && !expect(TokenKind::Semicolon, "';'")) return nullptr;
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
  if (!expect(TokenKind::FatArrow, "'=>' in a lambda")) return nullptr;
  if (at(TokenKind::LBrace)) {
    ast::BlockStmt* body_block = parse_block();
    if (body_block == nullptr) return nullptr;
    auto* lambda = program_.make<ast::LambdaExpr>(
        finish(start), std::move(params), nullptr, body_block);
    lambda->captures = std::move(captures);
    return lambda;
  }
  ast::Expr* body = parse_expression();
  if (body == nullptr) return nullptr;
  auto* lambda =
      program_.make<ast::LambdaExpr>(finish(start), std::move(params), body, nullptr);
  lambda->captures = std::move(captures);
  return lambda;
}

ast::Expr* Parser::parse_para_expression() {
  const Span start = peek().span;
  advance();  // 'para'
  if (!expect(TokenKind::LBrace, "'{' after 'para'")) return nullptr;
  std::vector<ast::Expr*> sections;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if (!expect(TokenKind::LBrace, "'{' to open a para section")) return nullptr;
    ast::Expr* value = parse_expression();
    if (value == nullptr) return nullptr;
    sections.push_back(value);
    if (!expect(TokenKind::RBrace, "'}' to close a para section")) return nullptr;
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
    // `para for` still lowers to the sequential for-in loop until the task runtime lands.
    return parse_for_in_statement();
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
  const Span start = peek().span;
  advance();  // 'throw'
  if (match(TokenKind::Semicolon)) {
    return program_.make<ast::ThrowStmt>(finish(start), nullptr, true);
  }
  ast::Expr* value = parse_expression();
  if (!expect(TokenKind::Semicolon, "';'")) return nullptr;
  return program_.make<ast::ThrowStmt>(finish(start), value, false);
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
  ast::BlockStmt* body = parse_block();
  if (body == nullptr) return nullptr;
  return program_.make<ast::UnsafeStmt>(finish(start), body, safety != SafetyComment::None,
                                       safety == SafetyComment::Empty);
}

ast::Stmt* Parser::parse_for_in_statement() {
  const Span start = peek().span;
  advance();  // 'for'

  bool by_move = false;
  bool by_reference = false;
  bool is_const_ref = false;
  if (match(TokenKind::KwMove)) {
    by_move = true;
    if (match(TokenKind::KwRef)) {
      error(peek(), DiagId::SemaUnsupported,
            "a for-in binding cannot be both move and ref");
    }
  } else if (match(TokenKind::KwRef)) {
    by_reference = true;
  } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
    advance();
    advance();
    by_reference = true;
    is_const_ref = true;
  }

  InternedString index_name;
  InternedString value_name;
  if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::Comma) {
    index_name = intern(advance());
    advance();  // ','
  }
  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected a for-in binding name");
    skip_statement();
    return nullptr;
  }
  value_name = intern(advance());

  if (!expect(TokenKind::KwIn, "'in'")) {
    skip_statement();
    return nullptr;
  }
  ast::Expr* iterable = parse_expression();
  if (iterable == nullptr) {
    skip_statement();
    return nullptr;
  }
  ast::Expr* range_end = nullptr;
  bool range_inclusive = false;
  if (match(TokenKind::DotDot)) {
    range_end = parse_expression();
  } else if (match(TokenKind::DotDotEqual)) {
    range_end = parse_expression();
    range_inclusive = true;
  }
  if (range_end == nullptr && (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual))) {
    advance();
  }
  ast::Expr* step = nullptr;
  if (at(TokenKind::Identifier) && token_text(peek()) == "step") {
    advance();
    step = parse_expression();
  }
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after the for-in header");
    skip_statement();
    return nullptr;
  }
  ast::BlockStmt* body = parse_block();
  if (body == nullptr) return nullptr;
  auto* lowered = program_.make<ast::ForInStmt>(
      finish(start), index_name, value_name, iterable, step, body, by_reference, is_const_ref);
  lowered->range_end = range_end;
  lowered->range_inclusive = range_inclusive;
  lowered->by_move = by_move;
  return lowered;
}

ast::Stmt* Parser::parse_match_statement() {
  const Span start = peek().span;
  advance();  // 'match'
  const bool moving = match(TokenKind::KwMove);
  ast::Expr* scrutinee = parse_expression();
  if (moving && scrutinee != nullptr) {
    scrutinee = make_unary(scrutinee->span, ast::UnaryOp::Move, scrutinee);
  }
  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_statement();
    return nullptr;
  }

  std::vector<ast::MatchArmAst> arms;
  while (!at(TokenKind::RBrace) && !at_end()) {
    ast::MatchArmAst arm;
    arm.span = peek().span;
    const bool wildcard =
        at(TokenKind::KwElse) ||
        (at(TokenKind::Identifier) &&
         (token_text(peek()) == "_" || token_text(peek()) == "else"));
    if (wildcard) {
      advance();
      arm.pattern = nullptr;
    } else {
      bool type_pattern = false;
      if (at_primitive_type() || at(TokenKind::Identifier)) {
        const std::size_t saved = pos_;
        ast::TypeExpr* pattern_type = parse_type();
        if (pattern_type != nullptr && at(TokenKind::Identifier) &&
            (peek(1).kind == TokenKind::Colon || peek(1).kind == TokenKind::KwIf)) {
          const Token& binding_token = peek();
          InternedString binding;
          if (token_text(binding_token) != "_") binding = intern(advance());
          else advance();
          arm.pattern = program_.make<ast::TypePatternExpr>(
              finish(binding_token.span), pattern_type, binding);
          type_pattern = true;
        }
        if (!type_pattern) {
          pos_ = saved;
          pending_greater_ = 0;
        }
      }
      if (!type_pattern) {
        // Patterns stop below the conditional level so `pattern if guard:` stays unambiguous.
        arm.pattern = parse_or();
        if (arm.pattern == nullptr) {
          skip_statement();
          continue;
        }
      }
      if (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual)) {
        const bool inclusive = at(TokenKind::DotDotEqual);
        advance();
        ast::Expr* end = parse_or();
        if (end == nullptr) {
          skip_statement();
          continue;
        }
        arm.pattern = program_.make<ast::RangePatternExpr>(
            arm.pattern->span, arm.pattern, end, inclusive);
      }
    }
    if (match(TokenKind::KwIf)) {
      arm.guard = parse_expression();
      if (arm.guard == nullptr) {
        skip_statement();
        continue;
      }
    }
    if (!expect(TokenKind::Colon, "':'")) {
      skip_statement();
      continue;
    }
    if (!at(TokenKind::LBrace)) {
      error_expected("'{' for a match arm");
      skip_statement();
      continue;
    }
    arm.body = parse_block();
    arms.push_back(arm);
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_statement();
    return nullptr;
  }
  if (scrutinee == nullptr) return nullptr;
  return program_.make<ast::MatchStmt>(finish(start), scrutinee, std::move(arms));
}

ast::Expr* Parser::parse_match_expression() {
  const Span start = peek().span;
  advance();  // 'match'
  const bool moving = match(TokenKind::KwMove);
  ast::Expr* scrutinee = parse_expression();
  if (moving && scrutinee != nullptr) {
    scrutinee = make_unary(scrutinee->span, ast::UnaryOp::Move, scrutinee);
  }
  if (scrutinee == nullptr) return nullptr;
  if (!expect(TokenKind::LBrace, "'{'")) return nullptr;

  std::vector<ast::MatchArmAst> arms;
  while (!at(TokenKind::RBrace) && !at_end()) {
    ast::MatchArmAst arm;
    arm.span = peek().span;
    const bool wildcard =
        at(TokenKind::KwElse) ||
        (at(TokenKind::Identifier) &&
         (token_text(peek()) == "_" || token_text(peek()) == "else"));
    if (wildcard) {
      advance();
      arm.pattern = nullptr;
    } else {
      bool type_pattern = false;
      if (at_primitive_type() || at(TokenKind::Identifier)) {
        const std::size_t saved = pos_;
        ast::TypeExpr* pattern_type = parse_type();
        if (pattern_type != nullptr && at(TokenKind::Identifier) &&
            (peek(1).kind == TokenKind::Colon || peek(1).kind == TokenKind::KwIf)) {
          const Token& binding_token = peek();
          InternedString binding;
          if (token_text(binding_token) != "_") binding = intern(advance());
          else advance();
          arm.pattern = program_.make<ast::TypePatternExpr>(
              finish(binding_token.span), pattern_type, binding);
          type_pattern = true;
        }
        if (!type_pattern) {
          pos_ = saved;
          pending_greater_ = 0;
        }
      }
      if (!type_pattern) {
        arm.pattern = parse_or();
        if (arm.pattern == nullptr) {
          skip_statement();
          continue;
        }
      }
      if (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual)) {
        const bool inclusive = at(TokenKind::DotDotEqual);
        advance();
        ast::Expr* end = parse_or();
        if (end == nullptr) {
          skip_statement();
          continue;
        }
        arm.pattern = program_.make<ast::RangePatternExpr>(
            arm.pattern->span, arm.pattern, end, inclusive);
      }
    }
    if (match(TokenKind::KwIf)) {
      arm.guard = parse_expression();
      if (arm.guard == nullptr) {
        skip_statement();
        continue;
      }
    }
    if (!expect(TokenKind::Colon, "':'")) {
      skip_statement();
      continue;
    }
    arm.value = parse_expression();
    if (arm.value == nullptr) {
      skip_statement();
      continue;
    }
    if (!expect(TokenKind::Semicolon, "';'")) {
      skip_statement();
      continue;
    }
    arms.push_back(arm);
  }
  if (!expect(TokenKind::RBrace, "'}'")) return nullptr;
  return program_.make<ast::MatchExpr>(finish(start), scrutinee, std::move(arms));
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

ast::Expr* Parser::parse_expression() { return parse_conditional(); }

// Python-style conditional: `value if condition else otherwise`; right associative.
ast::Expr* Parser::parse_conditional() {
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  const Span start = peek().span;
  ast::Expr* value = parse_or();
  if (!match(TokenKind::KwIf)) return value;

  ast::Expr* condition = parse_or();
  if (!expect(TokenKind::KwElse, "'else' in a conditional expression")) return nullptr;
  ast::Expr* otherwise = parse_conditional();
  if (value == nullptr || condition == nullptr || otherwise == nullptr) return nullptr;
  return program_.make<ast::ConditionalExpr>(finish(start), condition, value, otherwise);
}

ast::Expr* Parser::parse_or() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_and();
  while (match(TokenKind::KwOr)) {
    ast::Expr* rhs = parse_and();
    lhs = make_binary(finish(start), ast::BinaryOp::LogicalOr, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_and() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_not();
  while (match(TokenKind::KwAnd)) {
    ast::Expr* rhs = parse_not();
    lhs = make_binary(finish(start), ast::BinaryOp::LogicalAnd, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_not() {
  const Span start = peek().span;
  if (match(TokenKind::KwNot)) {
    NestingGuard guard(*this);
    if (!guard.ok()) return nullptr;
    ast::Expr* operand = parse_not();
    return make_unary(finish(start), ast::UnaryOp::LogicalNot, operand);
  }
  return parse_comparison();
}

ast::Expr* Parser::parse_comparison() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_bit_or();
  while (true) {
    if (match(TokenKind::KwIs)) {
      ast::TypeExpr* type = parse_type();
      if (type == nullptr) return lhs;
      auto* is_expr = program_.make<ast::IsExpr>(finish(start), lhs, type);
      // Binding forms: `v is Some(x)` / `v is Some(x, y)` and `o is C c` (S05.2).
      if (match(TokenKind::LParen)) {
        do {
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken, "expected a binding name");
            break;
          }
          is_expr->bindings.push_back(intern(advance()));
        } while (match(TokenKind::Comma));
        if (!expect(TokenKind::RParen, "')'")) return lhs;
      } else if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::LBrace) {
        is_expr->bindings.push_back(intern(advance()));
      }
      lhs = is_expr;
      continue;
    }
    const auto op = comparison_op(peek().kind);
    if (!op.has_value()) break;
    advance();
    ast::Expr* rhs = parse_bit_or();
    lhs = make_binary(finish(start), *op, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_bit_or() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_bit_xor();
  while (match(TokenKind::Pipe)) {
    ast::Expr* rhs = parse_bit_xor();
    lhs = make_binary(finish(start), ast::BinaryOp::BitOr, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_bit_xor() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_bit_and();
  while (match(TokenKind::Caret)) {
    ast::Expr* rhs = parse_bit_and();
    lhs = make_binary(finish(start), ast::BinaryOp::BitXor, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_bit_and() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_shift();
  while (match(TokenKind::Ampersand)) {
    ast::Expr* rhs = parse_shift();
    lhs = make_binary(finish(start), ast::BinaryOp::BitAnd, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_shift() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_additive();
  while (at(TokenKind::ShiftLeft) || at(TokenKind::ShiftRight)) {
    const ast::BinaryOp op =
        at(TokenKind::ShiftLeft) ? ast::BinaryOp::ShiftLeft : ast::BinaryOp::ShiftRight;
    advance();
    ast::Expr* rhs = parse_additive();
    lhs = make_binary(finish(start), op, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_additive() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_multiplicative();
  while (at(TokenKind::Plus) || at(TokenKind::Minus)) {
    const ast::BinaryOp op =
        at(TokenKind::Plus) ? ast::BinaryOp::Add : ast::BinaryOp::Subtract;
    advance();
    ast::Expr* rhs = parse_multiplicative();
    lhs = make_binary(finish(start), op, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_multiplicative() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_unary();
  while (at(TokenKind::Star) || at(TokenKind::Slash) || at(TokenKind::Percent)) {
    ast::BinaryOp op = ast::BinaryOp::Multiply;
    if (at(TokenKind::Slash)) {
      op = ast::BinaryOp::Divide;
    } else if (at(TokenKind::Percent)) {
      op = ast::BinaryOp::Remainder;
    }
    advance();
    ast::Expr* rhs = parse_unary();
    lhs = make_binary(finish(start), op, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_unary() {
  const Span start = peek().span;
  ast::UnaryOp op;
  bool has_op = true;
  switch (peek().kind) {
    case TokenKind::Minus: op = ast::UnaryOp::Negate; break;
    case TokenKind::Plus: op = ast::UnaryOp::Positive; break;
    case TokenKind::Tilde: op = ast::UnaryOp::BitNot; break;
    case TokenKind::Ampersand: op = ast::UnaryOp::AddressOf; break;
    case TokenKind::Star: op = ast::UnaryOp::Deref; break;
    case TokenKind::KwMove: op = ast::UnaryOp::Move; break;
    default: has_op = false; break;
  }
  if (!has_op) return parse_postfix();
  advance();
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  ast::Expr* operand = parse_unary();
  return make_unary(finish(start), op, operand);
}

ast::Expr* Parser::parse_postfix() {
  const Span start = peek().span;
  const std::size_t expr_start = pos_;
  ast::Expr* expr = parse_primary();
  if (expr == nullptr) return nullptr;
  std::vector<ast::TypeExpr*> pending_type_args;
  std::vector<ast::Expr*> pending_value_args;
  while (!at_end()) {
    if ((expr->kind == ast::NodeKind::Identifier ||
         expr->kind == ast::NodeKind::Field) &&
        generic_type_access_ahead()) {
      // `Type<Args>.method(...)`: reparse the base as a type, then let the normal
      // postfix loop attach the member access and call.
      pos_ = expr_start;
      pending_greater_ = 0;
      ast::TypeExpr* type = parse_type();
      if (type == nullptr) return nullptr;
      expr = program_.make<ast::TypeNameExpr>(finish(start), type);
      continue;
    }
    if ((expr->kind == ast::NodeKind::Identifier ||
         expr->kind == ast::NodeKind::Field) &&
        generic_call_ahead()) {
      advance();  // '<'
      do {
        if (at(TokenKind::IntegerLiteral) ||
            (at(TokenKind::Minus) && peek(1).kind == TokenKind::IntegerLiteral)) {
          ast::Expr* value = parse_unary();
          if (value == nullptr) break;
          pending_type_args.push_back(nullptr);
          pending_value_args.push_back(value);
          continue;
        }
        ast::TypeExpr* argument = parse_type();
        if (argument == nullptr) break;
        pending_type_args.push_back(argument);
        pending_value_args.push_back(nullptr);
      } while (match(TokenKind::Comma));
      if (!consume_greater()) {
        error_expected("'>'");
        return nullptr;
      }
      continue;
    }
    if (match(TokenKind::LParen)) {
      std::vector<ast::Expr*> args;
      std::vector<InternedString> arg_names;
      if (!at(TokenKind::RParen)) {
        do {
          InternedString name;
          if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::Equal) {
            name = intern(advance());
            advance();  // '='
          }
          ast::Expr* arg = parse_expression();
          if (arg == nullptr) break;
          args.push_back(arg);
          arg_names.push_back(name);
        } while (match(TokenKind::Comma));
      }
      if (!expect(TokenKind::RParen, "')'")) return nullptr;
      auto* call = program_.make<ast::CallExpr>(finish(start), expr, std::move(args));
      call->arg_names = std::move(arg_names);
      call->type_args = std::move(pending_type_args);
      pending_type_args.clear();
      call->value_args = std::move(pending_value_args);
      pending_value_args.clear();
      expr = call;
      continue;
    }
    if (match(TokenKind::LBracket)) {
      ast::Expr* index = parse_expression();
      if (index == nullptr) return nullptr;
      std::vector<ast::Expr*> extra_indices;
      while (match(TokenKind::Comma)) {
        ast::Expr* extra = parse_expression();
        if (extra == nullptr) return nullptr;
        extra_indices.push_back(extra);
      }
      if (!expect(TokenKind::RBracket, "']'")) return nullptr;
      auto* indexed = program_.make<ast::IndexExpr>(finish(start), expr, index);
      indexed->extra_indices = std::move(extra_indices);
      expr = indexed;
      continue;
    }
    if (at(TokenKind::Dot) || at(TokenKind::Arrow)) {
      const bool arrow = at(TokenKind::Arrow);
      advance();
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a field name after '.'");
        return nullptr;
      }
      const InternedString field = intern(advance());
      expr = program_.make<ast::FieldExpr>(finish(start), expr, field, arrow);
      continue;
    }
    if (match(TokenKind::KwAs)) {
      ast::TypeExpr* type = parse_type();
      if (type == nullptr) return nullptr;
      expr = program_.make<ast::CastExpr>(finish(start), expr, type);
      continue;
    }
    if (match(TokenKind::Question)) {
      expr = program_.make<ast::QuestionExpr>(finish(start), expr);
      continue;
    }
    break;
  }
  return expr;
}

ast::Expr* Parser::parse_primary() {
  const Token& token = peek();
  if (token.kind == TokenKind::LBracket && lambda_ahead()) {
    return parse_lambda_expression();
  }
  switch (token.kind) {
    case TokenKind::IntegerLiteral:
      advance();
      return program_.make<ast::IntLiteral>(token.span, token.int_value, token_text(token),
                                            token.int_suffix);
    case TokenKind::FloatLiteral:
      advance();
      return program_.make<ast::FloatLiteral>(token.span, token.float_value, token_text(token),
                                              token.is_float32);
    case TokenKind::CharLiteral:
      advance();
      return program_.make<ast::CharLiteral>(token.span, token.char_value);
    case TokenKind::StringLiteral:
      advance();
      if (token.prefix == StringPrefix::F) {
        return parse_fstring(token, token_text(token));
      }
      return program_.make<ast::StringLiteral>(token.span, token_text(token), token.prefix,
                                               token.block_string);
    case TokenKind::KwPara:
      return parse_para_expression();
    case TokenKind::KwNew: {
      const Span start = peek().span;
      advance();
      ast::TypeExpr* type = parse_type();
      if (type == nullptr) return nullptr;
      std::vector<ast::Expr*> array_lengths;
      if (type->kind == ast::NodeKind::ArrayType) {
        // Unwrap `T[m,n,...]` into its dimension expressions; the bare element type stays.
        ast::TypeExpr* base = type;
        while (base->kind == ast::NodeKind::ArrayType) {
          auto* array_type = static_cast<ast::ArrayType*>(base);
          if (array_type->length == nullptr) {
            error(peek(), DiagId::ParseExpectedToken,
                  "'new T[]' needs explicit lengths, e.g. 'new T[n]' or 'new T[m,n]'");
            return nullptr;
          }
          array_lengths.push_back(static_cast<ast::Expr*>(array_type->length));
          base = array_type->element;
        }
        type = base;
      }
      std::vector<ast::Expr*> args;
      std::vector<InternedString> arg_names;
      if (match(TokenKind::LParen)) {
        if (!at(TokenKind::RParen)) {
          do {
            InternedString name;
            if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::Equal) {
              name = intern(advance());
              advance();
            }
            ast::Expr* arg = parse_expression();
            if (arg == nullptr) break;
            args.push_back(arg);
            arg_names.push_back(name);
          } while (match(TokenKind::Comma));
        }
        if (!expect(TokenKind::RParen, "')'")) return nullptr;
      }
      auto* expression =
          program_.make<ast::NewExpr>(finish(start), type, std::move(args),
                                      std::move(arg_names));
      expression->array_lengths = std::move(array_lengths);
      return expression;
    }
    case TokenKind::KwMatch: return parse_match_expression();
    case TokenKind::KwTrue:
    case TokenKind::KwFalse: {
      const bool value = token.kind == TokenKind::KwTrue;
      advance();
      return program_.make<ast::BoolLiteral>(token.span, value);
    }
    case TokenKind::KwNull:
      advance();
      return program_.make<ast::NullLiteral>(token.span);
    case TokenKind::KwThis:
      advance();
      return program_.make<ast::ThisExpr>(token.span);
    case TokenKind::KwRef: {
      const Span start = token.span;
      advance();
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a binding name after 'ref'");
        return nullptr;
      }
      const InternedString name = intern(advance());
      return program_.make<ast::BindingRefExpr>(finish(start), name, false);
    }
    case TokenKind::KwConst:
      if (peek(1).kind == TokenKind::KwRef && peek(2).kind == TokenKind::Identifier) {
        const Span start = token.span;
        advance();
        advance();
        const InternedString name = intern(advance());
        return program_.make<ast::BindingRefExpr>(finish(start), name, true);
      }
      break;
    case TokenKind::Identifier: {
      const std::string_view text = token_text(token);
      if (text == "offsetof" && peek(1).kind == TokenKind::LParen) {
        const Span start = token.span;
        advance();  // offsetof
        advance();  // '('
        ast::TypeExpr* type = parse_type();
        if (type == nullptr) return nullptr;
        if (!expect(TokenKind::Comma, "','")) return nullptr;
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken, "expected a field name in 'offsetof'");
          return nullptr;
        }
        const InternedString field = intern(advance());
        if (!expect(TokenKind::RParen, "')'")) return nullptr;
        return program_.make<ast::OffsetofExpr>(finish(start), type, field);
      }
      if (text == "sizeof" || text == "alignof") {
        const Span start = token.span;
        const bool is_alignof = text == "alignof";
        advance();  // sizeof / alignof
        if (match(TokenKind::LParen)) {
          // A builtin/qualified type spelling is a type operand; a value or a bare name is an
          // expression operand (the latter may still resolve to a type in sema).
          bool type_operand = false;
          switch (peek().kind) {
            case TokenKind::KwBool:
            case TokenKind::KwByte:
            case TokenKind::KwChar:
            case TokenKind::KwConst:
            case TokenKind::KwDouble:
            case TokenKind::KwFloat:
            case TokenKind::KwInt:
            case TokenKind::KwIsize:
            case TokenKind::KwLong:
            case TokenKind::KwSelf:
            case TokenKind::KwShort:
            case TokenKind::KwUInt:
            case TokenKind::KwULong:
            case TokenKind::KwUShort:
            case TokenKind::KwUsize:
            case TokenKind::KwVoid: type_operand = true; break;
            default: break;
          }
          // `sizeof(delegate (T) => R)`: a contextual delegate type operand.
          if (!type_operand && peek().kind == TokenKind::Identifier &&
              token_text(peek()) == "delegate" &&
              peek(1).kind == TokenKind::LParen) {
            type_operand = true;
          }
          // `sizeof(Buf<3>)`: a generic type operand closes with `>` right before `)`.
          if (!type_operand && peek().kind == TokenKind::Identifier &&
              peek(1).kind == TokenKind::Less) {
            int angle_depth = 0;
            for (std::size_t i = pos_ + 1; i < tokens_.tokens.size(); ++i) {
              const TokenKind kind = tokens_.tokens[i].kind;
              if (kind == TokenKind::Less) {
                ++angle_depth;
              } else if (kind == TokenKind::Greater) {
                --angle_depth;
              } else if (kind == TokenKind::ShiftRight) {
                angle_depth -= 2;
              }
              if (angle_depth <= 0) {
                type_operand = i + 1 < tokens_.tokens.size() &&
                               tokens_.tokens[i + 1].kind == TokenKind::RParen;
                break;
              }
              if (kind == TokenKind::RParen || kind == TokenKind::Semicolon) break;
            }
          }
          if (type_operand) {
            ast::TypeExpr* type = parse_type();
            if (type == nullptr) return nullptr;
            if (!expect(TokenKind::RParen, "')'")) return nullptr;
            return program_.make<ast::SizeofTypeExpr>(finish(start), is_alignof, type);
          }
          ast::Expr* operand = parse_expression();
          if (operand == nullptr) return nullptr;
          if (!expect(TokenKind::RParen, "')'")) return nullptr;
          return program_.make<ast::SizeofExpr>(finish(start), is_alignof, operand);
        }
        ast::Expr* operand = parse_unary();
        if (operand == nullptr) return nullptr;
        return program_.make<ast::SizeofExpr>(finish(start), is_alignof, operand);
      }
      const InternedString name = intern(token);
      advance();
      return program_.make<ast::IdentifierExpr>(token.span, name);
    }
    case TokenKind::LParen: {
      if (lambda_ahead()) return parse_lambda_expression();
      const Span start = token.span;
      advance();
      ast::Expr* inner = parse_expression();
      if (!expect(TokenKind::RParen, "')'")) return nullptr;
      if (inner == nullptr) return nullptr;
      return program_.make<ast::ParenExpr>(finish(start), inner);
    }
    case TokenKind::LBrace: {
      const Span start = token.span;
      advance();
      std::vector<ast::Expr*> elements;
      if (!at(TokenKind::RBrace)) {
        do {
          ast::Expr* element = nullptr;
          if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::Equal) {
            const Token& name_token = peek();
            advance();  // member name
            advance();  // '='
            ast::Expr* value = parse_expression();
            if (value == nullptr) break;
            element = program_.make<ast::NamedInitExpr>(
                finish(name_token.span), intern(name_token), value);
          } else {
            element = parse_expression();
          }
          if (element == nullptr) break;
          if (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual)) {
            const bool inclusive = at(TokenKind::DotDotEqual);
            advance();
            ast::Expr* range_end = parse_or();
            if (range_end == nullptr) break;
            element = program_.make<ast::RangePatternExpr>(
                element->span, element, range_end, inclusive);
          }
          elements.push_back(element);
        } while (match(TokenKind::Comma) && !at(TokenKind::RBrace));
      }
      if (!expect(TokenKind::RBrace, "'}'")) return nullptr;
      return program_.make<ast::ArrayLiteralExpr>(finish(start), std::move(elements));
    }
    default:
      error(token, DiagId::ParseUnexpectedToken,
            "expected an expression, found " + std::string(token_kind_name(token.kind)));
      return nullptr;
  }
  return nullptr;
}

ast::Expr* Parser::make_unary(Span span, ast::UnaryOp op, ast::Expr* operand) {
  if (operand == nullptr) return nullptr;
  return program_.make<ast::UnaryExpr>(span, op, operand);
}

ast::Expr* Parser::make_binary(Span span, ast::BinaryOp op, ast::Expr* lhs, ast::Expr* rhs) {
  if (lhs == nullptr || rhs == nullptr) return nullptr;
  const auto depth = [](const ast::Expr* operand) -> std::uint32_t {
    return operand->kind == ast::NodeKind::Binary
               ? static_cast<const ast::BinaryExpr*>(operand)->chain_depth
               : 0;
  };
  const std::uint32_t levels = 1 + std::max(depth(lhs), depth(rhs));
  // Each chain also has a leaf. Reject it before any recursive AST consumers run,
  // using the same semantic depth and diagnostic as HirBuilder::build_expr.
  if (levels >= max_nesting_) {
    Diagnostic diagnostic = make_diagnostic(
        DiagId::SemaUnsupported,
        "expression nesting exceeds the " + std::to_string(max_nesting_) + "-level limit");
    diagnostic.primary = span;
    diag_.report(std::move(diagnostic));
    return nullptr;
  }
  auto* binary = program_.make<ast::BinaryExpr>(span, op, lhs, rhs);
  binary->chain_depth = levels;
  return binary;
}

}  // namespace muc
