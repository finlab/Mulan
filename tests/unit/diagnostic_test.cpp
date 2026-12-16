// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for diag/diagnostic.hpp and diag/diagnostic_sink.hpp
// not:       compiler behavior
// pass:      tests
// concept:   diagnostic output

#include <string>

#include "diag/diagnostic.hpp"
#include "diag/diagnostic_sink.hpp"
#include "source/source_manager.hpp"
#include "test_framework.hpp"

MU_TEST(diagnostic, registry_has_stable_codes_and_severities) {
  const muc::DiagInfo& info = muc::diag_info(muc::DiagId::InvalidTarget);
  CHECK_EQ(std::string(info.code), std::string("E_INVALID_TARGET"));
  CHECK(info.severity == muc::Severity::Error);
  CHECK(muc::make_diagnostic(muc::DiagId::WarnDirectiveWarning).severity == muc::Severity::Warning);
  CHECK(muc::make_diagnostic(muc::DiagId::HintLargeArrayCopy).severity == muc::Severity::Hint);
}

MU_TEST(diagnostic, uses_default_message_only_when_none_is_given) {
  CHECK_EQ(muc::make_diagnostic(muc::DiagId::SourceNotFound).message,
           std::string("source file not found"));
  CHECK_EQ(muc::make_diagnostic(muc::DiagId::SourceNotFound, "a.mu: missing").message,
           std::string("a.mu: missing"));
}

MU_TEST(diagnostic_sink, counts_by_severity_and_preserves_report_order) {
  muc::DiagnosticSink sink;
  sink.report(muc::make_diagnostic(muc::DiagId::SourceNotFound));
  sink.report(muc::make_diagnostic(muc::DiagId::WarnDirectiveWarning));
  sink.report(muc::make_diagnostic(muc::DiagId::HintLargeArrayCopy));

  CHECK(sink.has_errors());
  CHECK_EQ(sink.error_count(), 1u);
  CHECK_EQ(sink.warning_count(), 1u);
  CHECK_EQ(sink.diagnostics().size(), 3u);
  CHECK(sink.diagnostics()[0].id == muc::DiagId::SourceNotFound);
  CHECK(sink.diagnostics()[2].id == muc::DiagId::HintLargeArrayCopy);

  sink.clear();
  CHECK(!sink.has_errors());
  CHECK_EQ(sink.diagnostics().size(), 0u);
}

MU_TEST(diagnostic_sink, text_render_has_location_snippet_and_caret) {
  muc::SourceManager sources;
  const muc::FileId file = sources.add_file("a.mu", "let value = other;\n");

  muc::Diagnostic diagnostic =
      muc::make_diagnostic(muc::DiagId::InternalError, "unknown name 'other'");
  diagnostic.primary = muc::Span{file, 12, 17};
  diagnostic.notes.push_back("the name was not declared in this scope");
  diagnostic.help = "did you mean 'other_'?";
  muc::DiagnosticSink sink;
  sink.report(diagnostic);

  const std::string text = sink.render_text(sources);
  CHECK(text.find("a.mu:1:13: error[E_INTERNAL]: unknown name 'other'") != std::string::npos);
  CHECK(text.find("let value = other;") != std::string::npos);
  CHECK(text.find("^^^^^") != std::string::npos);
  CHECK(text.find("note: the name was not declared in this scope") != std::string::npos);
  CHECK(text.find("help: did you mean 'other_'?") != std::string::npos);
}

MU_TEST(diagnostic_sink, text_render_without_a_span_has_no_gutter) {
  muc::SourceManager sources;
  muc::DiagnosticSink sink;
  sink.report(muc::make_diagnostic(muc::DiagId::SourceNotFound, "a.mu: missing"));
  CHECK_EQ(sink.render_text(sources), std::string("error[E_SOURCE_NOT_FOUND]: a.mu: missing\n"));
}

MU_TEST(diagnostic_sink, text_render_aligns_caret_across_tabs) {
  muc::SourceManager sources;
  const muc::FileId file = sources.add_file("tabs.mu", "\tvalue\n");
  muc::Diagnostic diagnostic = muc::make_diagnostic(muc::DiagId::InternalError, "off");
  diagnostic.primary = muc::Span{file, 1, 6};
  muc::DiagnosticSink sink;
  sink.report(diagnostic);

  const std::string text = sink.render_text(sources);
  // The tab expands to four spaces, so the caret sits under 'v' (display column 4).
  CHECK(text.find("   |     ^^^^^") != std::string::npos);
}

MU_TEST(diagnostic_sink, json_render_has_stable_fields_and_escaping) {
  muc::SourceManager sources;
  const muc::FileId file = sources.add_file("a.mu", "let value = other;\n");

  muc::Diagnostic diagnostic =
      muc::make_diagnostic(muc::DiagId::InternalError, "say \"hi\"\nthen stop");
  diagnostic.primary = muc::Span{file, 12, 17};
  muc::DiagnosticSink sink;
  sink.report(diagnostic);

  const std::string json = sink.render_json(sources);
  CHECK(json.find("\"id\": \"E_INTERNAL\"") != std::string::npos);
  CHECK(json.find("\"severity\": \"error\"") != std::string::npos);
  CHECK(json.find("\"message\": \"say \\\"hi\\\"\\nthen stop\"") != std::string::npos);
  CHECK(json.find("\"line\": 1, \"column\": 13, \"length\": 5") != std::string::npos);
  CHECK(json.find("\"primary\": null") == std::string::npos);
  CHECK(json.find("\"help\": null") != std::string::npos);
}

MU_TEST(diagnostic_sink, json_render_without_span_uses_null) {
  muc::SourceManager sources;
  muc::DiagnosticSink sink;
  sink.report(muc::make_diagnostic(muc::DiagId::SourceNotFound));
  const std::string json = sink.render_json(sources);
  CHECK(json.find("\"primary\": null") != std::string::npos);
  CHECK(json.find("\"secondary\": []") != std::string::npos);
  CHECK(json.find("\"notes\": []") != std::string::npos);
}

MU_TEST(diagnostic_sink, caret_width_uses_tab_stop_on_source_line) {
  muc::SourceManager sources;
  const auto file = sources.add_file("tabs.mu", "ab\tX\n");
  auto diagnostic = muc::make_diagnostic(muc::DiagId::InternalError);
  diagnostic.primary = muc::Span{file, 2, 4};
  muc::DiagnosticSink sink;
  sink.report(diagnostic);
  CHECK(sink.render_text(sources).find(" 1 | ab  X\n   |   ^^^\n") != std::string::npos);
}

namespace {

std::size_t caret_index(const std::string& text) {
  const std::size_t caret = text.rfind('^');
  if (caret == std::string::npos) return std::string::npos;
  const std::size_t line_start = text.rfind('\n', caret);
  return caret - (line_start == std::string::npos ? 0 : line_start + 1);
}

std::size_t rendered_caret_column(const std::string& source, std::uint32_t begin,
                                  std::uint32_t end) {
  muc::SourceManager sources;
  const auto file = sources.add_file("caret.mu", source);
  auto diagnostic = muc::make_diagnostic(muc::DiagId::InternalError, "off");
  diagnostic.primary = muc::Span{file, begin, end};
  muc::DiagnosticSink sink;
  sink.report(diagnostic);
  return caret_index(sink.render_text(sources));
}

}  // namespace

MU_TEST(diagnostic_sink, caret_width_counts_utf8_cells_not_bytes) {
  // 'X' sits after one ASCII cell, after a two-byte 'é', and after 'e' plus a
  // combining accent; all three must place the caret in the same cell.
  const std::size_t ascii = rendered_caret_column("a X\n", 2, 3);
  const std::size_t latin = rendered_caret_column("\xC3\xA9 X\n", 3, 4);
  const std::size_t combining = rendered_caret_column("e\xCC\x81 X\n", 4, 5);
  CHECK_EQ(latin, ascii);
  CHECK_EQ(combining, ascii);
}
