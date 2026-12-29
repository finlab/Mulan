// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for source/span.hpp and source/source_manager.hpp
// not:       compiler behavior
// pass:      tests
// concept:   source text

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include "config/compiler_limits.hpp"
#include "source/source_manager.hpp"
#include "test_framework.hpp"

MU_TEST(source, line_and_column_are_one_based) {
  muc::SourceManager sources;
  const muc::FileId file = sources.add_file("a.mu", "let x = 1\nlet y = 2\n");
  const muc::LineColumn first = sources.line_column(file, 0);
  const muc::LineColumn second = sources.line_column(file, 10);

  CHECK_EQ(first.line, 1u);
  CHECK_EQ(first.column, 1u);
  CHECK_EQ(second.line, 2u);
  CHECK_EQ(second.column, 1u);
}

MU_TEST(source, span_text_is_a_half_open_slice) {
  muc::SourceManager sources;
  const muc::FileId file = sources.add_file("a.mu", "let value = 1;\n");
  const muc::Span span{file, 0, 3};

  CHECK_EQ(sources.text(span), std::string_view("let"));
  CHECK_EQ(span.length(), 3u);
  CHECK_EQ(sources.full_span(file).length(), 15u);
}

MU_TEST(source, normalizes_crlf_and_lone_cr_to_lf) {
  muc::SourceManager sources;
  const muc::FileId file = sources.add_file("crlf.mu", "a\r\nb\rc\n");
  CHECK_EQ(sources.text(file), std::string_view("a\nb\nc\n"));
  CHECK_EQ(sources.line_text(file, 1), std::string_view("a"));
  CHECK_EQ(sources.line_text(file, 2), std::string_view("b"));
  CHECK_EQ(sources.line_column(file, 2).line, 2u);
  CHECK_EQ(sources.line_column(file, 2).column, 1u);
}

MU_TEST(source, trailing_newline_does_not_create_an_empty_last_line) {
  muc::SourceManager sources;
  const muc::FileId file = sources.add_file("a.mu", "x\n");
  CHECK_EQ(sources.file(file).line_starts.size(), 1u);
  CHECK_EQ(sources.line_of(file, 1), 1u);
}

MU_TEST(source, synthetic_files_are_marked) {
  muc::SourceManager sources;
  const muc::FileId real = sources.add_file("a.mu", "");
  const muc::FileId generated = sources.add_file("<builtin>", "", true);
  CHECK(!sources.file(real).synthetic);
  CHECK(sources.file(generated).synthetic);
  CHECK_EQ(sources.file_count(), 2u);
}

MU_TEST(source, load_file_reads_bytes) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto path = std::filesystem::temp_directory_path() /
                    ("muc_source_load_" + std::to_string(stamp) + ".mu");
  {
    std::ofstream out(path, std::ios::binary);
    out << "hello\nworld\n";
  }

  muc::SourceManager sources;
  auto loaded = sources.load_file(path);
  CHECK(loaded.has_value());
  CHECK_EQ(sources.text(loaded.value()), std::string_view("hello\nworld\n"));
  CHECK_EQ(sources.file(loaded.value()).path, path.string());
  CHECK_EQ(sources.line_column(loaded.value(), 6).line, 2u);

  std::filesystem::remove(path);
}

MU_TEST(source, load_file_reports_missing_file) {
  muc::SourceManager sources;
  auto loaded = sources.load_file("definitely_missing_muc_source.mu");
  CHECK(!loaded.has_value());
  CHECK(loaded.error().kind == muc::LoadErrorKind::NotFound);
}

MU_TEST(source, load_file_rejects_files_over_the_size_limit) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto path = std::filesystem::temp_directory_path() /
                    ("muc_source_oversized_" + std::to_string(stamp) + ".mu");
  {
    std::ofstream out(path, std::ios::binary);
    out << "x";
  }
  std::error_code ec;
  std::filesystem::resize_file(path, muc::kMaxSourceBytes + 1, ec);
  CHECK(!ec);

  muc::SourceManager sources;
  auto loaded = sources.load_file(path);
  CHECK(!loaded.has_value());
  CHECK(loaded.error().kind == muc::LoadErrorKind::TooLarge);
  CHECK_EQ(sources.file_count(), 0u);

  std::filesystem::remove(path, ec);
}
