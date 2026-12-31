// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      f-string parsing
// not:       ordinary string literals and expressions
// pass:      syntax
// concept:   f-strings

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
        case 'v': out += '\v'; break;
        case 'f': out += '\f'; break;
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
    bool triple = false;
    bool raw_quote = false;
    bool format_spec = false;
    std::size_t spec_start = 0;
    for (; j < end; ++j) {
      const char c = source[j];
      if (quote != 0) {
        if (c == '\\' && !raw_quote) {
          ++j;
        } else if (triple) {
          if (c == '"' && j + 2 < end && source[j + 1] == '"' &&
              source[j + 2] == '"') {
            quote = 0;
            triple = false;
            j += 2;
          }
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
        triple = false;
        raw_quote = c == '"' && j > 0 && source[j - 1] == 'r';
        if (c == '"' && j + 2 < end && source[j + 1] == '"' &&
            source[j + 2] == '"') {
          triple = true;
          j += 2;
        }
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
}  // namespace muc
