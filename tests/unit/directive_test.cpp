// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for source/directive.hpp (#if splicing and directive diagnostics)
// not:       parsing or codegen
// pass:      tests
// concept:   conditional compilation

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "config/build_config.hpp"
#include "config/target_info.hpp"
#include "diag/diagnostic_sink.hpp"
#include "source/directive.hpp"
#include "source/source_manager.hpp"
#include "syntax/lex/lexer.hpp"
#include "test_framework.hpp"

namespace {

struct Spliced {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::FileId file;
  muc::TokenStream tokens;
  std::map<std::string, std::string> defines;

  explicit Spliced(std::string text)
      : Spliced(std::move(text), muc::host_target(), muc::BuildConfig{}) {}

  Spliced(std::string text, muc::TargetInfo target, muc::BuildConfig build,
          std::map<std::string, std::string> defines = {},
          muc::DirectiveTypeResolver resolver = {})
      : defines(std::move(defines)) {
    file = sources.add_file("test.mu", std::move(text));
    muc::TokenStream raw = muc::Lexer(sources, file, diag).tokenize();
    tokens = muc::splice_directives(raw, sources, target, build, this->defines, diag,
                                    resolver);
  }

  [[nodiscard]] bool has(std::string_view text) const {
    for (const muc::Token& token : tokens.tokens) {
      if (sources.text(token.span) == text) return true;
    }
    return false;
  }
};

}  // namespace

MU_TEST(directives, removes_inactive_branches) {
  Spliced spliced(
      "#if false {\n"
      "int dead;\n"
      "}\n"
      "#else {\n"
      "int live;\n"
      "}\n");
  CHECK(!spliced.diag.has_errors());
  CHECK(!spliced.has("dead"));
  CHECK(spliced.has("live"));
}

MU_TEST(directives, reports_arms_and_forces_a_dead_arm) {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  const muc::FileId file = sources.add_file(
      "test.mu",
      "#if false {\nint dead;\n}\n#else {\nint live;\n}\n");
  const muc::TokenStream raw = muc::Lexer(sources, file, diag).tokenize();
  const muc::DirectiveSpliceResult spliced = muc::splice_directives_with_arms(
      raw, sources, muc::host_target(), muc::BuildConfig{}, {}, {}, diag);
  CHECK(!diag.has_errors());
  CHECK(spliced.arms.size() == 2);
  CHECK(!spliced.arms[0].active);
  CHECK(spliced.arms[1].active);
  CHECK(spliced.arms[0].ordinal == 0);
  CHECK(spliced.arms[1].ordinal == 1);
  const std::size_t chain = spliced.arms[0].chain_begin;
  const auto has = [&](const muc::TokenStream& tokens, std::string_view text) {
    for (const muc::Token& token : tokens.tokens) {
      if (sources.text(token.span) == text) return true;
    }
    return false;
  };
  CHECK(!has(spliced.tokens, "dead"));
  CHECK(has(spliced.tokens, "live"));
  // Forcing the dead arm selects it and turns the real arm off.
  muc::DiagnosticSink forced_diag;
  const muc::DirectiveSpliceResult forced = muc::splice_directives_with_arms(
      raw, sources, muc::host_target(), muc::BuildConfig{}, {}, {}, forced_diag, {}, {},
      {{chain, 0}});
  CHECK(!forced_diag.has_errors());
  CHECK(has(forced.tokens, "dead"));
  CHECK(!has(forced.tokens, "live"));
}

MU_TEST(directives, forcing_a_nested_dead_arm_keeps_ancestors) {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  const muc::FileId file = sources.add_file(
      "test.mu",
      "#if false {\n"
      "#if false {\nint inner;\n}\n"
      "}\n"
      "#else {\nint live;\n}\n");
  const muc::TokenStream raw = muc::Lexer(sources, file, diag).tokenize();
  const muc::DirectiveSpliceResult spliced = muc::splice_directives_with_arms(
      raw, sources, muc::host_target(), muc::BuildConfig{}, {}, {}, diag);
  CHECK(!diag.has_errors());
  CHECK(spliced.arms.size() == 3);
  const std::size_t outer_chain = spliced.arms[0].chain_begin;
  const std::size_t inner_chain = spliced.arms[1].chain_begin;
  CHECK(spliced.arms[1].parent == 0);
  muc::DiagnosticSink forced_diag;
  const muc::DirectiveSpliceResult forced = muc::splice_directives_with_arms(
      raw, sources, muc::host_target(), muc::BuildConfig{}, {}, {}, forced_diag, {}, {},
      {{outer_chain, 0}, {inner_chain, 0}});
  CHECK(!forced_diag.has_errors());
  const auto has = [&](std::string_view text) {
    for (const muc::Token& token : forced.tokens.tokens) {
      if (sources.text(token.span) == text) return true;
    }
    return false;
  };
  CHECK(has("inner"));
  CHECK(!has("live"));
}

MU_TEST(directives, supports_elif_chains_and_nesting) {
  Spliced spliced(
      "#if false {\n"
      "int a;\n"
      "}\n"
      "#elif true {\n"
      "  #if true {\n"
      "  int b;\n"
      "  }\n"
      "}\n");
  CHECK(!spliced.diag.has_errors());
  CHECK(!spliced.has("a"));
  CHECK(spliced.has("b"));
}

MU_TEST(directives, evaluates_constant_expressions) {
  Spliced spliced(
      "#if 1 + 2 * 3 == 7 and \"ab\" < \"ac\" {\n"
      "int yes;\n"
      "}\n"
      "#if not false {\n"
      "int also;\n"
      "}\n");
  CHECK(!spliced.diag.has_errors());
  CHECK(spliced.has("yes"));
  CHECK(spliced.has("also"));
}

MU_TEST(directives, reports_errors_only_in_active_regions) {
  Spliced spliced(
      "#if false {\n"
      "#error \"hidden\"\n"
      "}\n"
      "#error \"visible\"\n");
  CHECK(spliced.diag.has_errors());
  CHECK_EQ(spliced.diag.error_count(), 1u);
  CHECK(spliced.diag.diagnostics()[0].message.find("visible") != std::string::npos);
}

MU_TEST(directives, warning_and_hint_use_their_severities) {
  Spliced spliced("#warning \"careful\"\n#hint \"try this\"\n");
  CHECK(!spliced.diag.has_errors());
  CHECK_EQ(spliced.diag.warning_count(), 1u);
  CHECK_EQ(spliced.diag.diagnostics().size(), 2u);
  CHECK(spliced.diag.diagnostics()[1].severity == muc::Severity::Note);
}

MU_TEST(directives, assert_checks_the_condition) {
  Spliced ok("#assert 1 + 1 == 2 : \"math\"\n");
  CHECK(!ok.diag.has_errors());

  Spliced semicolon("#assert 1 == 1;\n");
  CHECK(!semicolon.diag.has_errors());

  Spliced failed("#assert false : \"boom\"\n");
  CHECK(failed.diag.has_errors());
  CHECK(failed.diag.diagnostics()[0].message.find("boom") != std::string::npos);
}

MU_TEST(directives, uses_target_and_build_constants) {
  const muc::TargetInfo windows = muc::parse_target("x86_64-pc-windows-msvc").value();
  const muc::TargetInfo linux = muc::parse_target("aarch64-unknown-linux-gnu").value();
  const muc::BuildConfig debug = muc::BuildConfig::debug();
  const muc::BuildConfig release = muc::BuildConfig::release();

  const std::string condition =
      "use std.comptime;\n"
      "#if target_os == TargetOS.Windows and target_arch == TargetArch.X86_64 "
      "and target_pointer_bits == 64 and is_debug_build {\nint win;\n}\n";
  Spliced on_windows(condition, windows, debug);
  CHECK(!on_windows.diag.has_errors());
  CHECK(on_windows.has("win"));

  Spliced on_linux(condition, linux, release);
  CHECK(!on_linux.diag.has_errors());
  CHECK(!on_linux.has("win"));

  Spliced release_only(
      "use std.comptime;\n#if is_debug_build {\nint dbg;\n}\n#else {\nint rel;\n}\n", windows,
      release);
  CHECK(!release_only.diag.has_errors());
  CHECK(release_only.has("rel"));

  muc::BuildConfig single_thread = muc::BuildConfig::debug();
  single_thread.single_thread = true;
  Spliced single("use std.comptime;\n#if is_single_threaded {\nint st;\n}\n", windows,
                 single_thread);
  CHECK(!single.diag.has_errors());
  CHECK(single.has("st"));

  Spliced bad("use std.comptime;\n#if TargetOS.Plan9 == target_os {\n}\n", windows, debug);
  CHECK(bad.diag.has_errors());
}

MU_TEST(directives, comptime_names_require_use) {
  const muc::TargetInfo windows = muc::parse_target("x86_64-pc-windows-msvc").value();
  const muc::BuildConfig build = muc::BuildConfig::debug();

  CHECK(
      Spliced("#if target_os == TargetOS.Windows {\n}\n", windows, build).diag.has_errors());
  CHECK(Spliced("#if is_defined(\"X\") {\n}\n", windows, build).diag.has_errors());
  // A `use` after the directive does not retroactively apply.
  CHECK(Spliced("#if is_debug_build {\n}\nuse std.comptime;\n", windows, build)
            .diag.has_errors());
  // A `use` in an inactive region does not count.
  CHECK(Spliced("#if false {\nuse std.comptime;\n}\n#if is_debug_build {\n}\n", windows, build)
            .diag.has_errors());
}

MU_TEST(directives, supports_user_defines) {
  const muc::TargetInfo windows = muc::parse_target("x86_64-pc-windows-msvc").value();
  const muc::BuildConfig build = muc::BuildConfig::debug();

  Spliced defined("use std.comptime;\n#if is_defined(\"FEATURE\") {\nint f;\n}\n", windows,
                  build, {{"FEATURE", "1"}});
  CHECK(!defined.diag.has_errors());
  CHECK(defined.has("f"));

  Spliced undefined("use std.comptime;\n#if is_defined(\"FEATURE\") {\nint f;\n}\n", windows,
                    build);
  CHECK(!undefined.has("f"));

  Spliced level(
      "use std.comptime;\n#if get_define_int(\"LEVEL\") >= 3 {\nint hi;\n}\n", windows, build,
      {{"LEVEL", "3"}});
  CHECK(!level.diag.has_errors());
  CHECK(level.has("hi"));

  Spliced missing(
      "use std.comptime;\n#if get_define_int(\"NOPE\") == 0 {\nint zero;\n}\n", windows, build);
  CHECK(!missing.diag.has_errors());
  CHECK(missing.has("zero"));

  Spliced text(
      "use std.comptime;\n#if get_define_string(\"NAME\") == \"mulan\" {\nint ok;\n}\n", windows,
      build, {{"NAME", "mulan"}});
  CHECK(!text.diag.has_errors());
  CHECK(text.has("ok"));

  Spliced absent("use std.comptime;\n#if get_define_string(\"NONE\") == \"\" {\nint empty;\n}\n",
                 windows, build);
  CHECK(!absent.diag.has_errors());
  CHECK(absent.has("empty"));

  Spliced bad("use std.comptime;\n#if get_define_int(\"BAD\") {\n}\n", windows, build,
              {{"BAD", "x"}});
  CHECK(bad.diag.has_errors());
  // S18.5.R08.4 with S01.4.R01.3: octal spellings are not integers in a define value.
  for (const char* octal : {"00", "010", "08", "-010"}) {
    Spliced leading_zero("use std.comptime;\n#if get_define_int(\"BAD\") == 10 {\n}\n",
                         windows, build, {{"BAD", octal}});
    CHECK(leading_zero.diag.has_errors());
  }
  Spliced zero("use std.comptime;\n#if get_define_int(\"ZERO\") == 0 {\nint zero_ok;\n}\n",
               windows, build, {{"ZERO", "0"}});
  CHECK(!zero.diag.has_errors());
  CHECK(zero.has("zero_ok"));
  Spliced hex("use std.comptime;\n#if get_define_int(\"HEX\") == 16 {\nint hex_ok;\n}\n",
              windows, build, {{"HEX", "0x10"}});
  CHECK(!hex.diag.has_errors());
  CHECK(hex.has("hex_ok"));
}

MU_TEST(directives, rejects_malformed_directives) {
  CHECK(Spliced("#if 1 {\nint x;\n}\n").diag.has_errors());       // non-bool condition
  CHECK(Spliced("#wat\n").diag.has_errors());                     // unknown directive
  CHECK(Spliced("#if true {\nint x;\n").diag.has_errors());       // unterminated arm
  CHECK(Spliced("#endif\n").diag.has_errors());                   // no #endif in the language
}

MU_TEST(directives, grouped_import_makes_comptime_visible) {
  Spliced s("use example, std.comptime;\n#assert target_pointer_bits > 0\n");
  CHECK(!s.diag.has_errors());
}

MU_TEST(directives, records_complete_declarations_independent_of_line_breaks) {
  Spliced s("unit test; const int FIRST =\n 5; const int SECOND = FIRST + 1;\n"
            "#assert SECOND == 6\n");
  CHECK(!s.diag.has_errors());
}

MU_TEST(directives, records_constant_in_single_line_selected_arm) {
  Spliced s("#if true { const int SIZE = 4; }\n#assert SIZE == 4\n");
  CHECK(!s.diag.has_errors());
}

MU_TEST(directives, selected_arm_inside_function_keeps_constants_local) {
  Spliced s("int f() {\n#if true {\nconst int LOCAL = 1;\n}\nreturn LOCAL;\n}\n"
            "#if LOCAL == 1 { int leaked; }\n");
  CHECK(s.diag.has_errors());
  CHECK(!s.has("leaked"));
}

MU_TEST(directives, preserves_tokens_following_inline_arm) {
  Spliced s("#if false { int dead; } int live;\n");
  CHECK(!s.diag.has_errors());
  CHECK(s.has("live"));
  CHECK(!s.has("dead"));
}

MU_TEST(directives, shared_line_can_close_nested_arms) {
  Spliced s("#if true {\n#if false {\nint dead;\n} }\nint live;\n");
  CHECK(!s.diag.has_errors());
  CHECK(!s.has("dead"));
  CHECK(s.has("live"));
  CHECK(!s.has("}"));
}

MU_TEST(directives, unary_plus_requires_a_number) {
  CHECK(Spliced("#if +true { int wrong; }\n").diag.has_errors());
  CHECK(!Spliced("#assert +1 == 1\n").diag.has_errors());
}

MU_TEST(directives, ill_typed_assert_has_no_assertion_failure) {
  Spliced s("#assert 7 : \"false alarm\"\n");
  CHECK_EQ(s.diag.error_count(), 1u);
  CHECK(s.diag.diagnostics().front().id == muc::DiagId::DirectiveError);
}

MU_TEST(directives, else_rejects_a_condition) {
  Spliced s("#if false { }\n#else false { int wrong; }\n");
  CHECK(s.diag.has_errors());
}

MU_TEST(directives, unterminated_arm_diagnostic_points_to_its_opening) {
  Spliced s("unit example;\nint ok;\n#if true {\nint unfinished;\n");
  CHECK_EQ(s.diag.error_count(), 1u);
  CHECK_EQ(s.sources.line_column(*s.diag.diagnostics().front().primary).line, 3u);
}

MU_TEST(directives, comptime_enum_members_require_import) {
  CHECK(Spliced("#assert TargetOS.Linux == TargetOS.Linux\n").diag.has_errors());
  CHECK(!Spliced("use std.comptime;\n#assert TargetOS.Linux == TargetOS.Linux\n")
             .diag.has_errors());
}

MU_TEST(directives, rejects_equality_between_different_enum_types) {
  Spliced s("use std.comptime;\n#assert TargetOS.Linux != TargetArch.X86_64\n");
  CHECK(s.diag.has_errors());
}

MU_TEST(directives, signed_division_overflow_is_checked_at_operand_width) {
  CHECK(Spliced("#assert (-2147483647 - 1) / -1 < 0\n").diag.has_errors());
  CHECK(Spliced("#assert (-9223372036854775807L - 1L) % -1L == 0L\n").diag.has_errors());
  CHECK(!Spliced("#assert (-2147483647 - 1) / -1L == 2147483648L\n").diag.has_errors());
}

MU_TEST(directives, negative_floating_point_literal_is_numeric) {
  CHECK(!Spliced("#assert -1.5 < -1.0\n").diag.has_errors());
}

MU_TEST(directives, loads_selected_imports_before_evaluating_the_next_condition) {
  muc::SourceManager sources;
  const auto file = sources.add_file("entry.mu",
      "#if false { use dead; }\n"
      "#if true { public use .pkg.first,\n"
      "               .pkg.second,; }\n"
      "#assert pkg.first.N < pkg.second.N\n");
  muc::DiagnosticSink diag;
  const auto tokens = muc::Lexer(sources, file, diag).tokenize();
  muc::UnitConstMap constants;
  std::vector<std::string> visited;
  const auto load = [&](std::string_view raw_name, std::string_view,
                        muc::Span) -> std::string {
    std::string name(raw_name);
    while (!name.empty() && name.front() == '.') name.erase(name.begin());
    visited.emplace_back(name);
    constants[name]["N"].integer = static_cast<std::int64_t>(visited.size());
    return name;
  };
  (void)muc::splice_directives(tokens, sources, muc::host_target(), muc::BuildConfig{},
                               {}, constants, diag, load);
  CHECK(!diag.has_errors());
  CHECK_EQ(visited.size(), 2u);
  CHECK_EQ(visited[0], std::string("pkg.first"));
  CHECK_EQ(visited[1], std::string("pkg.second"));
}

MU_TEST(directives, records_internal_manifest_constants) {
  Spliced s("internal const int INTERNAL_SIZE = 4;\n"
            "#if INTERNAL_SIZE == 4 {\nint visible;\n}\n");
  CHECK(!s.diag.has_errors());
  CHECK(s.has("visible"));
}

MU_TEST(directives, rejects_excessive_recursive_not_nesting) {
  std::string source = "#if ";
  for (int i = 0; i < 300; ++i) source += "not ";
  source += "true {\nint selected;\n}\n";
  Spliced spliced(std::move(source));
  CHECK(spliced.diag.has_errors());
}

MU_TEST(directives, rejects_excessive_parenthesized_condition_nesting) {
  std::string source = "#if ";
  source.append(300, '(');
  source += "true";
  source.append(300, ')');
  source += " {\nint selected;\n}\n";
  Spliced spliced(std::move(source));
  CHECK(spliced.diag.has_errors());
}

MU_TEST(directives, promotes_small_integer_operands_to_int) {
  Spliced promoted(
      "const byte B = 200;\n"
      "const char C = 100;\n"
      "#if B + C == 300 and not (B < C) { int selected; }\n");
  CHECK(!promoted.diag.has_errors());
  CHECK(promoted.has("selected"));
}

MU_TEST(directives, applies_width_aware_mixed_integer_promotions) {
  Spliced signed_wider("#if -1L < 1u { int selected; }\n");
  CHECK(!signed_wider.diag.has_errors());
  CHECK(signed_wider.has("selected"));

  Spliced unsigned_same_width(
      "#if -1 > 1u and (-1 / 2u) == 2147483647u { int selected; }\n");
  CHECK(!unsigned_same_width.diag.has_errors());
  CHECK(unsigned_same_width.has("selected"));
}

MU_TEST(directives, evaluates_sizeof_and_alignof) {
  Spliced spliced(
      "#if sizeof(int) == 4 and sizeof(long) == 8 {\n"
      "int sized;\n"
      "}\n"
      "#if sizeof(int*) == sizeof(isize) and alignof(long) == 8 {\n"
      "int pointer_and_align;\n"
      "}\n");
  CHECK(!spliced.diag.has_errors());
  CHECK(spliced.has("sized"));
  CHECK(spliced.has("pointer_and_align"));
}

MU_TEST(directives, casts_in_conditions_are_range_checked) {
  Spliced ok("#if sizeof(int) as long == 4 { int cast_ok; }\n");
  CHECK(!ok.diag.has_errors());
  CHECK(ok.has("cast_ok"));

  Spliced bad("#if 300 as byte == 44 { int bad_cast; }\n");
  CHECK(bad.diag.has_errors());
}

MU_TEST(directives, sizeof_uses_the_type_resolver) {
  muc::DirectiveTypeResolver resolver = [](const muc::DirectiveTypeRef& type,
                                           const muc::TokenStream&) {
    if (type.name == "P" && type.ops.empty()) {
      return std::optional<muc::DirectiveTypeLayout>{muc::DirectiveTypeLayout{64, 4}};
    }
    return std::optional<muc::DirectiveTypeLayout>{};
  };
  Spliced spliced(
      "struct P { int x; int y; }\n"
      "#if sizeof(P) == 8 {\n"
      "int sized;\n"
      "}\n",
      muc::host_target(), muc::BuildConfig{}, {}, resolver);
  CHECK(!spliced.diag.has_errors());
  CHECK(spliced.has("sized"));
}

MU_TEST(directives, evaluates_array_sizeof) {
  Spliced spliced(
      "#if sizeof(int[4]) == 16 and alignof(long[2]) == 8 {\n"
      "int fixed;\n"
      "}\n"
      "#if sizeof(int[2][4]) == 32 {\n"
      "int rows;\n"
      "}\n"
      "#if sizeof(int*[2]) == 2 * sizeof(void*) {\n"
      "int pointers;\n"
      "}\n"
      "#if sizeof(int[4]*) == sizeof(void*) and sizeof(int[]) == sizeof(void*) {\n"
      "int handles;\n"
      "}\n");
  CHECK(!spliced.diag.has_errors());
  CHECK(spliced.has("fixed"));
  CHECK(spliced.has("rows"));
  CHECK(spliced.has("pointers"));
  CHECK(spliced.has("handles"));
}

MU_TEST(directives, evaluates_array_extent_expressions) {
  Spliced spliced(
      "const int N = 4;\n"
      "#if sizeof(int[N]) == 16 {\n"
      "int by_const;\n"
      "}\n"
      "#if sizeof(int[sizeof(int)]) == 16 {\n"
      "int by_sizeof;\n"
      "}\n"
      "#if sizeof(int[2 + 2]) == 16 {\n"
      "int by_expr;\n"
      "}\n");
  CHECK(!spliced.diag.has_errors());
  CHECK(spliced.has("by_const"));
  CHECK(spliced.has("by_sizeof"));
  CHECK(spliced.has("by_expr"));
}

MU_TEST(directives, rejects_invalid_array_extents) {
  CHECK(Spliced("#if sizeof(int[0]) == 0 { int x; }\n").diag.has_errors());
  CHECK(Spliced("#if sizeof(int[-1]) == 0 { int x; }\n").diag.has_errors());
  CHECK(Spliced("#if sizeof(int[4294967296]) == 0 { int x; }\n").diag.has_errors());
  CHECK(Spliced("#if sizeof(int[true]) == 0 { int x; }\n").diag.has_errors());
  CHECK(Spliced("#if sizeof(int[2,3]) == 0 { int x; }\n").diag.has_errors());
  CHECK(Spliced("#if sizeof(int[2][]) == 0 { int x; }\n").diag.has_errors());
  CHECK(Spliced("#if sizeof(int[2) == 0 { int x; }\n").diag.has_errors());
}

MU_TEST(directives, parses_generic_type_arguments) {
  muc::DirectiveTypeResolver resolver = [](const muc::DirectiveTypeRef& type,
                                           const muc::TokenStream&) {
    if (type.name == "Box" && type.type_args.size() == 1 &&
        type.type_args[0].name == "int") {
      return std::optional<muc::DirectiveTypeLayout>{muc::DirectiveTypeLayout{32, 4}};
    }
    return std::optional<muc::DirectiveTypeLayout>{};
  };
  Spliced spliced(
      "#if sizeof(Box<int>) == 4 {\n"
      "int box;\n"
      "}\n",
      muc::host_target(), muc::BuildConfig{}, {}, resolver);
  CHECK(!spliced.diag.has_errors());
  CHECK(spliced.has("box"));
}

MU_TEST(directives, splits_nested_generic_closing_angles) {
  muc::DirectiveTypeResolver resolver = [](const muc::DirectiveTypeRef& type,
                                           const muc::TokenStream&) {
    if (type.name == "Box" && type.type_args.size() == 1 &&
        type.type_args[0].name == "Box" && type.type_args[0].type_args.size() == 1) {
      return std::optional<muc::DirectiveTypeLayout>{muc::DirectiveTypeLayout{32, 4}};
    }
    return std::optional<muc::DirectiveTypeLayout>{};
  };
  Spliced spliced(
      "#if sizeof(Box<Box<int>>) == 4 {\n"
      "int nested;\n"
      "}\n",
      muc::host_target(), muc::BuildConfig{}, {}, resolver);
  CHECK(!spliced.diag.has_errors());
  CHECK(spliced.has("nested"));
}

MU_TEST(directives, generic_pointer_short_circuits_the_resolver) {
  int calls = 0;
  muc::DirectiveTypeResolver resolver = [&calls](const muc::DirectiveTypeRef&,
                                                 const muc::TokenStream&) {
    ++calls;
    return std::optional<muc::DirectiveTypeLayout>{};
  };
  Spliced spliced(
      "#if sizeof(Box<int>*) == sizeof(void*) {\n"
      "int pointer;\n"
      "}\n",
      muc::host_target(), muc::BuildConfig{}, {}, resolver);
  CHECK(!spliced.diag.has_errors());
  CHECK(spliced.has("pointer"));
  CHECK(calls == 0);
}

MU_TEST(directives, rejects_generic_value_arguments_and_casts) {
  CHECK(Spliced("#if sizeof(Box<3>) == 0 { int x; }\n").diag.has_errors());
  CHECK(Spliced("#if 1 as Box<int> == 0 { int x; }\n").diag.has_errors());
}

MU_TEST(directives, unit_qualifier_suffix_and_alias_resolve_constants) {
  muc::SourceManager sources;
  const auto file = sources.add_file("entry.mu",
      "use pkg.alpha.util as u;\n"
      "#assert u.LIMIT == 7\n"
      "#assert util.LIMIT == 7\n"
      "#assert alpha.util.LIMIT == 7\n");
  muc::DiagnosticSink diag;
  const auto tokens = muc::Lexer(sources, file, diag).tokenize();
  muc::UnitConstMap constants;
  constants["pkg.alpha.util"]["LIMIT"].integer = 7;
  const auto load = [](std::string_view raw_name, std::string_view,
                       muc::Span) -> std::string {
    (void)raw_name;
    return "pkg.alpha.util";
  };
  (void)muc::splice_directives(tokens, sources, muc::host_target(), muc::BuildConfig{},
                               {}, constants, diag, load);
  CHECK(!diag.has_errors());
}

MU_TEST(directives, unit_qualifier_ambiguity_is_an_error) {
  muc::SourceManager sources;
  const auto file = sources.add_file("entry.mu",
      "use a.x;\n"
      "use b.x;\n"
      "#assert x.N == 1\n");
  muc::DiagnosticSink diag;
  const auto tokens = muc::Lexer(sources, file, diag).tokenize();
  muc::UnitConstMap constants;
  constants["a.x"]["N"].integer = 1;
  constants["b.x"]["N"].integer = 1;
  const auto load = [](std::string_view raw_name, std::string_view,
                       muc::Span) -> std::string {
    std::string name(raw_name);
    if (!name.empty() && name.front() == '.') name.erase(name.begin());
    return name;
  };
  (void)muc::splice_directives(tokens, sources, muc::host_target(), muc::BuildConfig{},
                               {}, constants, diag, load);
  CHECK(diag.has_errors());
}

MU_TEST(directives, bitwise_and_shift_operators_in_conditions) {
  Spliced spliced(
      "#if 1 << 2 == 4 { int shift_left; }\n"
      "#if 16 >> 2 == 4 { int shift_right; }\n"
      "#if 6 & 3 == 2 { int bit_and; }\n"
      "#if 1 | 2 == 3 { int bit_or; }\n"
      "#if 1 ^ 3 == 2 { int bit_xor; }\n"
      "#if ~0 as int == -1 { int bit_not; }\n");
  CHECK(!spliced.diag.has_errors());
  CHECK(spliced.has("shift_left"));
  CHECK(spliced.has("shift_right"));
  CHECK(spliced.has("bit_and"));
  CHECK(spliced.has("bit_or"));
  CHECK(spliced.has("bit_xor"));
  CHECK(spliced.has("bit_not"));

  Spliced out_of_range("#if (1 as long) >> 64 == 0 { int dead; }\n");
  CHECK(out_of_range.diag.has_errors());
  Spliced negative_count("#if 1 << (-1) == 0 { int dead; }\n");
  CHECK(negative_count.diag.has_errors());
}

MU_TEST(directives, enum_members_cast_to_integers) {
  Spliced spliced(
      "enum E { A, B = 5, C }\n"
      "#assert (E.B as int) == 5\n"
      "#assert (B as byte) == 5\n"
      "#assert (E.C as int) == 6\n");
  CHECK(!spliced.diag.has_errors());
  Spliced overflow("enum E { A = 300 }\n#assert (E.A as byte) == 44\n");
  CHECK(overflow.diag.has_errors());
}

MU_TEST(directives, floating_division_by_zero_follows_ieee) {
  Spliced spliced(
      "#if 1.0 / 0.0 > 1.0e308 { int positive_inf; }\n"
      "#if 0.0 / 0.0 == 0.0 { int dead_nan; }\n"
      "#else { int nan_not_equal; }\n");
  CHECK(!spliced.diag.has_errors());
  CHECK(spliced.has("positive_inf"));
  CHECK(!spliced.has("dead_nan"));
  CHECK(spliced.has("nan_not_equal"));

  Spliced integer_divide("#if 1 / 0 == 0 { int dead; }\n");
  CHECK(integer_divide.diag.has_errors());
}

MU_TEST(directives, assert_without_condition_reports_on_the_assert_line) {
  Spliced spliced("unit example;\n#assert\nint main() { return 0; }\n");
  CHECK(spliced.diag.has_errors());
  CHECK_EQ(spliced.sources.line_column(*spliced.diag.diagnostics().front().primary).line, 2u);
}
