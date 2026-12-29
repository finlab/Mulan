// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      turning one normalized source file into tokens and trivia
// not:       `#if` splicing (a directive pass runs before lexing) or parsing
// pass:      syntax
// concept:   lexing

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "config/compiler_limits.hpp"
#include "diag/diagnostic_sink.hpp"
#include "source/source_manager.hpp"
#include "syntax/lex/token.hpp"

namespace muc {

class Lexer {
 public:
  Lexer(const SourceManager& sources, FileId file, DiagnosticSink& diag,
        std::size_t max_tokens = kMaxTokensPerFile);
  // Tokenize an interpolation in place so diagnostics and AST spellings use the source file.
  Lexer(const SourceManager& sources, Span range, DiagnosticSink& diag,
        std::size_t max_tokens = kMaxTokensPerFile);

  // Returns the token stream ending in one EndOfFile token. Lexical errors are reported to the
  // sink; tokenization continues so the parser can report more than one problem per run.
  TokenStream tokenize();

 private:
  [[nodiscard]] bool at_end() const noexcept { return pos_ >= text_.size(); }
  [[nodiscard]] char peek(std::size_t ahead = 0) const noexcept;
  [[nodiscard]] unsigned char byte(std::size_t ahead = 0) const noexcept;

  void skip_trivia();
  void lex_token();
  void lex_identifier();
  void lex_number();
  void lex_char();
  void lex_string(StringPrefix prefix);
  void lex_punct();
  void report(DiagId id, std::size_t begin, std::size_t end, std::string message);

  // Literal rules differ per kind: String rejects non-ASCII \x, c strings reject NUL, a char
  // literal must fit in one byte. `read_escape` owns all of them so no caller re-checks.
  enum class EscapeContext { String, CString, ByteString, Char };

  // Validates the escape at `pos_` (which points at the backslash) and returns its value.
  std::uint32_t read_escape(EscapeContext context);

  [[nodiscard]] Span make_span(std::size_t begin, std::size_t end) const;

  const SourceManager& sources_;
  Span range_;
  DiagnosticSink& diag_;
  std::string_view text_;
  std::size_t pos_ = 0;
  bool at_line_start_ = true;
  // Set when `read_escape` (or the literal scanner) diagnosed this literal; recorded on the
  // StringLiteral token so HIR lowering does not repeat the same escape diagnostic.
  bool literal_error_ = false;
  TokenStream stream_;
  std::size_t max_tokens_ = kMaxTokensPerFile;
};

}  // namespace muc
