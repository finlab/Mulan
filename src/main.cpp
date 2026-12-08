// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the muc command line, exit codes, and wiring of config/diag into user-visible output
// not:       compiler passes; the driver grows here as the pipeline lands
// pass:      driver
// concept:   driver

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

#include "base/string_interner.hpp"
#include "codegen/llvm_codegen.hpp"
#include "config/target_info.hpp"
#include "config/version.hpp"
#include "diag/diagnostic.hpp"
#include "diag/diagnostic_sink.hpp"
#include "hir/directive_layout.hpp"
#include "hir/hir_builder.hpp"
#include "load/unit_loader.hpp"
#include "hir/hir_printer.hpp"
#include "hir/hir_verify.hpp"
#include "mir/mir_lower.hpp"
#include "mir/mir_printer.hpp"
#include "mir/mir_verify.hpp"
#include "source/directive.hpp"
#include "source/source_manager.hpp"
#include "syntax/ast/ast.hpp"
#include "syntax/lex/lexer.hpp"
#include "syntax/parse/parser.hpp"
#include "types/type_table.hpp"

namespace {

using muc::Result;
using muc::TargetErrorInfo;
using muc::TargetInfo;

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;

constexpr char kUsage[] =
    "Usage: muc <command>\n"
    "\n"
    "Commands:\n"
    "  --version              print the compiler version and build number\n"
    "  --list-targets         print every supported target triple\n"
    "  --dump-target [TRIPLE] print the resolved target facts (host when TRIPLE is absent)\n"
    "  --target SPEC          select <os>[-<arch>[-<abi>]]; build is native-only\n"
    "  --dump-tokens FILE     print the token stream of FILE\n"
    "  --check FILE           lex, parse, and lower FILE to HIR; report diagnostics\n"
    "  --dump-hir FILE        print the HIR of FILE\n"
    "  --verify-hir FILE      lower FILE to HIR and verify it\n"
    "  --dump-mir FILE        print the MIR of FILE\n"
    "  --verify-mir FILE      lower FILE to MIR and verify it\n"
    "  --dump-llvm FILE       print the LLVM IR of FILE\n"
    "  --list-tests FILE      list public test_* functions of FILE\n"
    "  --dump-config          print target/build constants and user defines\n"
    "  --define NAME[=VALUE]  set a user define (repeatable)\n"
    "  -I DIR                 add a search root for use units (repeatable)\n"
    "  --max-nesting=N        set the parser/HIR nesting limit (1..512, default 256)\n"
    "  --release|--debug      select the build profile (default debug)\n"
    "  -O0|-O1|-O2|-O3        override the profile optimization level (codegen only;\n"
    "                         does not change is_debug_build, debug_assertions, or checks)\n"
    "  --bounds=on|off        enable/disable bounds checks (off is an unsafe/UB opt-out)\n"
    "  --null=on|off          enable/disable null checks (off is an unsafe/UB opt-out)\n"
    "  --overflow=on|off      enable/disable signed overflow/shift checks\n"
    "  -g                     request debug info without changing is_debug_build\n"
    "  --single-thread        set is_single_threaded for the whole program\n"
    "  build FILE [-o OUT] [--run] [--cc C]\n"
    "                         compile and link FILE into an executable\n"
    "                         (--release: wrap signed overflow / mask shifts)\n"
    "  test [DIR] [-j N] [--filter S] [--cc C]\n"
    "                         run every test_*.mu program, or each public test_* function it declares\n"
    "  --help                 print this help\n";

int report_target_error(muc::DiagnosticSink& diag, const TargetErrorInfo& error) {
  muc::DiagId id = muc::DiagId::InvalidTarget;
  switch (error.kind) {
    case muc::TargetError::MalformedTriple:
    case muc::TargetError::UnknownArch:
    case muc::TargetError::UnknownOs:
    case muc::TargetError::UnknownAbi: id = muc::DiagId::InvalidTarget; break;
    case muc::TargetError::UnsupportedCombination: id = muc::DiagId::UnsupportedTarget; break;
  }
  diag.report(muc::make_diagnostic(id, error.message));
  return kExitFailure;
}

std::string escape_for_dump(std::string_view text) {
  std::string out;
  for (char ch : text) {
    switch (ch) {
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      case '\\': out += "\\\\"; break;
      default:
        if (static_cast<unsigned char>(ch) < 0x20) {
          static constexpr char kHex[] = "0123456789abcdef";
          out += "\\x";
          out += kHex[static_cast<unsigned char>(ch) >> 4];
          out += kHex[static_cast<unsigned char>(ch) & 0xF];
        } else {
          out.push_back(ch);
        }
        break;
    }
  }
  return out;
}

bool load_source(const char* path, muc::SourceManager& sources, muc::DiagnosticSink& diag,
                 muc::FileId& file) {
  auto loaded = sources.load_file(path);
  if (loaded) {
    file = loaded.value();
    return true;
  }
  const muc::DiagId id = loaded.error().kind == muc::LoadErrorKind::NotFound
                             ? muc::DiagId::SourceNotFound
                             : muc::DiagId::SourceIo;
  diag.report(muc::make_diagnostic(id, loaded.error().message));
  std::cerr << diag.render_text(sources);
  return false;
}

int dump_tokens(const char* path) {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::FileId file;
  if (!load_source(path, sources, diag, file)) return kExitFailure;

  muc::Lexer lexer(sources, file, diag);
  muc::TokenStream tokens = lexer.tokenize();
  for (const muc::Token& token : tokens.tokens) {
    const muc::LineColumn position = sources.line_column(token.span);
    std::cout << position.line << ':' << position.column << '\t'
              << muc::token_kind_name(token.kind) << '\t'
              << escape_for_dump(sources.text(token.span)) << '\n';
  }
  if (diag.has_errors()) {
    std::cerr << diag.render_text(sources);
    return kExitFailure;
  }
  return kExitOk;
}

// One front-end run: every command that needs more than tokens shares this pipeline.
// Library search roots collected from `-I`; the default `libs` root is always appended.
std::vector<std::filesystem::path> g_include_roots;
// Explicit --target (S18.5.R11); absent means the host target.
std::optional<muc::TargetInfo> g_target;
// Build profile shared by every command that accepts the build options (S18.5.R11).
muc::BuildConfig g_build_config;
bool g_debug_info_requested = false;
bool g_single_thread = false;
// Explicit check-policy overrides; applied after the profile so they are order-independent.
std::optional<bool> g_bounds_override;
std::optional<bool> g_null_override;
std::optional<bool> g_overflow_override;
// Explicit optimization-level override; applied after the profile so argument order is irrelevant.
std::optional<muc::OptLevel> g_opt_override;
// Parser/HIR recursion cap; the CLI option may lower or raise it (bounded by kMaxNestingLimit).
std::uint32_t g_max_nesting = 256;
constexpr std::uint32_t kMaxNestingLimit = 512;

muc::BuildConfig selected_build_config() {
  muc::BuildConfig build = g_build_config;
  build.single_thread = g_single_thread;
  if (g_debug_info_requested) build.debug_info = true;
  if (g_bounds_override.has_value()) build.checks.bounds = *g_bounds_override;
  if (g_null_override.has_value()) build.checks.null = *g_null_override;
  if (g_overflow_override.has_value()) build.checks.overflow = *g_overflow_override;
  if (g_opt_override.has_value()) build.opt = *g_opt_override;
  return build;
}

struct FrontEnd {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::StringInterner interner;
  muc::TargetInfo target;
  muc::TypeTable types;
  muc::BuildConfig build = selected_build_config();
  std::map<std::string, std::string> defines;
  std::uint32_t max_nesting = 256;
  std::vector<muc::UnitSource> units;
  std::size_t entry_index = 0;
  std::size_t entry_tokens = 0;
  muc::hir::HirUnit hir_unit;
  muc::mir::MirUnit mir_unit;

  FrontEnd()
      : target(g_target.has_value() ? *g_target : muc::host_target()), types(target) {}

  [[nodiscard]] std::size_t token_count() const { return entry_tokens; }

  bool run(const char* path) {
    max_nesting = g_max_nesting;
    std::vector<std::filesystem::path> roots = g_include_roots;
    roots.emplace_back("libs");
#ifdef MUC_SOURCE_LIBS
    // The prelude (`std.string`) must resolve even when the compiler runs outside the
    // source tree, for example from the build directory under CTest.
    roots.emplace_back(MUC_SOURCE_LIBS);
#endif
    // Keep one resolver for the whole run so repeated queries at the same prefix reuse the
    // parsed snapshot.
    muc::DirectiveLayoutResolver directive_layout(sources, interner, target, max_nesting);
    const auto type_resolver =
        [&directive_layout](const muc::DirectiveTypeRef& type,
                            const muc::TokenStream& prefix,
                            const std::vector<std::string>& imported_types,
                            const muc::DirectiveImportedUnits& units)
        -> std::optional<muc::DirectiveTypeLayout> {
      return directive_layout.resolve(type, prefix, imported_types, units);
    };
    muc::LoadedUnits loaded = muc::load_units(path, sources, interner, target, build, defines,
                                              diag, roots, max_nesting, type_resolver);
    entry_tokens = loaded.entry_token_count;
    entry_index = loaded.entry_index;
    units = std::move(loaded.units);
    if (!loaded.ok) {
      if (!diag.diagnostics().empty()) std::cerr << diag.render_text(sources);
      return false;
    }

    std::vector<const muc::ast::Program*> programs;
    std::vector<std::vector<std::size_t>> uses;
    programs.reserve(units.size());
    uses.reserve(units.size());
    for (const muc::UnitSource& unit : units) {
      programs.push_back(&unit.program);
      uses.push_back(unit.used_units);
    }

    // The implicit prelude is compiled on demand: a program pays only for the `std.string`
    // bodies it reaches. Compiling the prelude itself keeps every body eager.
    std::optional<std::uint32_t> lazy_bodies_unit;
    if (loaded.prelude_index.has_value() && *loaded.prelude_index != loaded.entry_index) {
      lazy_bodies_unit = static_cast<std::uint32_t>(*loaded.prelude_index);
    }

    muc::HirBuilder builder(programs, uses, sources, interner, types, diag,
                            build.single_thread, max_nesting, lazy_bodies_unit);
    builder.set_comptime_environment(target, build, defines);
    hir_unit = builder.build();
    if (report_user_errors()) return false;
    if (const auto error = muc::verify_hir(hir_unit, types)) {
      return report_internal("HIR verifier", *error);
    }

    mir_unit = muc::MirLowering(hir_unit, types, interner, build.checks.overflow,
                                build.checks.bounds, build.checks.null,
                                build.debug_assertions)
                   .lower();
    std::unordered_set<std::uint32_t> dtor_types;
    dtor_types.reserve(hir_unit.destructors.size());
    for (const auto& [type, destructor] : hir_unit.destructors) {
      (void)destructor;
      dtor_types.insert(type);
    }
    if (const auto error = muc::verify_mir(mir_unit, types, &dtor_types,
                                           {build.checks.bounds, build.checks.null})) {
      if (std::getenv("MUC_DUMP_ON_FAIL") != nullptr) {
        std::cerr << muc::print_mir(mir_unit, types, interner);
      }
      return report_internal("MIR verifier", *error);
    }
    return true;
  }

  bool report_user_errors() {
    if (diag.diagnostics().empty()) return false;
    std::cerr << diag.render_text(sources);
    return diag.has_errors();
  }

  static bool report_internal(const char* phase, const std::string& message) {
    std::cerr << "muc: internal error: " << phase << ": " << message << '\n';
    return false;
  }
};

enum class OutputMode { Check, DumpHir, VerifyHir, DumpMir, VerifyMir, DumpLlvm, ListTests };

int run_front_end(const char* path, OutputMode mode,
                  const std::map<std::string, std::string>& defines) {
  FrontEnd front_end;
  front_end.defines = defines;
  if (!front_end.run(path)) return kExitFailure;

  switch (mode) {
    case OutputMode::DumpHir:
      std::cout << muc::print_hir(front_end.hir_unit, front_end.types, front_end.interner);
      return kExitOk;
    case OutputMode::VerifyHir:
      std::cout << "ok: HIR verified (" << front_end.hir_unit.function_count() << " functions)\n";
      return kExitOk;
    case OutputMode::DumpMir:
      std::cout << muc::print_mir(front_end.mir_unit, front_end.types, front_end.interner);
      return kExitOk;
    case OutputMode::VerifyMir:
      std::cout << "ok: MIR verified (" << front_end.mir_unit.functions.size() << " functions)\n";
      return kExitOk;
    case OutputMode::ListTests: {
      const muc::UnitSource& entry = front_end.units[front_end.entry_index];
      const muc::ast::Program& program = entry.program;
      for (const muc::ast::FuncDecl* function : program.functions) {
        if (function == nullptr || function->is_unsafe || !function->params.empty()) {
          continue;
        }
        const std::string_view name = front_end.interner.view(function->name);
        if (!name.starts_with("test_")) continue;
        const bool visible =
            function->visibility == muc::ast::Visibility::Public ||
            (function->visibility == muc::ast::Visibility::None &&
             program.unit_visibility == muc::ast::Visibility::Public);
        if (!visible) continue;
        const char* kind = nullptr;
        if (function->return_type == nullptr) {
          kind = "void";
        } else if (function->return_type->kind == muc::ast::NodeKind::NamedType) {
          const auto& named = static_cast<const muc::ast::NamedType&>(*function->return_type);
          const std::string_view type = front_end.interner.view(named.name);
          if (type == "void") kind = "void";
          if (type == "int") kind = "int";
        }
        if (kind == nullptr) {
          std::cerr << "muc: test function '" << name
                    << "' must return void or int\n";
          return kExitFailure;
        }
        std::cout << entry.unit_name << '\t' << name << '\t' << kind << '\n';
      }
      return kExitOk;
    }
    case OutputMode::DumpLlvm: {
      const muc::CodegenResult result = muc::codegen_llvm(
          front_end.mir_unit, front_end.types, front_end.target, front_end.interner,
          front_end.sources, {}, front_end.build.opt, front_end.build.debug_info);
      if (!result.ok) {
        std::cerr << "muc: internal error: codegen: " << result.error << '\n';
        return kExitFailure;
      }
      std::cout << result.ir;
      return kExitOk;
    }
    case OutputMode::Check: break;
  }

  std::cout << "ok: " << path << " (" << front_end.token_count() << " tokens, "
            << front_end.hir_unit.function_count() << " functions)\n";
  return kExitOk;
}

std::string shell_quote(std::string_view text) {
#ifdef _WIN32
  // cmd.exe quoting is handled by run_command's outer layer on Windows.
  return "\"" + std::string(text) + "\"";
#else
  // POSIX double quotes still expand $(...), backticks, and selected backslashes.
  // Single-quote each argument and encode an embedded apostrophe as '\''.
  std::string quoted = "'";
  for (char ch : text) {
    if (ch == '\'') {
      quoted += "'\\''";
    } else {
      quoted += ch;
    }
  }
  quoted += "'";
  return quoted;
#endif
}

// cmd.exe strips the outer quotes of `cmd /c "<first token>" ...`, so a command whose first
// token is quoted needs one more layer. POSIX sh is fine with the command as built.
int run_command(const std::string& command) {
#ifdef _WIN32
  return std::system(("\"" + command + "\"").c_str());
#else
  return std::system(command.c_str());
#endif
}

std::string host_linker() {
  if (const char* configured = std::getenv("MUC_CC"); configured != nullptr && *configured != '\0') {
    return configured;
  }
  return "gcc";
}

// cl/clang-cl link against the MSVC CRT; every other Windows driver is MinGW-style
// (windows-gnu object environment, ___chkstk_ms instead of __chkstk).
bool uses_msvc_linker(const std::string& cc) {
  std::string stem = std::filesystem::path(cc).stem().string();
  std::transform(stem.begin(), stem.end(), stem.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return stem == "cl" || stem == "clang-cl";
}

std::string default_output() {
#ifdef _WIN32
  return "a.exe";
#else
  return "a.out";
#endif
}

int build_file(const char* path, const std::string& output, const std::string& cc, bool run,
               const std::map<std::string, std::string>& defines) {
  FrontEnd front_end;
  front_end.defines = defines;
  // 0.1 builds are native-only: check/dump may target any supported triple, but the
  // object is linked by the host C toolchain.
  const muc::TargetInfo host = muc::host_target();
  if (front_end.target.os != host.os || front_end.target.arch != host.arch) {
    std::cerr << "muc: native builds only: --target " << front_end.target.triple
              << " does not match host " << host.triple << '\n';
    return kExitFailure;
  }
  if (!front_end.run(path)) return kExitFailure;

  const std::string object_path = output + ".o";
  const bool mingw_windows =
      front_end.target.os == muc::Os::Windows && !uses_msvc_linker(cc);
  const muc::CodegenResult result = muc::codegen_llvm(
      front_end.mir_unit, front_end.types, front_end.target, front_end.interner,
      front_end.sources, object_path, front_end.build.opt, front_end.build.debug_info,
      mingw_windows);
  if (!result.ok) {
    std::cerr << "muc: internal error: codegen: " << result.error << '\n';
    return kExitFailure;
  }

  std::string link_command =
      shell_quote(cc) + " " + shell_quote(object_path) + " -o " + shell_quote(output);
  // Mach-O linkers keep DWARF only when the driver is asked for debug info; the
  // flag is harmless for ELF/COFF and cl rejects it, so skip cl.
  if (front_end.build.debug_info && !uses_msvc_linker(cc)) link_command += " -g";
  if (front_end.target.os == muc::Os::Linux) link_command += " -lm";
  if (run_command(link_command) != 0) {
    std::cerr << "muc: linking failed: " << link_command << '\n';
    return kExitFailure;
  }
  if (front_end.target.os == muc::Os::MacOS && front_end.build.debug_info &&
      !uses_msvc_linker(cc)) {
    // Mach-O keeps DWARF in the object files; dsymutil must run before they are
    // removed to produce the .dSYM bundle debuggers consume.
    const std::string dsym = output + ".dSYM";
    const std::string dsym_command =
        "dsymutil " + shell_quote(output) + " -o " + shell_quote(dsym);
    if (run_command(dsym_command) != 0) {
      std::cerr << "muc: dsymutil failed: " << dsym_command << '\n';
      return kExitFailure;
    }
  }
  std::error_code ignored;
  std::filesystem::remove(object_path, ignored);

  std::cout << "ok: " << output << '\n';
  if (!run) return kExitOk;
  std::cout.flush();
  std::filesystem::path executable(output);
  if (!executable.has_parent_path()) executable = std::filesystem::path(".") / executable;
  const int status = run_command(shell_quote(executable.string()));
#ifdef _WIN32
  // UCRT abort() fast-fails with 0xC0000409 while msvcrt exits 3. `--run` is a
  // test convenience; normalize abnormal termination to the msvcrt abort code.
  return status < 0 ? 3 : status;
#else
  if (status == -1) return kExitFailure;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
  return kExitFailure;
#endif
}

int run_build(const std::vector<std::string>& args,
              const std::map<std::string, std::string>& defines) {
  std::string path;
  std::string output;
  std::string cc;
  bool run = false;
  for (std::size_t i = 2; i < args.size(); ++i) {
    const std::string_view argument = args[i];
    if (argument == "-o" || argument == "--cc") {
      if (i + 1 >= args.size()) {
        std::cerr << "muc: " << argument << " requires a value\n";
        return kExitUsage;
      }
      if (argument == "-o") {
        output = args[++i];
      } else {
        cc = args[++i];
      }
    } else if (argument == "--run") {
      run = true;
    } else if (!argument.empty() && argument.front() == '-') {
      std::cerr << "muc: unknown build option '" << argument << "'\n";
      return kExitUsage;
    } else if (path.empty()) {
      path = args[i];
    } else {
      std::cerr << "muc: build accepts one source file\n";
      return kExitUsage;
    }
  }
  if (path.empty()) {
    std::cerr << "muc: build requires a source file\n" << kUsage;
    return kExitUsage;
  }
  if (output.empty()) output = default_output();
  if (cc.empty()) cc = host_linker();
  return build_file(path.c_str(), output, cc, run, defines);
}

bool valid_define_name(std::string_view name) {
  if (name.empty()) return false;
  const auto first = static_cast<unsigned char>(name[0]);
  if (!(first == '_' || (first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z'))) {
    return false;
  }
  for (char ch : name.substr(1)) {
    const auto byte = static_cast<unsigned char>(ch);
    if (!(byte == '_' || byte == '.' || byte == '-' || (byte >= 'a' && byte <= 'z') ||
          (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9'))) {
      return false;
    }
  }
  return true;
}

bool parse_nesting_limit(std::string_view text, std::uint32_t& out) {
  if (text.empty()) return false;
  std::uint32_t value = 0;
  for (char ch : text) {
    if (ch < '0' || ch > '9') return false;
    const std::uint32_t digit = static_cast<std::uint32_t>(ch - '0');
    if (value > (kMaxNestingLimit - digit) / 10) return false;
    value = value * 10 + digit;
  }
  if (value == 0 || value > kMaxNestingLimit) return false;
  out = value;
  return true;
}

bool reserved_define_name(std::string_view name) {
  static constexpr std::string_view kReserved[] = {
      "target_os", "target_arch", "target_abi",   "target_pointer_bits",
      "target_endianness", "is_debug_build", "is_single_threaded"};
  for (std::string_view reserved : kReserved) {
    if (name == reserved) return true;
  }
  return false;
}

int dump_config(const std::map<std::string, std::string>& defines) {
  const TargetInfo target = g_target.has_value() ? *g_target : muc::host_target();
  const muc::BuildConfig build = selected_build_config();
  std::cout << "target_os = TargetOS." << muc::target_os_member(target.os) << '\n'
            << "target_arch = TargetArch." << muc::target_arch_member(target.arch) << '\n'
            << "target_abi = TargetABI." << muc::target_abi_member(target.abi) << '\n'
            << "target_pointer_bits = " << target.pointer_bits << '\n'
            << "target_endianness = Endianness." << muc::endianness_member(target.endianness)
            << '\n'
            << "is_debug_build = " << (build.mode == muc::BuildMode::Debug ? "true" : "false")
            << '\n'
            << "is_single_threaded = " << (build.single_thread ? "true" : "false") << '\n'
            << "checks.bounds = " << (build.checks.bounds ? "on" : "off") << '\n'
            << "checks.null = " << (build.checks.null ? "on" : "off") << '\n'
            << "checks.overflow = " << (build.checks.overflow ? "on" : "off") << '\n';
  for (const auto& [name, value] : defines) {
    std::cout << "define." << name << " = \"" << escape_for_dump(value) << "\"\n";
  }
  return kExitOk;
}

std::string resolve_program(std::string_view argv0) {
  std::error_code ec;
  const std::filesystem::path given{std::string(argv0)};
  if (given.has_parent_path() || std::filesystem::exists(given, ec)) {
    const auto absolute = std::filesystem::absolute(given, ec);
    return ec ? given.string() : absolute.string();
  }
  if (const char* path = std::getenv("PATH"); path != nullptr) {
#ifdef _WIN32
    constexpr char kSeparator = ';';
    const std::vector<std::string> suffixes{"", ".exe"};
#else
    constexpr char kSeparator = ':';
    const std::vector<std::string> suffixes{""};
#endif
    std::string_view entries(path);
    while (!entries.empty()) {
      const std::size_t separator = entries.find(kSeparator);
      const std::string directory(entries.substr(0, separator));
      if (!directory.empty()) {
        for (const std::string& suffix : suffixes) {
          std::filesystem::path candidate(directory);
          candidate /= std::string(argv0) + suffix;
          if (std::filesystem::is_regular_file(candidate, ec)) {
            return std::filesystem::absolute(candidate, ec).string();
          }
        }
      }
      if (separator == std::string_view::npos) break;
      entries.remove_prefix(separator + 1);
    }
  }
  return std::string(argv0);
}

int child_exit_code(int status) {
#ifdef _WIN32
  return status;
#else
  if (status == -1) return -1;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
  return -1;
#endif
}

std::string read_test_log(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) return {};
  const std::string text((std::istreambuf_iterator<char>(stream)),
                         std::istreambuf_iterator<char>());
  // Drop the driver's own "ok: <output>" status line; diagnostics and program
  // output are kept for the failure report.
  std::string filtered;
  std::size_t begin = 0;
  while (begin < text.size()) {
    const std::size_t end = text.find('\n', begin);
    const std::size_t length = (end == std::string::npos ? text.size() : end) - begin;
    const std::string_view line(text.data() + begin, length);
    if (!line.starts_with("ok: ")) {
      filtered.append(line);
      if (end != std::string::npos) filtered += '\n';
    }
    if (end == std::string::npos) break;
    begin = end + 1;
  }
  return filtered;
}

struct TestFile {
  std::filesystem::path path;
  std::string display;
};

std::vector<TestFile> discover_tests(const std::filesystem::path& root,
                                     const std::string& filter) {
  std::vector<TestFile> tests;
  std::error_code ec;
  std::filesystem::recursive_directory_iterator iterator(
      root, std::filesystem::directory_options::skip_permission_denied, ec);
  const std::filesystem::recursive_directory_iterator end;
  for (; iterator != end; iterator.increment(ec)) {
    if (ec) {
      ec.clear();
      continue;
    }
    const std::filesystem::directory_entry entry = *iterator;
    const std::string name = entry.path().filename().string();
    if (entry.is_directory(ec)) {
      if (name == "build" || name == ".git" || name == "node_modules") {
        iterator.disable_recursion_pending();
      }
      continue;
    }
    if (!entry.is_regular_file(ec)) continue;
    if (!name.starts_with("test_") || entry.path().extension() != ".mu") continue;
    std::error_code relative_ec;
    const auto relative = std::filesystem::relative(
        entry.path(), std::filesystem::current_path(), relative_ec);
    const std::string display =
        relative_ec || relative.empty() ? entry.path().string() : relative.string();
    if (!filter.empty() && display.find(filter) == std::string::npos) continue;
    tests.push_back({entry.path(), display});
  }
  std::sort(tests.begin(), tests.end(), [](const TestFile& lhs, const TestFile& rhs) {
    return lhs.display < rhs.display;
  });
  return tests;
}

bool parse_jobs(std::string_view text, unsigned& jobs) {
  if (text.empty()) return false;
  unsigned value = 0;
  for (char ch : text) {
    if (ch < '0' || ch > '9') return false;
    value = value * 10 + static_cast<unsigned>(ch - '0');
    if (value > 64) return false;
  }
  if (value == 0) return false;
  jobs = value;
  return true;
}

int run_tests(const std::vector<std::string>& args,
              const std::map<std::string, std::string>& defines) {
  std::filesystem::path root = "tests";
  std::string filter;
  std::string cc;
  unsigned jobs = std::max(1u, std::thread::hardware_concurrency());
  for (std::size_t i = 2; i < args.size(); ++i) {
    const std::string& argument = args[i];
    if (argument == "-j" || argument == "--jobs") {
      if (i + 1 >= args.size() || !parse_jobs(args[i + 1], jobs)) {
        std::cerr << "muc: " << argument << " requires an integer in 1..64\n";
        return kExitUsage;
      }
      ++i;
      continue;
    }
    if (argument.rfind("--jobs=", 0) == 0) {
      if (!parse_jobs(std::string_view(argument).substr(7), jobs)) {
        std::cerr << "muc: --jobs requires an integer in 1..64\n";
        return kExitUsage;
      }
      continue;
    }
    if (argument.rfind("-j", 0) == 0 && argument.size() > 2) {
      if (!parse_jobs(std::string_view(argument).substr(2), jobs)) {
        std::cerr << "muc: -j requires an integer in 1..64\n";
        return kExitUsage;
      }
      continue;
    }
    if (argument == "--filter") {
      if (i + 1 >= args.size()) {
        std::cerr << "muc: --filter requires a substring\n";
        return kExitUsage;
      }
      filter = args[++i];
      continue;
    }
    if (argument.rfind("--filter=", 0) == 0) {
      filter = argument.substr(9);
      continue;
    }
    if (argument == "--cc") {
      if (i + 1 >= args.size()) {
        std::cerr << "muc: --cc requires a compiler command\n";
        return kExitUsage;
      }
      cc = args[++i];
      continue;
    }
    if (argument.rfind("--cc=", 0) == 0) {
      cc = argument.substr(5);
      continue;
    }
    if (!argument.empty() && argument[0] == '-') {
      std::cerr << "muc: unknown test option '" << argument << "'\n";
      return kExitUsage;
    }
    root = argument;
  }

  std::error_code ec;
  if (!std::filesystem::is_directory(root, ec)) {
    std::cerr << "muc: test directory '" << root.string() << "' does not exist\n";
    return kExitFailure;
  }
  const std::vector<TestFile> tests = discover_tests(root, filter);
  if (tests.empty()) {
    std::cerr << "muc: no test_*.mu files found under '" << root.string() << "'\n";
    return kExitFailure;
  }

  std::string flags;
  if (g_build_config.mode == muc::BuildMode::Release) flags += " --release";
  if (g_opt_override.has_value()) {
    flags += std::string(" -O") +
             static_cast<char>('0' + static_cast<int>(*g_opt_override));
  }
  if (g_single_thread) flags += " --single-thread";
  if (g_debug_info_requested) flags += " -g";
  if (g_bounds_override.has_value()) {
    flags += std::string(" --bounds=") + (*g_bounds_override ? "on" : "off");
  }
  if (g_null_override.has_value()) {
    flags += std::string(" --null=") + (*g_null_override ? "on" : "off");
  }
  if (g_overflow_override.has_value()) {
    flags += std::string(" --overflow=") + (*g_overflow_override ? "on" : "off");
  }
  if (g_max_nesting != 256) flags += " --max-nesting=" + std::to_string(g_max_nesting);
  for (const auto& [name, value] : defines) {
    flags += " --define " + shell_quote(name + "=" + value);
  }
  for (const std::filesystem::path& include : g_include_roots) {
    flags += " -I " + shell_quote(include.string());
  }

  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const std::filesystem::path temp =
      std::filesystem::temp_directory_path(ec) / ("muc-test-" + std::to_string(stamp));
  std::filesystem::create_directories(temp, ec);
  if (ec) {
    std::cerr << "muc: cannot create the test output directory: " << ec.message() << '\n';
    return kExitFailure;
  }

  const std::string self = resolve_program(args[0]);
#ifdef _WIN32
  constexpr const char* kExecutableSuffix = ".exe";
#else
  constexpr const char* kExecutableSuffix = "";
#endif

  struct TestJob {
    std::string display;
    std::filesystem::path entry;
    std::string unit;
    std::string test_name;
    std::string return_kind;
    bool program = false;
  };
  std::vector<TestJob> test_jobs;
  for (const TestFile& test : tests) {
    const std::filesystem::path list_log =
        temp / ("list" + std::to_string(test_jobs.size()) + ".log");
    const std::string list_command = shell_quote(self) + " --list-tests " +
                                     shell_quote(test.path.string()) + " > " +
                                     shell_quote(list_log.string()) + " 2>&1";
    const int list_status = child_exit_code(run_command(list_command));
    const std::string listed = list_status == 0 ? read_test_log(list_log) : std::string();
    std::size_t begin = 0;
    bool found = false;
    while (begin < listed.size()) {
      const std::size_t end = listed.find('\n', begin);
      std::string line = listed.substr(
          begin, (end == std::string::npos ? listed.size() : end) - begin);
      begin = end == std::string::npos ? listed.size() : end + 1;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (line.empty()) continue;
      const std::size_t first = line.find('\t');
      const std::size_t second =
          first == std::string::npos ? std::string::npos : line.find('\t', first + 1);
      if (first == std::string::npos || second == std::string::npos) continue;
      TestJob job;
      job.entry = test.path;
      job.unit = line.substr(0, first);
      job.test_name = line.substr(first + 1, second - first - 1);
      job.return_kind = line.substr(second + 1);
      job.display = test.display + ":" + job.test_name;
      if (!filter.empty() && job.display.find(filter) == std::string::npos) continue;
      test_jobs.push_back(std::move(job));
      found = true;
    }
    if (!found) {
      if (!filter.empty() && test.display.find(filter) == std::string::npos) continue;
      TestJob job;
      job.entry = test.path;
      job.display = test.display;
      job.program = true;
      test_jobs.push_back(std::move(job));
    }
  }
  if (test_jobs.empty()) {
    std::cerr << "muc: no tests matched under '" << root.string() << "'\n";
    return kExitFailure;
  }

  struct Outcome {
    std::string display;
    int code = -1;
    std::string log;
  };
  std::vector<Outcome> outcomes(test_jobs.size());
  std::atomic<std::size_t> next{0};
  const auto worker = [&]() {
    for (;;) {
      const std::size_t index = next.fetch_add(1);
      if (index >= test_jobs.size()) return;
      const TestJob& job = test_jobs[index];
      const std::string stem = "case" + std::to_string(index);
      const std::filesystem::path output = temp / (stem + kExecutableSuffix);
      const std::filesystem::path log = temp / (stem + ".log");
      std::string command;
      if (job.program) {
        command = shell_quote(self) + " build " +
                  shell_quote(job.entry.string()) + " -o " +
                  shell_quote(output.string()) + " --run" + flags;
      } else {
        const std::filesystem::path harness = temp / (stem + ".mu");
        {
          std::ofstream stream(harness, std::ios::binary);
          stream << "unit " << stem << ";\nuse " << job.unit << ";\n\nint main() {\n";
          if (job.return_kind == "int") {
            stream << "    if " << job.unit << "." << job.test_name
                   << "() != 0 { return 1; }\n";
          } else {
            stream << "    " << job.unit << "." << job.test_name << "();\n";
          }
          stream << "    return 0;\n}\n";
        }
        command = shell_quote(self) + " build " + shell_quote(harness.string()) +
                  " -o " + shell_quote(output.string()) + " --run" + flags +
                  " -I " + shell_quote(root.string()) + " -I " +
                  shell_quote(job.entry.parent_path().string());
      }
      if (!cc.empty()) command += " --cc " + shell_quote(cc);
      command += " > " + shell_quote(log.string()) + " 2>&1";
      const int status = child_exit_code(run_command(command));
      outcomes[index] = {job.display, status, read_test_log(log)};
    }
  };

  std::vector<std::thread> workers;
  const unsigned worker_count =
      std::min<unsigned>(jobs, static_cast<unsigned>(test_jobs.size()));
  workers.reserve(worker_count);
  for (unsigned i = 0; i < worker_count; ++i) workers.emplace_back(worker);
  for (std::thread& thread : workers) thread.join();

  std::size_t passed = 0;
  for (const Outcome& outcome : outcomes) {
    if (outcome.code == 0) {
      ++passed;
      std::cout << "ok: " << outcome.display << '\n';
      continue;
    }
    std::cout << "FAIL: " << outcome.display << " (exit " << outcome.code << ")\n";
    if (!outcome.log.empty()) {
      std::cout << outcome.log;
      if (outcome.log.back() != '\n') std::cout << '\n';
    }
  }
  std::cout << passed << " passed, " << outcomes.size() - passed << " failed, "
            << outcomes.size() << " total\n";
  std::filesystem::remove_all(temp, ec);
  return passed == outcomes.size() ? kExitOk : kExitFailure;
}

int run(int argc, char** argv) {
  std::map<std::string, std::string> defines;
  std::vector<std::string> args;
  args.push_back(argc > 0 ? argv[0] : "muc");
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument = argv[i];
    if (argument == "-I") {
      if (i + 1 >= argc) {
        std::cerr << "muc: -I requires a directory" << '\n';
        return kExitUsage;
      }
      g_include_roots.emplace_back(argv[++i]);
      continue;
    }
    if (argument.size() > 2 && argument.substr(0, 2) == "-I") {
      g_include_roots.emplace_back(std::string(argument.substr(2)));
      continue;
    }
    if (argument == "--define") {
      if (i + 1 >= argc) {
        std::cerr << "muc: --define requires NAME[=VALUE]\n";
        return kExitUsage;
      }
      const std::string spec = argv[++i];
      std::string name = spec;
      std::string value = "1";
      if (const auto equals = spec.find('='); equals != std::string::npos) {
        name = spec.substr(0, equals);
        value = spec.substr(equals + 1);
      }
      if (!valid_define_name(name)) {
        std::cerr << "muc: invalid define name '" << name << "'\n";
        return kExitUsage;
      }
      if (reserved_define_name(name)) {
        std::cerr << "muc: cannot redefine reserved constant '" << name << "'\n";
        return kExitUsage;
      }
      if (defines.contains(name)) {
        std::cerr << "muc: duplicate define '" << name << "'\n";
        return kExitUsage;
      }
      if (value.find('\n') != std::string::npos) {
        std::cerr << "muc: define values may not contain newlines\n";
        return kExitUsage;
      }
      defines.emplace(name, value);
      continue;
    }
    std::string_view nesting_value;
    bool has_nesting_option = false;
    if (argument.rfind("--max-nesting=", 0) == 0) {
      nesting_value = std::string_view(argument).substr(14);
      has_nesting_option = true;
    } else if (argument == "--max-nesting") {
      has_nesting_option = true;
      if (i + 1 >= argc) {
        std::cerr << "muc: --max-nesting requires an integer in 1.." << kMaxNestingLimit
                  << "\n";
        return kExitUsage;
      }
      nesting_value = argv[++i];
    }
    if (has_nesting_option) {
      if (!parse_nesting_limit(nesting_value, g_max_nesting)) {
        std::cerr << "muc: --max-nesting requires an integer in 1.." << kMaxNestingLimit
                  << "\n";
        return kExitUsage;
      }
      continue;
    }
    const auto parse_check_override = [](std::string_view argument,
                                         std::string_view name,
                                         std::optional<bool>& out) -> int {
      const std::string prefix = std::string(name) + "=";
      if (argument.rfind(prefix, 0) != 0) return 0;
      const std::string_view value = argument.substr(prefix.size());
      if (value == "on") {
        out = true;
      } else if (value == "off") {
        out = false;
      } else {
        std::cerr << "muc: " << name << " requires 'on' or 'off'\n";
        return -1;
      }
      return 1;
    };
    int check_override = parse_check_override(argument, "--bounds", g_bounds_override);
    if (check_override < 0) return kExitUsage;
    if (check_override > 0) continue;
    check_override = parse_check_override(argument, "--null", g_null_override);
    if (check_override < 0) return kExitUsage;
    if (check_override > 0) continue;
    check_override = parse_check_override(argument, "--overflow", g_overflow_override);
    if (check_override < 0) return kExitUsage;
    if (check_override > 0) continue;
    if (argument == "--debug") {
      g_build_config = muc::BuildConfig::debug();
      continue;
    }
    if (argument == "--release") {
      g_build_config = muc::BuildConfig::release();
      continue;
    }
    if (argument.size() >= 2 && argument[0] == '-' && argument[1] == 'O') {
      if (argument.size() == 3 && argument[2] >= '0' && argument[2] <= '3') {
        switch (argument[2]) {
          case '0': g_opt_override = muc::OptLevel::O0; break;
          case '1': g_opt_override = muc::OptLevel::O1; break;
          case '2': g_opt_override = muc::OptLevel::O2; break;
          default: g_opt_override = muc::OptLevel::O3; break;
        }
        continue;
      }
      std::cerr << "muc: '" << argument
                << "' is not a valid optimization level; use -O0, -O1, -O2, or -O3\n";
      return kExitUsage;
    }
    if (argument == "-g") {
      g_debug_info_requested = true;
      continue;
    }
    if (argument == "--single-thread") {
      g_single_thread = true;
      continue;
    }
    if (argument == "--target" || argument.rfind("--target=", 0) == 0) {
      std::string_view spec;
      if (argument == "--target") {
        if (i + 1 >= argc) {
          std::cerr << "muc: --target requires <os>[-<arch>[-<abi>]]\n";
          return kExitUsage;
        }
        spec = argv[++i];
      } else {
        spec = argument.substr(9);
      }
      if (g_target.has_value()) {
        std::cerr << "muc: --target may be given only once\n";
        return kExitUsage;
      }
      auto parsed = muc::parse_target_option(spec);
      if (!parsed) {
        std::cerr << "muc: " << parsed.error().message << '\n';
        return kExitFailure;
      }
      g_target = parsed.value();
      continue;
    }
    args.push_back(argv[i]);
  }

  if (args.size() < 2) {
    std::cerr << kUsage;
    return kExitUsage;
  }

  const std::string_view command = args[1];
  if (command == "--version") {
    std::cout << "muc " << muc::kVersion << " (build " << muc::kBuild << ")\n";
    return kExitOk;
  }
  if (command == "--help" || command == "-h") {
    std::cout << kUsage;
    return kExitOk;
  }
  if (command == "--list-targets") {
    for (const TargetInfo& target : muc::supported_targets()) {
      std::cout << target.triple << '\n';
    }
    return kExitOk;
  }
  if (command == "--dump-config") return dump_config(defines);
  if (command == "--dump-target") {
    muc::SourceManager sources;
    muc::DiagnosticSink diag;
    if (args.size() > 2) {
      Result<TargetInfo, TargetErrorInfo> parsed = muc::parse_target(args[2]);
      if (!parsed) {
        report_target_error(diag, parsed.error());
        std::cerr << diag.render_text(sources);
        return kExitFailure;
      }
      std::cout << parsed.value().describe();
    } else if (g_target.has_value()) {
      std::cout << g_target->describe();
    } else {
      std::cout << muc::host_target().describe();
    }
    return kExitOk;
  }

  if (command == "--dump-tokens") {
    if (args.size() < 3) {
      std::cerr << "muc: " << command << " requires a file path\n" << kUsage;
      return kExitUsage;
    }
    return dump_tokens(args[2].c_str());
  }
  if (command == "build") return run_build(args, defines);
  if (command == "test") return run_tests(args, defines);

  if (command == "--check" || command == "--dump-hir" || command == "--verify-hir" ||
      command == "--dump-mir" || command == "--verify-mir" || command == "--dump-llvm" ||
      command == "--list-tests") {
    if (args.size() < 3) {
      std::cerr << "muc: " << command << " requires a file path\n" << kUsage;
      return kExitUsage;
    }
    OutputMode mode = OutputMode::Check;
    if (command == "--dump-hir") {
      mode = OutputMode::DumpHir;
    } else if (command == "--verify-hir") {
      mode = OutputMode::VerifyHir;
    } else if (command == "--dump-mir") {
      mode = OutputMode::DumpMir;
    } else if (command == "--verify-mir") {
      mode = OutputMode::VerifyMir;
    } else if (command == "--dump-llvm") {
      mode = OutputMode::DumpLlvm;
    } else if (command == "--list-tests") {
      mode = OutputMode::ListTests;
    }
    return run_front_end(args[2].c_str(), mode, defines);
  }

  std::cerr << "muc: unknown command '" << command << "'\n" << kUsage;
  return kExitUsage;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    return run(argc, argv);
  } catch (const std::exception& error) {
    std::cerr << "muc: internal error: " << error.what() << '\n';
    return kExitFailure;
  }
}
