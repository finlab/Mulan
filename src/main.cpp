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
#include <cstdint>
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
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "driver_internal.hpp"

#include "base/string_interner.hpp"
#include "codegen/llvm_codegen.hpp"
#include "config/compiler_limits.hpp"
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

using namespace muc::driver_detail;

using muc::Result;
using muc::TargetErrorInfo;
using muc::TargetInfo;


const char* exception_mode_name(muc::ExceptionMode mode) {
  switch (mode) {
    case muc::ExceptionMode::Pending: return "pending";
    case muc::ExceptionMode::Unwind: return "unwind";
    case muc::ExceptionMode::None: return "none";
  }
  return "pending";
}

// The help text derives selectable defaults from the build configuration so it cannot drift
// from `--dump-config` again (build 252).
const std::string kUsage =
    std::string(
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
        "  --eh-runtime-objects  print the exception runtime object paths for external links\n"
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
        "  --eh=pending|unwind|none  select the exception lowering (default ") +
    exception_mode_name(muc::BuildConfig::debug().exception_mode) + ")\n"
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
      case '"': out += "\\\""; break;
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
                             : (loaded.error().kind == muc::LoadErrorKind::TooLarge
                                    ? muc::DiagId::SourceTooLarge
                                    : muc::DiagId::SourceIo);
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

constexpr std::uint32_t kMaxNestingLimit = muc::kMaxMaxNesting;

muc::BuildConfig selected_build_config() {
  muc::BuildConfig build = g_build_config;
  build.single_thread = g_single_thread;
  if (g_debug_info_requested) build.debug_info = true;
  if (g_bounds_override.has_value()) build.checks.bounds = *g_bounds_override;
  if (g_null_override.has_value()) build.checks.null = *g_null_override;
  if (g_overflow_override.has_value()) build.checks.overflow = *g_overflow_override;
  if (g_exception_mode_override.has_value()) build.exception_mode = *g_exception_mode_override;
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
    // A target without an exception ABI falls back to rejecting exception constructs rather
    // than emitting tables the platform cannot unwind.
    if (build.exception_mode == muc::ExceptionMode::Unwind &&
        !target.supports_exceptions()) {
      build.exception_mode = muc::ExceptionMode::None;
    }
    std::vector<std::filesystem::path> roots = g_include_roots;
    roots.emplace_back("libs");
#ifdef MUC_SOURCE_LIBS
    // The core prelude must resolve even when the compiler runs outside the source tree,
    // for example from the build directory under CTest.
    roots.emplace_back(MUC_SOURCE_LIBS);
#endif
    // Keep one resolver for the whole run so repeated queries at the same prefix reuse the
    // parsed snapshot.
    muc::DirectiveLayoutResolver directive_layout(sources, interner, target, max_nesting);
    const auto type_resolver =
        [&directive_layout](const muc::DirectiveTypeRef& type,
                            const muc::TokenStream& prefix,
                            const std::vector<std::string>& imported_types,
                            const muc::DirectiveImportedUnits& units,
                            const std::vector<std::string>& current_used_units,
                            const std::vector<std::pair<std::string, std::string>>&
                                current_aliases)
        -> std::optional<muc::DirectiveTypeLayout> {
      return directive_layout.resolve(type, prefix, imported_types, units,
                                      current_used_units, current_aliases);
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
    std::vector<std::vector<std::pair<std::string, std::size_t>>> use_aliases;
    programs.reserve(units.size());
    uses.reserve(units.size());
    use_aliases.reserve(units.size());
    for (const muc::UnitSource& unit : units) {
      programs.push_back(&unit.program);
      uses.push_back(unit.used_units);
      std::vector<std::pair<std::string, std::size_t>> aliases;
      for (const muc::UnitUseAlias& alias : unit.use_aliases) {
        aliases.emplace_back(alias.alias, alias.target);
      }
      use_aliases.push_back(std::move(aliases));
    }

    // The implicit prelude units are compiled on demand: a program pays only for the
    // prelude bodies it reaches. Compiling a prelude unit itself keeps every body eager.
    std::vector<std::uint32_t> lazy_bodies_units;
    for (std::size_t prelude : loaded.prelude_indices) {
      if (prelude == loaded.entry_index) continue;
      const auto index = static_cast<std::uint32_t>(prelude);
      if (std::find(lazy_bodies_units.begin(), lazy_bodies_units.end(), index) ==
          lazy_bodies_units.end()) {
        lazy_bodies_units.push_back(index);
      }
    }
    // Explicitly imported high-level std units are built on demand too, so using one
    // helper does not compile every method/extension body.
    for (std::size_t i = 0; i < units.size(); ++i) {
      if (i == loaded.entry_index) continue;
      const std::string_view unit_name = units[i].unit_name;
      const bool lazy_std_unit =
          unit_name == "std.string" || unit_name == "std.cursors" ||
          unit_name == "std.algorithm" || unit_name == "std.mem" ||
          unit_name == "std.vector" ||
          unit_name == "std.stack" || unit_name == "std.deque" ||
          unit_name == "std.queue" || unit_name == "std.math" ||
          unit_name == "std.random" || unit_name == "std.hash" ||
          unit_name == "std.hash_map" || unit_name == "std.hash_set" ||
          unit_name == "std.atomic" || unit_name == "std.rc" ||
          unit_name == "std.sync" || unit_name == "std.channel" ||
          unit_name == "std.concurrent" || unit_name == "std.fiber" ||
          unit_name == "std.thread" || unit_name == "std.io" ||
          unit_name == "std.fs" || unit_name == "std.fmt" ||
          unit_name == "std.time" || unit_name == "std.datetime" ||
          unit_name == "std.datetime.tz" || unit_name == "std.datetime.tz.data" ||
          unit_name == "std.datetime.c";
      if (!lazy_std_unit) continue;
      const auto index = static_cast<std::uint32_t>(i);
      if (std::find(lazy_bodies_units.begin(), lazy_bodies_units.end(), index) ==
          lazy_bodies_units.end()) {
        lazy_bodies_units.push_back(index);
      }
    }

    muc::HirBuilder builder(programs, uses, sources, interner, types, diag,
                            build.single_thread, max_nesting, lazy_bodies_units,
                            static_cast<std::uint32_t>(entry_index), use_aliases);
    builder.set_comptime_environment(target, build, defines);
    hir_unit = builder.build();
    if (report_user_errors()) return false;
    if (const auto error = muc::verify_hir(hir_unit, types)) {
      if (std::getenv("MUC_DUMP_ON_FAIL") != nullptr) {
        std::cerr << muc::print_hir(hir_unit, types, interner);
      }
      return report_internal("HIR verifier", *error);
    }

    mir_unit = muc::MirLowering(hir_unit, types, interner, build.checks.overflow,
                                build.checks.bounds, build.checks.null,
                                build.debug_assertions,
                                build.exception_mode == muc::ExceptionMode::Unwind)
                   .lower();
    std::unordered_set<std::uint32_t> dtor_types;
    dtor_types.reserve(hir_unit.destructors.size());
    for (const auto& [type, destructor] : hir_unit.destructors) {
      (void)destructor;
      dtor_types.insert(type);
    }
    if (auto error = muc::verify_mir_detailed(mir_unit, types, &dtor_types,
                                              {build.checks.bounds, build.checks.null})) {
      if (std::getenv("MUC_DUMP_ON_FAIL") != nullptr) {
        std::cerr << muc::print_mir(mir_unit, types, interner);
      }
      if (error->user_reported) {
        muc::Diagnostic diagnostic =
            muc::make_diagnostic(muc::DiagId::MemIntrinsicViolation, error->message);
        diagnostic.primary = error->span;
        diag.report(std::move(diagnostic));
        report_user_errors();
        return false;
      }
      return report_internal("MIR verifier", error->message);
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
        if (function == nullptr || function->is_unsafe) continue;
        const std::string_view name = front_end.interner.view(function->name);
        if (!name.starts_with("test_")) continue;
        // A generic test function cannot be called without type arguments; listing it would
        // generate a harness that can never compile.
        if (!function->type_params.empty()) continue;
        // A private unit cannot be reached through `use`, but the runner copies it as a
        // public unit whose library-internal members stay reachable, so its default
        // visibility test_* functions are runnable as well.
        const bool visible =
            function->visibility == muc::ast::Visibility::Public ||
            (function->visibility == muc::ast::Visibility::None &&
             (program.unit_visibility == muc::ast::Visibility::Public ||
              program.unit_visibility == muc::ast::Visibility::Private));
        if (!visible) continue;
        if (!function->params.empty()) {
          std::cerr << "muc: test function '" << name << "' must take no parameters\n";
          return kExitFailure;
        }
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
          front_end.sources, {}, front_end.build.opt, front_end.build.debug_info, false,
          front_end.build.single_thread, front_end.build.debug_assertions);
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

// Windows paths are case-insensitive; compare a folded key on that host only.
std::string normalized_path_key(const std::filesystem::path& path) {
  std::error_code ec;
  std::filesystem::path absolute = std::filesystem::absolute(path, ec);
  if (ec) absolute = path;
  std::filesystem::path canonical = std::filesystem::weakly_canonical(absolute, ec);
  if (ec) canonical = absolute.lexically_normal();
  std::string key = canonical.string();
#ifdef _WIN32
  std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
#endif
  return key;
}

std::optional<std::filesystem::path> matching_loaded_source(
    const FrontEnd& front_end, const std::string& output) {
  const std::string output_key = normalized_path_key(output);
  for (const muc::UnitSource& unit : front_end.units) {
    if (normalized_path_key(unit.path) == output_key) return unit.path;
  }
  return std::nullopt;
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
  if (!program_exists(cc)) {
    std::cerr << "muc: cannot run linker '" << cc << "': command not found\n";
    return kExitFailure;
  }
  if (!front_end.run(path)) return kExitFailure;

  {
    const muc::UnitSource& entry_unit = front_end.units[front_end.entry_index];
    const bool has_main =
        std::any_of(entry_unit.program.functions.begin(), entry_unit.program.functions.end(),
                    [&](const muc::ast::FuncDecl* function) {
                      return function != nullptr && !function->is_extern &&
                             front_end.interner.view(function->name) == "main";
                    });
    if (!has_main) {
      std::cerr << "muc: no entry point 'main' found in entry file '" << path << "'\n";
      return kExitFailure;
    }
  }

  if (const auto source = matching_loaded_source(front_end, output); source.has_value()) {
    std::cerr << "muc: output file '" << output << "' is the same as source file '"
              << source->string() << "'\n";
    return kExitFailure;
  }
  {
    std::error_code ec;
    const std::filesystem::path output_path(output);
    if (std::filesystem::exists(output_path, ec) &&
        std::filesystem::is_directory(output_path, ec)) {
      std::cerr << "muc: cannot write output file '" << output
                << "': is a directory\n";
      return kExitFailure;
    }
  }
  {
    std::error_code ec;
    std::filesystem::path parent = std::filesystem::path(output).parent_path();
    if (parent.empty()) parent = ".";
    if (!std::filesystem::exists(parent, ec)) {
      std::cerr << "muc: cannot write output file '" << output << "': directory '"
                << parent.string() << "' does not exist\n";
      return kExitFailure;
    }
    if (!std::filesystem::is_directory(parent, ec)) {
      std::cerr << "muc: cannot write output file '" << output << "': '" << parent.string()
                << "' is not a directory\n";
      return kExitFailure;
    }
  }

  // The intermediate object is private to this build; writing `<output>.o` would
  // overwrite (and then delete) a user object file.
  std::error_code temp_ec;
  const std::filesystem::path temp_dir = std::filesystem::temp_directory_path(temp_ec);
  if (temp_ec) {
    std::cerr << "muc: cannot locate the temporary directory: " << temp_ec.message() << '\n';
    return kExitFailure;
  }
  static std::atomic<unsigned long long> build_object_counter{0};
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
#ifdef _WIN32
  const long process_id = static_cast<long>(_getpid());
#else
  const long process_id = static_cast<long>(getpid());
#endif
  const std::filesystem::path object_path =
      temp_dir / ("muc-build-" + std::to_string(stamp) + "-" +
                  std::to_string(process_id) + "-" +
                  std::to_string(build_object_counter.fetch_add(1)) + ".o");
  struct TempObjectFile {
    std::filesystem::path path;
    ~TempObjectFile() {
      if (path.empty()) return;
      std::error_code ec;
      std::filesystem::remove(path, ec);
    }
  } temp_object{object_path};

  const bool mingw_windows =
      front_end.target.os == muc::Os::Windows && !uses_msvc_linker(cc);
  const muc::CodegenResult result = muc::codegen_llvm(
      front_end.mir_unit, front_end.types, front_end.target, front_end.interner,
      front_end.sources, object_path, front_end.build.opt, front_end.build.debug_info,
      mingw_windows, front_end.build.single_thread, front_end.build.debug_assertions);
  if (!result.ok) {
    std::cerr << "muc: internal error: codegen: " << result.error << '\n';
    return kExitFailure;
  }

  std::vector<std::filesystem::path> runtime_objects;
  if (front_end.build.exception_mode == muc::ExceptionMode::Unwind) {
    std::string runtime_error;
    if (!ensure_eh_runtime(front_end.target, cc, runtime_objects, runtime_error)) {
      std::cerr << "muc: " << runtime_error << '\n';
      return kExitFailure;
    }
  }
  if (result.uses_task_runtime) {
    std::string runtime_error;
    if (!ensure_task_runtime(front_end.target, cc, runtime_objects, runtime_error,
                             front_end.build.debug_assertions)) {
      std::cerr << "muc: " << runtime_error << '\n';
      return kExitFailure;
    }
  }
  if (result.uses_gate_runtime) {
    // The gate runtime is only needed by shared class lock/drop paths; linking it
    // unconditionally would require a GCC-compatible C compiler for every build.
    std::string runtime_error;
    if (!ensure_sync_runtime(front_end.target, cc, runtime_objects, runtime_error,
                             result.uses_task_runtime,
                             front_end.build.debug_assertions)) {
      std::cerr << "muc: " << runtime_error << '\n';
      return kExitFailure;
    }
  }

  // MinGW's linker receives command-line paths through the ANSI code page, so a UTF-8
  // output path with non-ASCII characters cannot be opened by ld. Link to an ASCII
  // temporary beside the object and rename the finished artifact with the filesystem API.
  std::filesystem::path staged_output;
  std::string link_output = output;
#ifdef _WIN32
  bool output_has_non_ascii = false;
  for (const unsigned char byte : output) {
    if (byte >= 0x80) {
      output_has_non_ascii = true;
      break;
    }
  }
  if (front_end.target.os == muc::Os::Windows && output_has_non_ascii) {
    staged_output = object_path;
    staged_output.replace_extension(".link.exe");
    link_output = staged_output.string();
  }
#endif
  std::string link_command = shell_quote(cc) + " " + shell_quote(object_path.string()) +
                             " -o " + shell_quote(link_output);
  for (const std::filesystem::path& runtime_object : runtime_objects) {
    link_command += " " + shell_quote(runtime_object.string());
  }
  // Mach-O linkers keep DWARF only when the driver is asked for debug info; the
  // flag is harmless for ELF/COFF and cl rejects it, so skip cl.
  if (front_end.build.debug_info && !uses_msvc_linker(cc)) link_command += " -g";
  if (front_end.target.os == muc::Os::Linux) link_command += " -lm -pthread";
  // std.random's Windows entropy backend calls BCryptGenRandom from bcrypt.
  if (front_end.target.os == muc::Os::Windows) {
    link_command += uses_msvc_linker(cc) ? " bcrypt.lib" : " -lbcrypt";
  }
  if (run_command(link_command) != 0) {
    // Preserve the long-standing debugging/object-inspection contract: a failed standalone
    // link leaves the object at <output>.o, but never clobbers an existing user file.
    const std::filesystem::path legacy_object = output + ".o";
    std::error_code object_ec;
    if (!std::filesystem::exists(legacy_object, object_ec)) {
      std::filesystem::copy_file(object_path, legacy_object, object_ec);
    }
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
  if (!staged_output.empty()) {
    std::error_code rename_ec;
    std::filesystem::rename(staged_output, std::filesystem::path(output), rename_ec);
    if (rename_ec) {
      std::cerr << "muc: cannot write output file '" << output << "': "
                << rename_ec.message() << '\n';
      std::error_code cleanup_ec;
      std::filesystem::remove(staged_output, cleanup_ec);
      return kExitFailure;
    }
  }
  std::error_code ignored;
  std::filesystem::remove(object_path, ignored);
  temp_object.path.clear();

  std::cout << "ok: " << output << '\n';
  if (!run) return kExitOk;
  std::cout.flush();
  std::filesystem::path executable(output);
  if (!executable.has_parent_path()) executable = std::filesystem::path(".") / executable;
  const int status = run_command(shell_quote(executable.string()));
#ifdef _WIN32
  // Normalize real NTSTATUS/exception termination codes (abort's 0xC0000409 and the
  // other 0xC0000xxx faults) to the msvcrt abort code, while preserving legitimate
  // negative program exit codes such as `return -2`.
  return (static_cast<std::uint32_t>(status) & 0xF0000000u) == 0xC0000000u ? 3 : status;
#else
  if (status == -1) return kExitFailure;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
  return kExitFailure;
#endif
}

// Single-source front-end commands process exactly one file; extra operands are a usage
// error instead of being silently dropped (`build` already rejects them).
bool rejects_extra_sources(std::string_view command,
                           const std::vector<std::string>& args) {
  for (std::size_t i = 2; i < args.size(); ++i) {
    if (!args[i].empty() && args[i][0] == '-') {
      std::cerr << "muc: unknown option '" << args[i] << "'\n";
      return true;
    }
  }
  if (args.size() <= 3) return false;
  std::cerr << "muc: " << command << " accepts one source file\n";
  return true;
}

int run_build(const std::vector<std::string>& args,
              const std::map<std::string, std::string>& defines) {
  std::string path;
  std::string output;
  bool has_output = false;
  std::string cc;
  bool run = false;
  for (std::size_t i = 2; i < args.size(); ++i) {
    const std::string_view argument = args[i];
    if (argument == "-o") {
      if (i + 1 >= args.size()) {
        std::cerr << "muc: -o requires a value\n";
        return kExitUsage;
      }
      output = args[++i];
      has_output = true;
    } else if (argument == "--cc" || argument.rfind("--cc=", 0) == 0) {
      if (argument == "--cc") {
        if (i + 1 >= args.size()) {
          std::cerr << "muc: --cc requires a value\n";
          return kExitUsage;
        }
        cc = args[++i];
      } else {
        cc = std::string(argument.substr(5));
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
  if (has_output && output.empty()) {
    std::cerr << "muc: -o requires a non-empty output path\n";
    return kExitUsage;
  }
  if (!has_output) output = default_output();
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
    if (!(byte == '_' || (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
          (byte >= '0' && byte <= '9'))) {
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
            << "is_single_threaded = " << (build.single_thread ? "true" : "false") << '\n';
  for (const auto& [name, value] : defines) {
    std::cout << "define." << name << " = \"" << escape_for_dump(value) << "\"\n";
  }
  return kExitOk;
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
    if (argument == "--define" || argument.rfind("--define=", 0) == 0) {
      if (argument == "--define" && i + 1 >= argc) {
        std::cerr << "muc: --define requires NAME[=VALUE]\n";
        return kExitUsage;
      }
      const std::string spec =
          argument == "--define" ? std::string(argv[++i]) : std::string(argument.substr(9));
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
    const auto parse_check_override = [&](std::string_view name,
                                          std::optional<bool>& out) -> int {
      const std::string prefix = std::string(name) + "=";
      std::string_view value;
      if (argument == name) {
        if (i + 1 >= argc) {
          std::cerr << "muc: " << name << " requires 'on' or 'off'\n";
          return -1;
        }
        value = argv[++i];
      } else if (argument.rfind(prefix, 0) == 0) {
        value = argument.substr(prefix.size());
      } else {
        return 0;
      }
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
    int check_override = parse_check_override("--bounds", g_bounds_override);
    if (check_override < 0) return kExitUsage;
    if (check_override > 0) continue;
    check_override = parse_check_override("--null", g_null_override);
    if (check_override < 0) return kExitUsage;
    if (check_override > 0) continue;
    check_override = parse_check_override("--overflow", g_overflow_override);
    if (check_override < 0) return kExitUsage;
    if (check_override > 0) continue;
    if (argument == "--eh" || argument.rfind("--eh=", 0) == 0) {
      std::string_view value;
      if (argument == "--eh") {
        if (i + 1 >= argc) {
          std::cerr << "muc: --eh requires 'pending', 'unwind', or 'none'\n";
          return kExitUsage;
        }
        value = argv[++i];
      } else {
        value = argument.substr(5);
      }
      if (value == "pending") {
        g_exception_mode_override = muc::ExceptionMode::Pending;
      } else if (value == "unwind") {
        g_exception_mode_override = muc::ExceptionMode::Unwind;
      } else if (value == "none") {
        g_exception_mode_override = muc::ExceptionMode::None;
      } else {
        std::cerr << "muc: --eh requires 'pending', 'unwind', or 'none'\n";
        return kExitUsage;
      }
      continue;
    }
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
  if (g_exception_mode_override == muc::ExceptionMode::Unwind) {
    const TargetInfo target = g_target.has_value() ? *g_target : muc::host_target();
    if (!target.supports_exceptions()) {
      std::cerr << "muc: --eh=unwind is not available for target '" << target.triple
                << "' (no exception ABI)\n";
      return kExitFailure;
    }
  }
  if (command == "--eh-runtime-objects") {
    std::string cc;
    for (std::size_t i = 2; i < args.size(); ++i) {
      if (args[i] == "--cc" && i + 1 < args.size()) cc = args[++i];
    }
    if (cc.empty()) cc = host_linker();
    const TargetInfo target = g_target.has_value() ? *g_target : muc::host_target();
    std::vector<std::filesystem::path> objects;
    std::string error;
    if (!ensure_eh_runtime(target, cc, objects, error)) {
      std::cerr << "muc: " << error << '\n';
      return kExitFailure;
    }
    const bool task_runtime = target.supports_task_runtime();
    if (task_runtime && !ensure_task_runtime(target, cc, objects, error)) {
      std::cerr << "muc: " << error << '\n';
      return kExitFailure;
    }
    if (!ensure_sync_runtime(target, cc, objects, error, task_runtime)) {
      std::cerr << "muc: " << error << '\n';
      return kExitFailure;
    }
    for (const std::filesystem::path& object : objects) {
      std::cout << object.string() << '\n';
    }
    return kExitOk;
  }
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
    if (rejects_extra_sources(command, args)) return kExitUsage;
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
    if (rejects_extra_sources(command, args)) return kExitUsage;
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
#ifdef _WIN32
    // The narrow argv is encoded in the active ANSI code page. Convert the wide command
    // line to UTF-8 so non-ASCII source paths and --define values survive intact.
    int wide_argc = 0;
    LPWSTR* wide_argv = CommandLineToArgvW(GetCommandLineW(), &wide_argc);
    if (wide_argv != nullptr) {
      std::vector<std::string> converted;
      converted.reserve(static_cast<std::size_t>(wide_argc));
      for (int i = 0; i < wide_argc; ++i) {
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide_argv[i], -1, nullptr, 0,
                                              nullptr, nullptr);
        if (bytes <= 1) {
          converted.emplace_back();
          continue;
        }
        std::vector<char> buffer(static_cast<std::size_t>(bytes));
        WideCharToMultiByte(CP_UTF8, 0, wide_argv[i], -1, buffer.data(), bytes, nullptr,
                            nullptr);
        converted.emplace_back(buffer.data(), static_cast<std::size_t>(bytes - 1));
      }
      LocalFree(wide_argv);
      std::vector<char*> pointers;
      pointers.reserve(converted.size());
      for (std::string& argument : converted) pointers.push_back(argument.data());
      return run(wide_argc, pointers.data());
    }
#endif
    return run(argc, argv);
  } catch (const std::exception& error) {
    std::cerr << "muc: internal error: " << error.what() << '\n';
    return kExitFailure;
  }
}
