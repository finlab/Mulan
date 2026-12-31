// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the scanner: trivia, identifiers, numbers, literals, punctuators
// not:       see syntax/lex/lexer.hpp
// pass:      syntax
// concept:   lexing

#include "syntax/lex/lexer.hpp"

#include <cerrno>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>

#include "config/compiler_limits.hpp"

namespace muc {
namespace {

bool is_ascii_digit(char ch) noexcept { return ch >= '0' && ch <= '9'; }
bool is_hex_digit(char ch) noexcept {
  return is_ascii_digit(ch) || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
}
bool is_alpha(char ch) noexcept {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}
bool is_alpha_numeric(char ch) noexcept { return is_alpha(ch) || is_ascii_digit(ch); }

int hex_value(char ch) noexcept {
  if (ch >= '0' && ch <= '9') return ch - '0';
  if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
  return ch - 'A' + 10;
}

std::size_t utf8_length(unsigned char lead) noexcept {
  if ((lead & 0xE0) == 0xC0) return 2;
  if ((lead & 0xF0) == 0xE0) return 3;
  if ((lead & 0xF8) == 0xF0) return 4;
  return 1;
}

// Returns the offset of the first byte that is not part of a valid UTF-8 sequence.
std::optional<std::size_t> find_invalid_utf8(std::string_view text) {
  for (std::size_t i = 0; i < text.size();) {
    const unsigned char lead = static_cast<unsigned char>(text[i]);
    if (lead < 0x80) {
      ++i;
      continue;
    }
    const std::size_t length = utf8_length(lead);
    if (length == 1 || i + length > text.size()) return i;
    std::uint32_t code_point = lead & (0x7F >> length);
    for (std::size_t k = 1; k < length; ++k) {
      const unsigned char continuation = static_cast<unsigned char>(text[i + k]);
      if ((continuation & 0xC0) != 0x80) return i;
      code_point = (code_point << 6) | (continuation & 0x3F);
    }
    static constexpr std::uint32_t kMinimum[] = {0, 0, 0x80, 0x800, 0x10000};
    if (code_point < kMinimum[length] || code_point > 0x10FFFF ||
        (code_point >= 0xD800 && code_point <= 0xDFFF)) {
      return i;
    }
    i += length;
  }
  return std::nullopt;
}

bool is_string_prefix(char ch) noexcept {
  return ch == 'c' || ch == 'b' || ch == 'r' || ch == 'f';
}

StringPrefix prefix_from(char ch) noexcept {
  switch (ch) {
    case 'c': return StringPrefix::C;
    case 'b': return StringPrefix::B;
    case 'r': return StringPrefix::Raw;
    case 'f': return StringPrefix::F;
    default: return StringPrefix::None;
  }
}

}  // namespace

Lexer::Lexer(const SourceManager& sources, FileId file, DiagnosticSink& diag,
             std::size_t max_tokens)
    : Lexer(sources, sources.full_span(file), diag, max_tokens) {}

Lexer::Lexer(const SourceManager& sources, Span range, DiagnosticSink& diag,
             std::size_t max_tokens)
    : sources_(sources), range_(range), diag_(diag), max_tokens_(max_tokens) {}

char Lexer::peek(std::size_t ahead) const noexcept {
  return pos_ + ahead < text_.size() ? text_[pos_ + ahead] : '\0';
}

unsigned char Lexer::byte(std::size_t ahead) const noexcept {
  return pos_ + ahead < text_.size() ? static_cast<unsigned char>(text_[pos_ + ahead]) : 0;
}

Span Lexer::make_span(std::size_t begin, std::size_t end) const {
  return Span{range_.file, range_.begin + static_cast<std::uint32_t>(begin),
              range_.begin + static_cast<std::uint32_t>(end)};
}

void Lexer::report(DiagId id, std::size_t begin, std::size_t end, std::string message) {
  Diagnostic diagnostic = make_diagnostic(id, std::move(message));
  diagnostic.primary = make_span(begin, end);
  diag_.report(std::move(diagnostic));
}

void Lexer::skip_trivia() {
  while (!at_end()) {
    const char ch = text_[pos_];
    if (ch == ' ' || ch == '\t' || ch == '\r') {
      ++pos_;
      continue;
    }
    if (ch == '\n') {
      ++pos_;
      at_line_start_ = true;
      continue;
    }
    if (ch == '/' && peek(1) == '/') {
      const std::size_t begin = pos_;
      pos_ += 2;
      while (!at_end() && text_[pos_] != '\n') ++pos_;
      Trivia trivia;
      trivia.kind = TriviaKind::LineComment;
      trivia.span = make_span(begin, pos_);
      std::string_view body = text_.substr(begin + 2, pos_ - (begin + 2));
      trivia.documentation = body.size() >= 1 && body[0] == '/';
      if (trivia.documentation) body.remove_prefix(1);
      while (!body.empty() && (body.front() == ' ' || body.front() == '\t')) body.remove_prefix(1);
      trivia.safety = body.size() >= 7 && body.substr(0, 7) == "SAFETY:";
      if (trivia.documentation) {
        trivia.safety = body.size() >= 8 && body.substr(0, 8) == "# Safety";
      }
      if (trivia.safety) {
        std::string_view rest = body.substr(trivia.documentation ? 8 : 7);
        while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) {
          rest.remove_prefix(1);
        }
        trivia.safety_empty = rest.empty();
      }
      stream_.trivia.push_back(trivia);
      continue;
    }
    if (ch == '/' && peek(1) == '*') {
      const std::size_t begin = pos_;
      pos_ += 2;
      int depth = 1;
      while (!at_end() && depth > 0) {
        if (peek() == '/' && peek(1) == '*') {
          pos_ += 2;
          ++depth;
        } else if (peek() == '*' && peek(1) == '/') {
          pos_ += 2;
          --depth;
        } else {
          ++pos_;
        }
      }
      if (depth > 0) {
        report(DiagId::LexUnterminatedComment, begin, text_.size(),
               "unterminated block comment; expected '*/'");
      }
      Trivia trivia;
      trivia.kind = TriviaKind::BlockComment;
      trivia.span = make_span(begin, pos_);
      stream_.trivia.push_back(trivia);
      // Comments are trivia: preserve the current line-start state when the comment is
      // single-line, and restore it when the comment itself crosses a newline.
      const std::size_t newline = text_.find('\n', begin);
      if (newline != std::string_view::npos && newline < pos_) at_line_start_ = true;
      continue;
    }
    break;
  }
}

TokenStream Lexer::tokenize() {
  text_ = sources_.text(range_);
  pos_ = 0;
  at_line_start_ = range_.begin == 0;
  stream_ = {};
  stream_.file = range_.file;

  // A UTF-8 BOM is allowed only at the start of the file (S01.2).
  if (range_.begin == 0 && text_.starts_with("\xEF\xBB\xBF")) pos_ = 3;

  if (const auto invalid = find_invalid_utf8(text_.substr(pos_))) {
    report(DiagId::LexInvalidEncoding, pos_ + *invalid, pos_ + *invalid + 1,
           "source is not valid UTF-8");
  }
  if (const auto nul = text_.find('\0', pos_); nul != std::string_view::npos) {
    report(DiagId::LexInvalidLiteral, nul, nul + 1,
           "raw NUL byte is not allowed in source; use an escape sequence");
  }

  while (true) {
    skip_trivia();
    if (at_end()) break;
    if (stream_.tokens.size() >= max_tokens_) {
      report(DiagId::LexTooManyTokens, pos_, pos_ + 1,
             "token limit exceeded: more than " + std::to_string(max_tokens_) +
                 " tokens in one file; split it into units");
      break;
    }
    lex_token();
  }

  Token eof;
  eof.kind = TokenKind::EndOfFile;
  eof.span = make_span(text_.size(), text_.size());
  stream_.tokens.push_back(eof);
  return std::move(stream_);
}

void Lexer::lex_token() {
  const char ch = text_[pos_];
  const bool line_start = at_line_start_;
  at_line_start_ = false;
  const std::size_t begin = pos_;

  if (ch == '#') {
    if (!line_start) {
      // `#` is only a directive start at the first non-whitespace column (S01.11.R02).
      report(DiagId::LexInvalidCharacter, begin, begin + 1,
             "unexpected '#' (directives must start a line)");
      ++pos_;
      return;
    }
    Token token;
    token.kind = TokenKind::Hash;
    ++pos_;
    token.span = make_span(begin, pos_);
    stream_.tokens.push_back(token);
    return;
  }

  if (is_string_prefix(ch) && peek(1) == '"') {
    ++pos_;  // consume the prefix letter; lex_string sees the quote
    lex_string(prefix_from(ch));
    return;
  }
  if (ch == '"') {
    lex_string(StringPrefix::None);
    return;
  }
  if (ch == '\'') {
    lex_char();
    return;
  }
  if (is_alpha(ch)) {
    lex_identifier();
    return;
  }
  if (is_ascii_digit(ch)) {
    lex_number();
    return;
  }
  lex_punct();
}

void Lexer::lex_identifier() {
  const std::size_t begin = pos_;
  while (!at_end() && is_alpha_numeric(text_[pos_])) ++pos_;
  const std::string_view text = text_.substr(begin, pos_ - begin);

  Token token;
  if (const auto keyword = keyword_from(text)) {
    token.kind = *keyword;
  } else {
    token.kind = TokenKind::Identifier;
  }
  token.span = make_span(begin, pos_);
  stream_.tokens.push_back(token);
}

void Lexer::lex_number() {
  const std::size_t begin = pos_;
  bool is_float = false;
  unsigned base = 10;
  std::size_t digit_begin = pos_;

  if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X')) {
    base = 16;
    pos_ += 2;
    digit_begin = pos_;
  } else if (peek() == '0' && (peek(1) == 'b' || peek(1) == 'B')) {
    base = 2;
    pos_ += 2;
    digit_begin = pos_;
  }

  auto is_digit = [base](char ch) {
    if (base == 16) return is_hex_digit(ch);
    if (base == 2) return ch == '0' || ch == '1';
    return is_ascii_digit(ch);
  };

  std::size_t digit_count = 0;
  bool invalid_digit = false;
  while (!at_end()) {
    const char ch = text_[pos_];
    if (is_digit(ch)) {
      ++pos_;
      ++digit_count;
      continue;
    }
    if (base == 2 && is_ascii_digit(ch)) {
      if (!invalid_digit) {
        report(DiagId::LexInvalidNumber, pos_, pos_ + 1, "invalid digit in a binary literal");
      }
      invalid_digit = true;
      ++pos_;
      ++digit_count;
      continue;
    }
    if (ch == '_') {
      if (digit_count == 0 || !is_digit(peek(1))) {
        report(DiagId::LexInvalidNumber, begin, pos_ + 1,
               "'_' in a number literal must be between two digits");
        ++pos_;
        continue;
      }
      ++pos_;
      continue;
    }
    break;
  }
  if (digit_count == 0) {
    report(DiagId::LexInvalidNumber, begin, pos_, "number literal has no digits");
  }

  if (base == 10) {
    // Leading zeros are rejected to avoid the C octal ambiguity (S01.4.R01).
    std::size_t digits = 0;
    for (std::size_t i = digit_begin; i < pos_; ++i) {
      if (is_ascii_digit(text_[i])) ++digits;
    }
    if (digits > 1 && text_[digit_begin] == '0') {
      report(DiagId::LexInvalidNumber, begin, pos_,
             "decimal literal may not start with a leading zero");
    }

    if (peek() == '.' && is_ascii_digit(peek(1))) {
      is_float = true;
      ++pos_;
      while (!at_end()) {
        const char ch = text_[pos_];
        if (is_ascii_digit(ch)) {
          ++pos_;
        } else if (ch == '_' && is_ascii_digit(peek(1))) {
          ++pos_;
        } else {
          break;
        }
      }
    }
    if (peek() == 'e' || peek() == 'E') {
      const std::size_t exponent_begin = pos_;
      ++pos_;
      if (peek() == '+' || peek() == '-') ++pos_;
      if (!is_ascii_digit(peek())) {
        report(DiagId::LexInvalidNumber, exponent_begin, pos_,
               "float exponent requires at least one digit");
      } else {
        is_float = true;
        while (!at_end()) {
          const char ch = text_[pos_];
          if (is_ascii_digit(ch)) {
            ++pos_;
          } else if (ch == '_' && is_ascii_digit(peek(1))) {
            ++pos_;
          } else {
            break;
          }
        }
      }
    }
  }

  const std::size_t numeric_end = pos_;

  // Suffix: ASCII letters only; an underscore here is an invalid identifier character.
  while (!at_end() && is_alpha(text_[pos_])) ++pos_;
  const std::string_view suffix = text_.substr(numeric_end, pos_ - numeric_end);

  std::string lowered;
  lowered.reserve(suffix.size());
  for (char ch : suffix) lowered.push_back(static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch));

  if (is_float) {
    if (!lowered.empty() && lowered != "f") {
      report(DiagId::LexInvalidNumber, numeric_end, pos_,
             "invalid float suffix '" + std::string(suffix) + "'");
    }
  } else if (!lowered.empty() && lowered != "u" && lowered != "l" && lowered != "ul" &&
             lowered != "lu") {
    report(DiagId::LexInvalidNumber, numeric_end, pos_,
           "invalid integer suffix '" + std::string(suffix) + "'");
  }
  if (peek() == '_') {
    report(DiagId::LexInvalidNumber, pos_, pos_ + 1,
           "'_' may not appear at the end of a number literal");
    ++pos_;
  }

  Token token;
  token.span = make_span(begin, pos_);
  if (is_float) {
    token.kind = TokenKind::FloatLiteral;
    token.is_float32 = lowered == "f";
  } else {
    token.kind = TokenKind::IntegerLiteral;
    if (lowered == "u") {
      token.int_suffix = IntSuffix::U;
    } else if (lowered == "l") {
      token.int_suffix = IntSuffix::L;
    } else if (lowered == "ul" || lowered == "lu") {
      token.int_suffix = IntSuffix::UL;
    }
  }
  if (is_float) {
    std::string cleaned;
    cleaned.reserve(numeric_end - begin);
    for (std::size_t i = begin; i < numeric_end; ++i) {
      if (text_[i] != '_') cleaned.push_back(text_[i]);
    }
    // Apple libc++ does not implement the floating-point std::from_chars overload.
    // The compiler runs in the C locale (it never calls setlocale), so strtod has
    // the same decimal-point and range semantics as the old from_chars path.
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(cleaned.c_str(), &end);
    // ERANGE also flags subnormal results; only true overflow/underflow is invalid.
    const bool range_error =
        errno == ERANGE && (value == 0.0 || std::isinf(value));
    if (range_error || end != cleaned.c_str() + cleaned.size()) {
      report(DiagId::LexInvalidNumber, begin, numeric_end, "invalid float literal");
    } else {
      token.float_value = value;
    }
  } else if (!invalid_digit) {
    std::uint64_t value = 0;
    bool overflow = false;
    for (std::size_t i = digit_begin; i < numeric_end; ++i) {
      const char ch = text_[i];
      if (ch == '_') continue;
      const unsigned digit = static_cast<unsigned>(hex_value(ch));
      if (value > (UINT64_MAX - digit) / base) {
        overflow = true;
        break;
      }
      value = value * base + digit;
    }
    if (overflow) {
      report(DiagId::LexInvalidNumber, begin, numeric_end, "integer literal is too large");
    } else {
      token.int_value = value;
    }
  }
  stream_.tokens.push_back(token);
}

std::uint32_t Lexer::read_escape(EscapeContext context) {
  const std::size_t begin = pos_;
  const auto fail = [&](std::size_t report_begin, std::size_t report_end, std::string message) {
    literal_error_ = true;
    report(DiagId::LexInvalidEscape, report_begin, report_end, std::move(message));
  };
  const auto fail_literal = [&](std::size_t report_begin, std::size_t report_end,
                                std::string message) {
    literal_error_ = true;
    report(DiagId::LexInvalidLiteral, report_begin, report_end, std::move(message));
  };
  ++pos_;  // backslash
  if (at_end()) {
    fail(begin, pos_, "unterminated escape sequence");
    return 0;
  }
  const char ch = text_[pos_++];
  switch (ch) {
    case '\\': return '\\';
    case '"': return '"';
    case '\'': return '\'';
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    case 'v': return 0x0B;
    case 'f': return 0x0C;
    case '0':
      if (context == EscapeContext::CString) {
        fail_literal(begin, pos_, "NUL is not allowed in a c string literal");
      }
      return 0;
    case 'x': {
      if (!is_hex_digit(peek()) || !is_hex_digit(peek(1))) {
        fail(begin, pos_ + 1, "'\\x' expects exactly two hexadecimal digits");
        return 0;
      }
      const auto value =
          static_cast<std::uint32_t>(hex_value(peek()) * 16 + hex_value(peek(1)));
      pos_ += 2;
      if (value == 0 && context == EscapeContext::CString) {
        fail_literal(begin, pos_, "NUL is not allowed in a c string literal");
      } else if (value > 0x7F && context == EscapeContext::String) {
        fail_literal(begin, pos_, "'\\xNN' above 0x7F is not allowed in a String literal");
      }
      return value;
    }
    case 'u': {
      if (peek() != '{') {
        fail(begin, pos_, "'\\u' must be followed by '{'");
        return 0;
      }
      ++pos_;
      std::uint32_t value = 0;
      std::size_t digits = 0;
      while (!at_end() && digits < 6 && is_hex_digit(peek())) {
        value = value * 16 + static_cast<std::uint32_t>(hex_value(text_[pos_++]));
        ++digits;
      }
      if (digits == 0 || peek() != '}') {
        fail(begin, pos_, "'\\u{...}' expects 1-6 hexadecimal digits followed by '}'");
        return 0;
      }
      ++pos_;
      if (value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        fail(begin, pos_, "invalid Unicode scalar value");
        return 0;
      }
      if (value == 0 && context == EscapeContext::CString) {
        fail_literal(begin, pos_, "NUL is not allowed in a c string literal");
      } else if (value > 0xFF && context == EscapeContext::Char) {
        fail_literal(begin, pos_,
                     "character literal must fit in a byte; use a String for Unicode text");
      }
      return value;
    }
    default:
      fail(begin, pos_, std::string("unknown escape sequence '\\") + ch + "'");
      return 0;
  }
}

void Lexer::lex_char() {
  const std::size_t begin = pos_;
  ++pos_;  // opening quote

  std::uint32_t value = 0;
  bool has_value = false;
  bool reported = false;
  if (at_end() || peek() == '\n') {
    report(DiagId::LexUnterminatedLiteral, begin, pos_, "unterminated character literal");
    reported = true;
  } else if (peek() == '\'') {
    report(DiagId::LexInvalidLiteral, begin, pos_ + 1, "empty character literal");
    reported = true;
  } else if (peek() == '\\') {
    value = read_escape(EscapeContext::Char);
    has_value = true;
  } else {
    value = byte();
    has_value = true;
    if (value >= 0x80) {
      report(DiagId::LexInvalidLiteral, begin, pos_ + utf8_length(byte()),
             "character literal must be ASCII; use a String for Unicode text");
      reported = true;
    }
    pos_ += utf8_length(byte());
  }

  if (peek() == '\'') {
    ++pos_;
  } else if (at_end() || peek() == '\n') {
    if (!reported) {
      report(DiagId::LexUnterminatedLiteral, begin, pos_, "unterminated character literal");
    }
  } else {
    if (!reported) {
      report(DiagId::LexInvalidLiteral, begin, pos_ + 1,
             "character literal must contain exactly one character");
    }
    while (!at_end() && peek() != '\'' && peek() != '\n') ++pos_;
    if (peek() == '\'') ++pos_;
  }

  Token token;
  token.kind = TokenKind::CharLiteral;
  token.span = make_span(begin, pos_);
  if (has_value) token.char_value = static_cast<std::uint8_t>(value & 0xFF);
  stream_.tokens.push_back(token);
}

void Lexer::lex_string(StringPrefix prefix) {
  // The prefix letter (when present) precedes the quote and belongs to the token span.
  const std::size_t begin = prefix == StringPrefix::None ? pos_ : pos_ - 1;
  const bool block = peek() == '"' && peek(1) == '"' && peek(2) == '"';
  literal_error_ = false;
  pos_ += block ? 3 : 1;
  const bool raw = prefix == StringPrefix::Raw;
  const bool formatted = prefix == StringPrefix::F;
  // Inside an interpolation the lexer must track nested literals and comments so
  // their quotes and braces do not terminate the formatted string.
  std::size_t interpolation_depth = 0;
  char expression_quote = 0;
  bool expression_triple = false;
  bool expression_raw = false;
  bool expression_line_comment = false;
  int expression_block_comment = 0;

  const EscapeContext context = [&] {
    switch (prefix) {
      case StringPrefix::C: return EscapeContext::CString;
      case StringPrefix::B: return EscapeContext::ByteString;
      default: return EscapeContext::String;
    }
  }();

  bool closed = false;
  while (!at_end()) {
    if (formatted && interpolation_depth > 0) {
      if (expression_line_comment) {
        if (peek() == '\n') expression_line_comment = false;
        ++pos_;
        continue;
      }
      if (expression_block_comment > 0) {
        if (peek() == '/' && peek(1) == '*') {
          pos_ += 2;
          ++expression_block_comment;
        } else if (peek() == '*' && peek(1) == '/') {
          pos_ += 2;
          --expression_block_comment;
        } else {
          ++pos_;
        }
        continue;
      }
      if (expression_quote != 0) {
        if (!expression_raw && peek() == '\\') {
          pos_ += pos_ + 1 < text_.size() ? 2 : 1;
          continue;
        }
        if (expression_triple && peek() == expression_quote &&
            peek(1) == expression_quote && peek(2) == expression_quote) {
          pos_ += 3;
          expression_quote = 0;
          expression_triple = false;
          continue;
        }
        if (!expression_triple && peek() == expression_quote) {
          ++pos_;
          expression_quote = 0;
          continue;
        }
        pos_ += utf8_length(byte());
        continue;
      }
      if (peek() == '/' && peek(1) == '*') {
        pos_ += 2;
        expression_block_comment = 1;
        continue;
      }
      if (peek() == '/' && peek(1) == '/') {
        pos_ += 2;
        expression_line_comment = true;
        continue;
      }
      if (peek() == '"' || peek() == '\'') {
        expression_quote = peek();
        expression_raw = expression_quote == '"' && pos_ > begin &&
                         (text_[pos_ - 1] == 'r' || text_[pos_ - 1] == 'R');
        expression_triple = expression_quote == '"' && peek(1) == '"' && peek(2) == '"';
        pos_ += expression_triple ? 3 : 1;
        continue;
      }
      if (peek() == '{') {
        ++interpolation_depth;
        ++pos_;
        continue;
      }
      if (peek() == '}') {
        --interpolation_depth;
        ++pos_;
        continue;
      }
      pos_ += utf8_length(byte());
      continue;
    }

    if (block) {
      if (peek() == '"' && peek(1) == '"' && peek(2) == '"') {
        pos_ += 3;
        closed = true;
        break;
      }
    } else if (peek() == '"') {
      ++pos_;
      closed = true;
      break;
    }
    if (!block && peek() == '\n') {
      literal_error_ = true;
      report(DiagId::LexUnterminatedLiteral, begin, pos_,
             "unterminated string literal; a short string may not contain a newline");
      break;
    }
    if (formatted && peek() == '{') {
      if (peek(1) == '{') {
        pos_ += 2;
      } else {
        interpolation_depth = 1;
        ++pos_;
      }
      continue;
    }
    if (formatted && peek() == '}' && peek(1) == '}') {
      pos_ += 2;
      continue;
    }
    if (context == EscapeContext::CString && peek() == '\0') {
      literal_error_ = true;
      report(DiagId::LexInvalidLiteral, pos_, pos_ + 1,
             "NUL is not allowed in a c string literal");
    }
    if (!raw && peek() == '\\') {
      if (prefix == StringPrefix::F && (peek(1) == '{' || peek(1) == '}')) {
        // Formatted strings also allow backslash-escaped interpolation braces.
        pos_ += 2;
      } else {
        read_escape(context);
      }
      continue;
    }
    pos_ += utf8_length(byte());
  }
  if (!closed && at_end()) {
    literal_error_ = true;
    report(DiagId::LexUnterminatedLiteral, begin, pos_, "unterminated string literal");
  }

  Token token;
  token.kind = TokenKind::StringLiteral;
  token.span = make_span(begin, pos_);
  token.prefix = prefix;
  token.block_string = block;
  token.invalid_escape = literal_error_;
  stream_.tokens.push_back(token);
}

void Lexer::lex_punct() {
  const std::size_t begin = pos_;
  auto starts_with = [this](std::string_view text) {
    return text_.substr(pos_, text.size()) == text;
  };
  auto emit = [this, begin](TokenKind kind, std::size_t length) {
    Token token;
    token.kind = kind;
    pos_ += length;
    token.span = make_span(begin, pos_);
    stream_.tokens.push_back(token);
  };

  switch (text_[pos_]) {
    case '(': emit(TokenKind::LParen, 1); return;
    case ')': emit(TokenKind::RParen, 1); return;
    case '{': emit(TokenKind::LBrace, 1); return;
    case '}': emit(TokenKind::RBrace, 1); return;
    case '[': emit(TokenKind::LBracket, 1); return;
    case ']': emit(TokenKind::RBracket, 1); return;
    case ';': emit(TokenKind::Semicolon, 1); return;
    case ',': emit(TokenKind::Comma, 1); return;
    case ':': emit(TokenKind::Colon, 1); return;
    case '?': emit(TokenKind::Question, 1); return;
    case '~': emit(TokenKind::Tilde, 1); return;
    case '.':
      if (starts_with("...")) emit(TokenKind::Ellipsis, 3);
      else if (starts_with("..=")) emit(TokenKind::DotDotEqual, 3);
      else if (starts_with("..")) emit(TokenKind::DotDot, 2);
      else emit(TokenKind::Dot, 1);
      return;
    case '-':
      if (starts_with("->")) emit(TokenKind::Arrow, 2);
      else if (starts_with("-=")) emit(TokenKind::MinusEqual, 2);
      else if (starts_with("--")) emit(TokenKind::MinusMinus, 2);
      else emit(TokenKind::Minus, 1);
      return;
    case '+':
      if (starts_with("+=")) emit(TokenKind::PlusEqual, 2);
      else if (starts_with("++")) emit(TokenKind::PlusPlus, 2);
      else emit(TokenKind::Plus, 1);
      return;
    case '=':
      if (starts_with("==")) emit(TokenKind::EqualEqual, 2);
      else if (starts_with("=>")) emit(TokenKind::FatArrow, 2);
      else emit(TokenKind::Equal, 1);
      return;
    case '!':
      if (starts_with("!=")) emit(TokenKind::BangEqual, 2);
      else emit(TokenKind::Bang, 1);
      return;
    case '<':
      if (starts_with("<<=")) emit(TokenKind::ShiftLeftEqual, 3);
      else if (starts_with("<<")) emit(TokenKind::ShiftLeft, 2);
      else if (starts_with("<=")) emit(TokenKind::LessEqual, 2);
      else emit(TokenKind::Less, 1);
      return;
    case '>':
      if (starts_with(">>=")) emit(TokenKind::ShiftRightEqual, 3);
      else if (starts_with(">>")) emit(TokenKind::ShiftRight, 2);
      else if (starts_with(">=")) emit(TokenKind::GreaterEqual, 2);
      else emit(TokenKind::Greater, 1);
      return;
    case '&':
      if (starts_with("&=")) emit(TokenKind::AmpersandEqual, 2);
      else emit(TokenKind::Ampersand, 1);
      return;
    case '|':
      if (starts_with("|=")) emit(TokenKind::PipeEqual, 2);
      else emit(TokenKind::Pipe, 1);
      return;
    case '^':
      if (starts_with("^=")) emit(TokenKind::CaretEqual, 2);
      else emit(TokenKind::Caret, 1);
      return;
    case '%':
      if (starts_with("%=")) emit(TokenKind::PercentEqual, 2);
      else emit(TokenKind::Percent, 1);
      return;
    case '*':
      if (starts_with("*=")) emit(TokenKind::StarEqual, 2);
      else emit(TokenKind::Star, 1);
      return;
    case '/':
      if (starts_with("/=")) emit(TokenKind::SlashEqual, 2);
      else emit(TokenKind::Slash, 1);
      return;
    default: break;
  }

  if (byte() == '\\') {
    std::size_t line_start = begin;
    while (line_start > 0 && text_[line_start - 1] != '\n') --line_start;
    std::string_view prefix = text_.substr(line_start, begin - line_start);
    while (!prefix.empty() && (prefix.front() == ' ' || prefix.front() == '\t')) {
      prefix.remove_prefix(1);
    }
    const bool use_prefix =
        prefix.size() >= 3 && prefix.substr(0, 3) == "use" &&
        (prefix.size() == 3 || prefix[3] == ' ' || prefix[3] == '\t' ||
         prefix[3] == '.' || prefix[3] == '\\');
    if (use_prefix && prefix.find(';') == std::string_view::npos) {
      // A Windows-style path in `use`; the parser reports a dedicated path diagnostic.
      ++pos_;
      return;
    }
  }
  // Anything else, including non-ASCII outside literals and comments, is an invalid character.
  std::size_t length = utf8_length(byte());
  if (pos_ + length > text_.size()) length = 1;
  std::string message = "invalid character in source";
  if (length == 1 && byte() >= 0x20 && byte() < 0x7F) {
    message = std::string("unexpected character '") + static_cast<char>(byte()) + "'";
  }
  report(DiagId::LexInvalidCharacter, begin, begin + length, std::move(message));
  pos_ += length;
}

}  // namespace muc
