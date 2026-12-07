// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      DiagnosticSink rendering
// not:       see diag/diagnostic_sink.hpp
// pass:      diag onwards
// concept:   diagnostic output

#include "diag/diagnostic_sink.hpp"

#include <algorithm>
#include <cstdint>
#include <sstream>
#include <string_view>
#include <utility>

#include "source/source_manager.hpp"

namespace muc {
namespace {

std::string location(const SourceManager& sources, Span span) {
  const auto position = sources.line_column(span);
  return sources.file(span.file).path + ":" + std::to_string(position.line) + ":" +
         std::to_string(position.column);
}

// Terminal display width of one UTF-8 code point. Columns in spans are byte-based,
// but carets must follow terminal cells: combining marks are zero-width, East Asian
// wide/full-width characters and emoji are two cells, and other code points are one.
std::size_t code_point_width(std::string_view bytes) {
  if (bytes.empty()) return 0;
  const auto first = static_cast<unsigned char>(bytes[0]);
  std::uint32_t code_point = first;
  if (bytes.size() == 2) {
    code_point =
        (first & 0x1F) << 6 | (static_cast<unsigned char>(bytes[1]) & 0x3F);
  } else if (bytes.size() == 3) {
    code_point = (first & 0x0F) << 12 |
                 (static_cast<unsigned char>(bytes[1]) & 0x3F) << 6 |
                 (static_cast<unsigned char>(bytes[2]) & 0x3F);
  } else if (bytes.size() == 4) {
    code_point = (first & 0x07) << 18 |
                 (static_cast<unsigned char>(bytes[1]) & 0x3F) << 12 |
                 (static_cast<unsigned char>(bytes[2]) & 0x3F) << 6 |
                 (static_cast<unsigned char>(bytes[3]) & 0x3F);
  }

  if ((code_point >= 0x0300 && code_point <= 0x036F) ||
      (code_point >= 0x1AB0 && code_point <= 0x1AFF) ||
      (code_point >= 0x1DC0 && code_point <= 0x1DFF) ||
      (code_point >= 0x20D0 && code_point <= 0x20FF) ||
      (code_point >= 0xFE00 && code_point <= 0xFE0F) ||
      (code_point >= 0xFE20 && code_point <= 0xFE2F) ||
      (code_point >= 0xE0100 && code_point <= 0xE01EF)) {
    return 0;
  }

  if ((code_point >= 0x1100 && code_point <= 0x115F) ||
      (code_point >= 0x2329 && code_point <= 0x232A) ||
      (code_point >= 0x2E80 && code_point <= 0xA4CF) ||
      (code_point >= 0xAC00 && code_point <= 0xD7A3) ||
      (code_point >= 0xF900 && code_point <= 0xFAFF) ||
      (code_point >= 0xFE10 && code_point <= 0xFE19) ||
      (code_point >= 0xFE30 && code_point <= 0xFE6F) ||
      (code_point >= 0xFF00 && code_point <= 0xFF60) ||
      (code_point >= 0xFFE0 && code_point <= 0xFFE6) ||
      (code_point >= 0x1F300 && code_point <= 0x1FAFF) ||
      (code_point >= 0x1F1E6 && code_point <= 0x1F1FF) ||
      (code_point >= 0x20000 && code_point <= 0x3FFFD)) {
    return 2;
  }
  return 1;
}

std::size_t display_width(std::string_view text, std::size_t column = 0) {
  std::size_t width = column;
  for (std::size_t i = 0; i < text.size();) {
    const unsigned char byte = static_cast<unsigned char>(text[i]);
    if (byte == '\t') {
      width += 4 - width % 4;
      i += 1;
      continue;
    }
    if (byte < 0x80) {
      width += 1;
      i += 1;
      continue;
    }
    std::size_t length = 1;
    if ((byte & 0xE0) == 0xC0) {
      length = 2;
    } else if ((byte & 0xF0) == 0xE0) {
      length = 3;
    } else if ((byte & 0xF8) == 0xF0) {
      length = 4;
    }
    length = std::min(length, text.size() - i);
    width += code_point_width(text.substr(i, length));
    i += length;
  }
  return width - column;
}

// Tabs expand to the next multiple of four so the caret column matches what a terminal shows.
// Width is tracked per code point, not per byte, to stay aligned with display_width().
std::string expand_tabs(std::string_view line) {
  std::string out;
  out.reserve(line.size());
  std::size_t width = 0;
  for (std::size_t i = 0; i < line.size();) {
    const unsigned char byte = static_cast<unsigned char>(line[i]);
    if (byte == '\t') {
      const std::size_t spaces = 4 - width % 4;
      out.append(spaces, ' ');
      width += spaces;
      i += 1;
      continue;
    }
    std::size_t length = 1;
    if ((byte & 0xE0) == 0xC0) {
      length = 2;
    } else if ((byte & 0xF0) == 0xE0) {
      length = 3;
    } else if ((byte & 0xF8) == 0xF0) {
      length = 4;
    }
    length = std::min(length, line.size() - i);
    out.append(line.substr(i, length));
    width += code_point_width(line.substr(i, length));
    i += length;
  }
  return out;
}

std::string render_snippet(const SourceManager& sources, Span span) {
  const auto position = sources.line_column(span);
  const std::string_view line = sources.line_text(span.file, position.line);
  const std::uint32_t line_start = span.begin - (position.column - 1);

  const std::size_t byte_column = position.column - 1;
  const std::size_t caret_column = display_width(line.substr(0, std::min(byte_column, line.size())));

  std::size_t caret_width = 1;
  if (span.end > span.begin) {
    const std::size_t line_end = line_start + line.size();
    const std::size_t marked_end = std::min<std::size_t>(span.end, line_end);
    if (marked_end > span.begin) {
      caret_width = std::max<std::size_t>(
          1, display_width(line.substr(byte_column, marked_end - span.begin), caret_column));
    }
  }

  const std::string number = std::to_string(position.line);
  const std::string pad(number.size(), ' ');
  std::string out;
  out += ' ' + pad + " |\n";
  out += ' ' + number + " | " + expand_tabs(line) + '\n';
  out += ' ' + pad + " | " + std::string(caret_column, ' ') + std::string(caret_width, '^') +
         '\n';
  return out;
}

std::string json_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 2);
  for (char ch : text) {
    const unsigned char byte = static_cast<unsigned char>(ch);
    switch (ch) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (byte < 0x20) {
          static constexpr char kHex[] = "0123456789abcdef";
          out += "\\u00";
          out += kHex[byte >> 4];
          out += kHex[byte & 0xF];
        } else {
          out.push_back(ch);
        }
        break;
    }
  }
  return out;
}

void render_json_span(std::ostringstream& out, const SourceManager& sources, Span span) {
  const auto position = sources.line_column(span);
  out << "{\"file\": \"" << json_escape(sources.file(span.file).path) << "\", \"line\": "
      << position.line << ", \"column\": " << position.column << ", \"length\": " << span.length()
      << "}";
}

}  // namespace

void DiagnosticSink::report(Diagnostic diagnostic) {
  switch (diagnostic.severity) {
    case Severity::Error: ++errors_; break;
    case Severity::Warning: ++warnings_; break;
    case Severity::Note:
    case Severity::Hint: break;
  }
  diagnostics_.push_back(std::move(diagnostic));
}

std::string DiagnosticSink::render_text(const SourceManager& sources) const {
  std::string out;
  for (const Diagnostic& diagnostic : diagnostics_) {
    const DiagInfo& info = diag_info(diagnostic.id);
    if (diagnostic.primary && diagnostic.primary->valid()) {
      out += location(sources, *diagnostic.primary) + ": ";
    }
    out += std::string(severity_name(diagnostic.severity)) + "[" + std::string(info.code) +
           "]: " + diagnostic.message + '\n';
    if (diagnostic.primary && diagnostic.primary->valid()) {
      out += render_snippet(sources, *diagnostic.primary);
    }
    for (Span secondary : diagnostic.secondary) {
      if (!secondary.valid()) continue;
      out += "  note: at " + location(sources, secondary) + '\n';
    }
    for (const std::string& note : diagnostic.notes) {
      out += "  note: " + note + '\n';
    }
    if (diagnostic.help) {
      out += "  help: " + *diagnostic.help + '\n';
    }
  }
  return out;
}

std::string DiagnosticSink::render_json(const SourceManager& sources) const {
  std::ostringstream out;
  out << "{\n  \"diagnostics\": [";
  for (std::size_t i = 0; i < diagnostics_.size(); ++i) {
    const Diagnostic& diagnostic = diagnostics_[i];
    const DiagInfo& info = diag_info(diagnostic.id);
    out << (i == 0 ? "\n" : ",\n") << "    {\n"
        << "      \"id\": \"" << json_escape(info.code) << "\",\n"
        << "      \"severity\": \"" << severity_name(diagnostic.severity) << "\",\n"
        << "      \"message\": \"" << json_escape(diagnostic.message) << "\",\n";
    out << "      \"primary\": ";
    if (diagnostic.primary && diagnostic.primary->valid()) {
      render_json_span(out, sources, *diagnostic.primary);
    } else {
      out << "null";
    }
    out << ",\n      \"secondary\": [";
    bool first = true;
    for (Span secondary : diagnostic.secondary) {
      if (!secondary.valid()) continue;
      out << (first ? "\n        " : ",\n        ");
      render_json_span(out, sources, secondary);
      first = false;
    }
    out << (first ? "]" : "\n      ]") << ",\n";
    out << "      \"notes\": [";
    for (std::size_t n = 0; n < diagnostic.notes.size(); ++n) {
      out << (n == 0 ? "\n        \"" : ",\n        \"") << json_escape(diagnostic.notes[n])
          << '"';
    }
    out << (diagnostic.notes.empty() ? "]" : "\n      ]") << ",\n";
    out << "      \"help\": ";
    if (diagnostic.help) {
      out << '"' << json_escape(*diagnostic.help) << '"';
    } else {
      out << "null";
    }
    out << "\n    }";
  }
  out << (diagnostics_.empty() ? "]\n}" : "\n  ]\n}");
  return out.str();
}

void DiagnosticSink::clear() {
  diagnostics_.clear();
  errors_ = 0;
  warnings_ = 0;
}

}  // namespace muc
