// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for load/unit_loader.hpp (use resolution, cycles, dedupe)
// not:       cross-unit visibility (HIR builder)
// pass:      tests
// concept:   units

#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>

#include "base/string_interner.hpp"
#include "config/build_config.hpp"
#include "config/compiler_limits.hpp"
#include "config/target_info.hpp"
#include "diag/diagnostic_sink.hpp"
#include "load/unit_loader.hpp"
#include "source/source_manager.hpp"
#include "test_framework.hpp"

namespace {

struct TempDir {
  std::filesystem::path path;

  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = std::filesystem::temp_directory_path() /
           ("muc_units_" + std::to_string(stamp));
    std::filesystem::create_directories(path);
  }
  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }

  void write(const std::string& name, const std::string& contents) const {
    std::ofstream out(path / name, std::ios::binary);
    out << contents;
  }
};

struct Loaded {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::StringInterner interner;
  muc::TargetInfo target;
  muc::BuildConfig build;
  muc::LoadedUnits units;

  explicit Loaded(const std::filesystem::path& entry)
      : target(muc::host_target()),
        units(muc::load_units(entry, sources, interner, target, build, {}, diag)) {}
};

}  // namespace

MU_TEST(loader, loads_dependencies_before_the_entry) {
  TempDir dir;
  dir.write("dep.mu", "int inc(int x) { return x + 1; }\n");
  dir.write("main.mu", "use dep;\nint main() { return inc(1) - 2; }\n");

  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK_EQ(loaded.units.units.size(), 2u);
  CHECK_EQ(loaded.units.entry_index, 1u);
  CHECK_EQ(loaded.units.units[1].used_units.size(), 1u);
  CHECK_EQ(loaded.units.units[1].used_units[0], 0u);
  CHECK(!loaded.diag.has_errors());
}

MU_TEST(loader, deduplicates_shared_dependencies) {
  TempDir dir;
  dir.write("c.mu", "int helper() { return 7; }\n");
  dir.write("a.mu", "use c;\nint fa() { return helper(); }\n");
  dir.write("b.mu", "use c;\nint fb() { return helper(); }\n");
  dir.write("main.mu", "use a;\nuse b;\nint main() { return fa() + fb() - 14; }\n");

  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK_EQ(loaded.units.units.size(), 4u);  // c, a, b, main
  CHECK(!loaded.diag.has_errors());
}

MU_TEST(loader, reports_missing_units) {
  TempDir dir;
  dir.write("main.mu", "use missing;\nint main() { return 0; }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(!loaded.units.ok);
  CHECK(loaded.diag.has_errors());
}

MU_TEST(loader, reports_use_cycles) {
  TempDir dir;
  dir.write("a.mu", "use b;\nint fa() { return 1; }\n");
  dir.write("b.mu", "use a;\nint fb() { return 2; }\n");
  Loaded loaded(dir.path / "a.mu");
  CHECK(!loaded.units.ok);
  CHECK(loaded.diag.has_errors());
}

MU_TEST(loader, supports_dotted_unit_names) {
  TempDir dir;
  std::filesystem::create_directories(dir.path / "pkg");
  dir.write("pkg/math.mu", "public unit;\nint two() { return 2; }\n");
  dir.write("main.mu", "use pkg.math;\nint main() { return two(); }\n");

  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK_EQ(loaded.units.units.size(), 2u);
}

MU_TEST(loader, rejects_an_entry_with_a_mismatched_unit_header) {
  TempDir dir;
  dir.write("entry.mu", "unit another;\n");
  Loaded loaded(dir.path / "entry.mu");
  CHECK(loaded.diag.has_errors());
  CHECK(!loaded.units.ok);
  bool positioned = false;
  for (const muc::Diagnostic& diagnostic : loaded.diag.diagnostics()) {
    if (diagnostic.id == muc::DiagId::UnitHeaderNameMismatch &&
        diagnostic.primary.has_value()) {
      positioned = diagnostic.primary->begin == 5 && diagnostic.primary->end == 12;
    }
  }
  CHECK(positioned);
}

MU_TEST(loader, directories_do_not_shadow_modules_in_later_search_roots) {
  TempDir dir;
  std::filesystem::create_directories(dir.path / "pkg" / "dep.mu");
  std::filesystem::create_directories(dir.path / "libs" / "pkg");
  dir.write("libs/pkg/dep.mu", "public unit;\n");
  dir.write("main.mu", "use pkg.dep;\n");
  muc::SourceManager sources;
  muc::StringInterner interner;
  muc::DiagnosticSink diag;
  const auto loaded = muc::load_units(dir.path / "main.mu", sources, interner,
                                      muc::host_target(), {}, {}, diag, {dir.path / "libs"});
  CHECK(loaded.ok);
  CHECK(!diag.has_errors());
  CHECK_EQ(loaded.units.front().path, dir.path / "libs/pkg/dep.mu");
}

MU_TEST(loader, inactive_imports_do_not_load_files_or_their_diagnostics) {
  TempDir dir;
  dir.write("valid.mu", "public unit valid;\n");
  dir.write("bad.mu", "#error \"not an active dependency\"\n");
  dir.write("main.mu", "#if false {\nuse valid, bad;\n}\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK(!loaded.diag.has_errors());
  CHECK_EQ(loaded.sources.file_count(), 1u);
  CHECK_EQ(loaded.units.units.size(), 1u);
  CHECK(loaded.units.units.front().used_units.empty());
}

MU_TEST(loader, active_imports_can_select_later_grouped_and_nested_imports) {
  TempDir dir;
  dir.write("flags.mu", "public unit flags;\npublic const bool ENABLED = true;\n");
  dir.write("first.mu", "public unit first;\npublic const int ONE = 1;\n");
  dir.write("second.mu", "public unit second;\npublic const int TWO = 2;\n");
  dir.write("main.mu", "use flags;\n#if ENABLED {\nuse .first,\n second,;\n"
                       "#if ONE + TWO == 3 {\nint main() { return 0; }\n}\n"
                       "#else {\nuse wrong;\n}\n}\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK(!loaded.diag.has_errors());
  CHECK_EQ(loaded.units.units.size(), 4u);
  const auto& entry = loaded.units.units[loaded.units.entry_index];
  CHECK_EQ(entry.used_units.size(), 3u);
  CHECK_EQ(entry.program.functions.size(), 1u);
}

MU_TEST(loader, imports_do_not_expose_constants_before_their_declaration) {
  TempDir dir;
  dir.write("flags.mu", "public unit flags;\npublic const bool ENABLED = true;\n");
  dir.write("main.mu", "#if ENABLED {\nint main() { return 0; }\n}\nuse flags;\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(!loaded.units.ok);
  CHECK(loaded.diag.has_errors());
}

MU_TEST(loader, inactive_back_edges_do_not_form_cycles) {
  TempDir dir;
  dir.write("a.mu", "use b;\n");
  dir.write("b.mu", "#if false {\nuse a;\n}\n");
  Loaded loaded(dir.path / "a.mu");
  CHECK(loaded.units.ok);
  CHECK(!loaded.diag.has_errors());
  CHECK_EQ(loaded.units.units.size(), 2u);
  CHECK(loaded.units.units.front().used_units.empty());
}

MU_TEST(loader, exported_ulong_constants_keep_unsigned_comparison_semantics) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const ulong HIGH = 0xFFFFFFFFFFFFFFFFUL;\n"
            "public const ulong WRAPPED = 0x8000000000000000UL * 2UL;\n"
            "public const uint HALF_MASK = ~0u >> 1;\n");
  dir.write("main.mu",
            "use flags;\n"
            "#if HIGH > 1 and WRAPPED == 0 and HALF_MASK == 2147483647u {\n"
            "int selected() { return 0; }\n"
            "}\n"
            "#else {\n"
            "int fallback() { return 1; }\n"
            "}\n");
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::StringInterner interner;
  const auto loaded = muc::load_units(dir.path / "main.mu", sources, interner,
                                      muc::host_target(), {}, {}, diag);
  CHECK(loaded.ok);
  CHECK(!diag.has_errors());
  if (!loaded.ok) return;
  const auto& entry = loaded.units[loaded.entry_index];
  CHECK_EQ(entry.program.functions.size(), 1u);
  if (entry.program.functions.size() == 1u) {
    CHECK_EQ(interner.view(entry.program.functions[0]->name), std::string_view("selected"));
  }
}

MU_TEST(loader, rejects_excessively_deep_unit_dependency_chains) {
  TempDir dir;
  constexpr int kUnits = 40;
  for (int i = 0; i < kUnits; ++i) {
    std::string source;
    if (i + 1 < kUnits) source = "use u" + std::to_string(i + 1) + ";\n";
    dir.write("u" + std::to_string(i) + ".mu", source);
  }
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::StringInterner interner;
  const auto loaded = muc::load_units(dir.path / "u0.mu", sources, interner,
                                      muc::host_target(), {}, {}, diag, {}, 16);
  CHECK(!loaded.ok);
  CHECK(diag.has_errors());
}

MU_TEST(loader, rejects_programs_over_the_unit_limit) {
  TempDir dir;
  std::string entry;
  for (std::size_t i = 0; i < muc::kMaxUnits; ++i) {
    const std::string name = "u" + std::to_string(i);
    dir.write(name + ".mu", "");
    entry += "use " + name + ";\n";
  }
  dir.write("main.mu", entry);
  Loaded loaded(dir.path / "main.mu");
  CHECK(!loaded.units.ok);
  bool reported = false;
  for (const muc::Diagnostic& diagnostic : loaded.diag.diagnostics()) {
    if (diagnostic.id == muc::DiagId::UnitLimit) reported = true;
  }
  CHECK(reported);
}

MU_TEST(loader, exported_signed_negative_constants_keep_signed_range) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const int NEGATIVE = -7;\n");
  dir.write("main.mu",
            "use flags;\n"
            "#if NEGATIVE < 0 { int selected() { return 0; } }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK(!loaded.diag.has_errors());
}

MU_TEST(loader, does_not_export_integer_initializer_as_bool_constant) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const bool INVALID = 1;\n");
  dir.write("main.mu", "use flags;\n#if INVALID { int selected() { return 0; } }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(!loaded.units.ok);
  CHECK(loaded.diag.has_errors());
}

MU_TEST(loader, does_not_export_out_of_range_unsigned_constant) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const byte INVALID = 256;\n");
  dir.write("main.mu", "use flags;\n#if INVALID == 0 { int selected() { return 0; } }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(!loaded.units.ok);
  CHECK(loaded.diag.has_errors());
}

MU_TEST(loader, does_not_export_negative_signed_initializer_as_ulong) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const ulong INVALID = -1;\n");
  dir.write("main.mu", "use flags;\n#if INVALID > 0 { int selected() { return 0; } }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(!loaded.units.ok);
  CHECK(loaded.diag.has_errors());
}

MU_TEST(loader, imported_constants_use_width_aware_integer_promotions) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const long NEGATIVE = -1L;\n"
            "public const uint ONE = 1u;\n");
  dir.write("main.mu",
            "use flags;\n"
            "#if NEGATIVE < ONE { int selected() { return 0; } }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK(!loaded.diag.has_errors());
  if (!loaded.units.ok) return;
  const auto& entry = loaded.units.units[loaded.units.entry_index];
  CHECK_EQ(entry.program.functions.size(), 1u);
}

MU_TEST(loader, exported_small_integers_are_promoted_before_use) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const byte BYTE = 200;\n"
            "public const char CHARACTER = 100;\n"
            "public const char MINIMUM = -128;\n"
            "public const int SUM = BYTE + CHARACTER;\n"
            "public const int SHIFTED = BYTE << 1;\n"
            "public const int WIDER = -MINIMUM;\n"
            "public const bool LESS = BYTE < CHARACTER;\n");
  dir.write("main.mu",
            "use flags;\n"
            "#if SUM == 300 and SHIFTED == 400 and WIDER == 128 and not LESS {\n"
            "int selected() { return 0; }\n"
            "}\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK(!loaded.diag.has_errors());
  if (!loaded.units.ok) return;
  const auto& entry = loaded.units.units[loaded.units.entry_index];
  CHECK_EQ(entry.program.functions.size(), 1u);
}

MU_TEST(loader, exported_bitwise_constants_keep_signed_wider_operands) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const long MIXED = -1L | 0x80000000u;\n");
  dir.write("main.mu",
            "use flags;\n"
            "#if MIXED < 0 { int selected() { return 0; } }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK(!loaded.diag.has_errors());
  if (!loaded.units.ok) return;
  const auto& entry = loaded.units.units[loaded.units.entry_index];
  CHECK_EQ(entry.program.functions.size(), 1u);
}

MU_TEST(loader, exported_equality_uses_width_aware_promotions) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const bool SAME_WIDTH = -1 == 0xFFFFFFFFu;\n"
            "public const bool SAME_VALUE = 1L == 1u;\n");
  dir.write("main.mu",
            "use flags;\n"
            "#if SAME_WIDTH and SAME_VALUE { int selected() { return 0; } }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK(!loaded.diag.has_errors());
  if (!loaded.units.ok) return;
  const auto& entry = loaded.units.units[loaded.units.entry_index];
  CHECK_EQ(entry.program.functions.size(), 1u);
}

MU_TEST(loader, rejects_mixed_bool_and_integer_constant_operands) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const bool EQ_INTEGER = true == 1;\n"
            "public const bool NE_INTEGER = false != 0;\n"
            "public const bool ARITH = true + 1;\n"
            "public const bool BITWISE = true & 1;\n"
            "public const bool ORDERED = true < false;\n"
            "public const bool LOGICAL_MIXED = true and 1;\n"
            "public const bool NOT_INTEGER = not 1;\n");
  dir.write("main.mu", "use flags;\n#if EQ_INTEGER { int selected() { return 0; } }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.diag.has_errors());
}

MU_TEST(loader, accepts_pure_bool_constant_operators) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const bool AND_OPERANDS = true and not false;\n"
            "public const bool EQ_BOOL = true == true;\n");
  dir.write("main.mu",
            "use flags;\n"
            "#if AND_OPERANDS and EQ_BOOL { int selected() { return 0; } }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.units.ok);
  CHECK(!loaded.diag.has_errors());
}

MU_TEST(loader, rejects_float_constant_at_the_int64_upper_bound) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const long BIG = 9223372036854775808.0 as long;\n");
  dir.write("main.mu", "use flags;\n#if BIG > 0 { int selected() { return 0; } }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(loaded.diag.has_errors());
}

MU_TEST(loader, accepts_float_constant_below_the_int64_upper_bound) {
  TempDir dir;
  dir.write("flags.mu",
            "public unit flags;\n"
            "public const long EDGE = 9223372036854774784.0 as long;\n");
  dir.write("main.mu", "use flags;\nint main() { return 0; }\n");
  Loaded loaded(dir.path / "main.mu");
  CHECK(!loaded.diag.has_errors());
}

MU_TEST(loader, entry_must_be_in_a_library_top_level_directory) {
  TempDir dir;
  std::filesystem::create_directories(dir.path / "app" / "sub");
  dir.write("app/main.mu", "int main() { return 0; }\n");
  dir.write("app/sub/nested.mu", "int main() { return 0; }\n");
  {
    muc::SourceManager sources;
    muc::DiagnosticSink diag;
    muc::StringInterner interner;
    const muc::TargetInfo target = muc::host_target();
    muc::BuildConfig build;
    const std::vector<std::filesystem::path> roots{dir.path};
    const muc::LoadedUnits ok =
        muc::load_units(dir.path / "app" / "main.mu", sources, interner, target, build, {},
                        diag, roots);
    CHECK(ok.ok);
    CHECK(!diag.has_errors());
  }
  {
    muc::SourceManager sources;
    muc::DiagnosticSink diag;
    muc::StringInterner interner;
    const muc::TargetInfo target = muc::host_target();
    muc::BuildConfig build;
    const std::vector<std::filesystem::path> roots{dir.path};
    const muc::LoadedUnits bad =
        muc::load_units(dir.path / "app" / "sub" / "nested.mu", sources, interner, target,
                        build, {}, diag, roots);
    CHECK(!bad.ok);
    CHECK(diag.has_errors());
  }
}

MU_TEST(loader, records_use_aliases_and_rejects_duplicates) {
  TempDir dir;
  dir.write("dep.mu", "public int f() { return 1; }\n");
  dir.write("other.mu", "public int g() { return 2; }\n");
  dir.write("main.mu", "use dep as d, other as o;\nint main() { return 0; }\n");
  {
    Loaded loaded(dir.path / "main.mu");
    CHECK(loaded.units.ok);
    CHECK(!loaded.diag.has_errors());
    const auto& entry = loaded.units.units[loaded.units.entry_index];
    CHECK_EQ(entry.use_aliases.size(), 2u);
    if (entry.use_aliases.size() == 2u) {
      CHECK_EQ(entry.use_aliases[0].alias, std::string("d"));
      CHECK_EQ(entry.use_aliases[1].alias, std::string("o"));
      CHECK_EQ(loaded.units.units[entry.use_aliases[0].target].unit_name,
               std::string("dep"));
      CHECK_EQ(loaded.units.units[entry.use_aliases[1].target].unit_name,
               std::string("other"));
    }
  }
  dir.write("bad.mu", "use dep as x;\nuse other as x;\nint main() { return 0; }\n");
  {
    Loaded loaded(dir.path / "bad.mu");
    CHECK(loaded.diag.has_errors());
  }
}
