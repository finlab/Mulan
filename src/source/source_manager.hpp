// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      loaded source files, their line tables, and spans over them
// not:       `#if` splicing or the source map (a later pass produces those atop this)
// pass:      source onwards
// concept:   source text

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "base/id.hpp"
#include "base/result.hpp"
#include "source/span.hpp"

namespace muc {

struct LineColumn {
  std::uint32_t line = 0;    // 1-based
  std::uint32_t column = 0;  // 1-based, in UTF-8 bytes within the line
};

enum class LoadErrorKind { NotFound, NotAFile, Io, TooLarge };

struct LoadError {
  LoadErrorKind kind = LoadErrorKind::Io;
  std::string message;
};

class SourceManager {
 public:
  // INVARIANT: `contents` uses LF newlines only (CRLF and CR are normalized on add/load), so
  // every span offset and line table entry is relative to the normalized text.
  struct File {
    std::string path;  // logical path shown in diagnostics; not necessarily on disk
    std::string contents;
    std::vector<std::uint32_t> line_starts;  // byte offset of each line start
    bool synthetic = false;
  };

  FileId add_file(std::string path, std::string contents, bool synthetic = false);
  Result<FileId, LoadError> load_file(const std::filesystem::path& path);

  // INVARIANT: `id` must be valid and was returned by this SourceManager.
  [[nodiscard]] const File& file(FileId id) const;
  [[nodiscard]] std::string_view text(FileId id) const;
  [[nodiscard]] std::string_view text(Span span) const;
  [[nodiscard]] Span full_span(FileId id) const;

  [[nodiscard]] LineColumn line_column(Span span) const;
  [[nodiscard]] LineColumn line_column(FileId id, std::uint32_t offset) const;
  [[nodiscard]] std::uint32_t line_of(FileId id, std::uint32_t offset) const;

  // The line without its trailing "\r\n" or "\n"; tabs are not expanded.
  [[nodiscard]] std::string_view line_text(FileId id, std::uint32_t line) const;

  [[nodiscard]] std::size_t file_count() const noexcept { return files_.size(); }

 private:
  std::vector<File> files_;
  std::size_t total_source_bytes_ = 0;
};

}  // namespace muc
