// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      TargetInfo parsing, the supported target matrix, and host detection
// not:       see config/target_info.hpp
// pass:      config onwards
// concept:   target

#include "config/target_info.hpp"

#include <algorithm>
// `_UCRT` comes from the CRT headers, not from the compiler driver; <cstdio> pulls
// them in on every supported host without host-specific macro tests.
#include <cstdio>
#include <optional>
#include <sstream>
#include <string>

namespace muc {
namespace {

std::vector<std::string_view> split_triple(std::string_view triple) {
  std::vector<std::string_view> parts;
  std::size_t begin = 0;
  while (begin <= triple.size()) {
    const std::size_t dash = triple.find('-', begin);
    if (dash == std::string_view::npos) {
      parts.push_back(triple.substr(begin));
      break;
    }
    parts.push_back(triple.substr(begin, dash - begin));
    begin = dash + 1;
  }
  return parts;
}

std::optional<Arch> arch_from(std::string_view text) {
  if (text == "x86_64" || text == "amd64" || text == "x64") return Arch::X86_64;
  if (text == "aarch64" || text == "arm64") return Arch::AArch64;
  return std::nullopt;
}

std::optional<Os> os_from(std::string_view text) {
  if (text == "windows" || text == "win32") return Os::Windows;
  if (text == "linux") return Os::Linux;
  if (text == "darwin" || text == "macos" || text == "macosx") return Os::MacOS;
  if (text == "none" || text == "freestanding") return Os::Freestanding;
  return std::nullopt;
}

std::optional<Abi> abi_from(std::string_view text) {
  if (text == "msvc") return Abi::Msvc;
  if (text == "ucrt") return Abi::Ucrt;
  // This target matrix only supports x86-64 and AArch64. The EABI spellings below
  // identify 32-bit ARM variants and must not silently collapse to a 64-bit ABI.
  if (text == "gnu") return Abi::Gnu;
  if (text == "musl") return Abi::Musl;
  if (text == "darwin" || text == "itanium") return Abi::Darwin;
  if (text == "none") return Abi::None;
  return std::nullopt;
}

Abi default_abi(Os os) {
  switch (os) {
    // msvcrt is not a supported runtime; the default Windows target is UCRT.
    case Os::Windows: return Abi::Ucrt;
    case Os::Linux: return Abi::Gnu;
    case Os::MacOS: return Abi::Darwin;
    case Os::Freestanding: return Abi::None;
  }
  return Abi::None;
}

std::string x86_64_layout(bool windows, bool darwin) {
  // LLVM's X86TargetMachine default; `m:w` selects the MS mangling, `m:o` Mach-O.
  std::string layout = darwin ? "e-m:o" : (windows ? "e-m:w" : "e-m:e");
  layout +=
      "-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128";
  return layout;
}

std::string aarch64_layout(bool windows, bool darwin) {
  if (darwin) return "e-m:o-i64:64-i128:128-n32:64-S128";
  std::string layout = windows ? "e-m:w" : "e-m:e";
  layout += "-p270:32:32-p271:32:32-p272:64:64-i8:8:32-i16:16:32-i64:64-i128:128-n32:64-S128";
  return layout;
}

bool combination_supported(Os os, Abi abi) {
  switch (os) {
    case Os::Windows: return abi == Abi::Msvc || abi == Abi::Ucrt;
    case Os::Linux: return abi == Abi::Gnu || abi == Abi::Musl;
    case Os::MacOS: return abi == Abi::Darwin;
    case Os::Freestanding: return abi == Abi::None;
  }
  return false;
}

Result<TargetInfo, TargetErrorInfo> make_target(Os os, Arch arch, Abi abi) {
  if (!combination_supported(os, abi)) {
    return Result<TargetInfo, TargetErrorInfo>::err(
        {TargetError::UnsupportedCombination,
         "unsupported OS/ABI combination: " + std::string(os_name(os)) + "/" +
             std::string(abi_name(abi))});
  }

  TargetInfo target;
  target.os = os;
  target.arch = arch;
  target.abi = abi;
  target.endianness = Endianness::Little;

  // All supported targets are 64-bit; these stay explicit so a future 32-bit target must
  // revisit every fact below rather than inherit a wrong default.
  target.pointer_bits = 64;
  target.pointer_align = 8;
  target.size_t_bits = 64;
  target.ptrdiff_bits = 64;
  target.short_bits = 16;
  target.short_align = 2;
  target.int_bits = 32;
  target.int_align = 4;
  target.long_long_bits = 64;
  target.long_long_align = 8;
  target.float_bits = 32;
  target.float_align = 4;
  target.double_bits = 64;
  target.double_align = 8;
  target.max_lockfree_atomic_bits = 64;

  switch (os) {
    case Os::Windows:
      target.char_signed = true;  // MSVC and Windows ABI
      target.long_bits = 32;
      target.long_align = 4;
      target.long_double_bits = 64;  // long double == double
      target.long_double_align = 8;
      // The supported Windows toolchain links with MinGW gcc: the C++ EH ABI is
      // Itanium over the SEH unwinder. A future MSVC-ABI toolchain uses MsvcSeh.
      target.eh_abi = abi == Abi::Msvc ? EhAbi::MsvcSeh : EhAbi::ItaniumSeh;
      // msvcrt is not a supported runtime; both Windows ABI spellings mean UCRT.
      target.crt = CrtKind::Ucrt;
      target.has_threads = true;
      target.has_tls = true;
      target.has_dynamic_linking = true;
      break;
    case Os::Linux:
      target.char_signed = arch == Arch::X86_64;  // AAPCS64: plain char is unsigned
      target.long_bits = 64;
      target.long_align = 8;
      target.long_double_bits = arch == Arch::X86_64 ? 80 : 128;
      target.long_double_align = 16;
      target.eh_abi = EhAbi::Itanium;
      target.crt = abi == Abi::Musl ? CrtKind::Musl : CrtKind::Glibc;
      target.has_threads = true;
      target.has_tls = true;
      target.has_dynamic_linking = true;
      break;
    case Os::MacOS:
      target.char_signed = true;
      target.long_bits = 64;
      target.long_align = 8;
      target.long_double_bits = arch == Arch::X86_64 ? 80 : 64;
      target.long_double_align = arch == Arch::X86_64 ? 16 : 8;
      target.eh_abi = EhAbi::Itanium;
      target.crt = CrtKind::DarwinLibc;
      target.has_threads = true;
      target.has_tls = true;
      target.has_dynamic_linking = true;
      break;
    case Os::Freestanding:
      target.char_signed = arch == Arch::X86_64;
      target.long_bits = 64;
      target.long_align = 8;
      target.long_double_bits = arch == Arch::X86_64 ? 80 : 128;
      target.long_double_align = 16;
      target.eh_abi = EhAbi::None;
      target.crt = CrtKind::None;
      target.has_threads = false;
      target.has_tls = false;
      target.has_dynamic_linking = false;
      break;
  }

  switch (arch) {
    case Arch::X86_64:
      target.data_layout = x86_64_layout(os == Os::Windows, os == Os::MacOS);
      break;
    case Arch::AArch64:
      target.data_layout = aarch64_layout(os == Os::Windows, os == Os::MacOS);
      break;
  }

  target.triple = target.canonical_triple();
  return Result<TargetInfo, TargetErrorInfo>::ok(std::move(target));
}

}  // namespace

std::string_view target_os_member(Os os) noexcept {
  switch (os) {
    case Os::Windows: return "Windows";
    case Os::Linux: return "Linux";
    case Os::MacOS: return "MacOS";
    case Os::Freestanding: return "None";
  }
  return "None";
}

std::string_view target_arch_member(Arch arch) noexcept {
  return arch == Arch::X86_64 ? "X86_64" : "AArch64";
}

std::string_view target_abi_member(Abi abi) noexcept {
  switch (abi) {
    case Abi::Msvc: return "MSVC";
    case Abi::Ucrt: return "UCRT";
    case Abi::Gnu: return "GNU";
    case Abi::Musl: return "Musl";
    case Abi::Darwin:
    case Abi::None: return "None";
  }
  return "None";
}

std::string_view endianness_member(Endianness endianness) noexcept {
  return endianness == Endianness::Little ? "Little" : "Big";
}

std::string_view os_name(Os os) noexcept {
  switch (os) {
    case Os::Windows: return "windows";
    case Os::Linux: return "linux";
    case Os::MacOS: return "macos";
    case Os::Freestanding: return "freestanding";
  }
  return "unknown";
}

std::string_view arch_name(Arch arch) noexcept {
  switch (arch) {
    case Arch::X86_64: return "x86_64";
    case Arch::AArch64: return "aarch64";
  }
  return "unknown";
}

std::string_view abi_name(Abi abi) noexcept {
  switch (abi) {
    case Abi::Msvc: return "msvc";
    case Abi::Ucrt: return "ucrt";
    case Abi::Gnu: return "gnu";
    case Abi::Musl: return "musl";
    case Abi::Darwin: return "darwin";
    case Abi::None: return "none";
  }
  return "unknown";
}

std::string_view eh_abi_name(EhAbi abi) noexcept {
  switch (abi) {
    case EhAbi::Itanium: return "itanium";
    case EhAbi::ItaniumSeh: return "itanium-seh";
    case EhAbi::MsvcSeh: return "msvc-seh";
    case EhAbi::None: return "none";
  }
  return "unknown";
}

std::string_view crt_name(CrtKind crt) noexcept {
  switch (crt) {
    case CrtKind::Msvcrt: return "msvcrt";
    case CrtKind::Ucrt: return "ucrt";
    case CrtKind::Glibc: return "glibc";
    case CrtKind::Musl: return "musl";
    case CrtKind::DarwinLibc: return "darwin-libc";
    case CrtKind::None: return "none";
  }
  return "unknown";
}

std::string TargetInfo::canonical_triple() const {
  const std::string arch_text(arch_name(arch));
  switch (os) {
    case Os::Windows:
      return arch_text + "-pc-windows-" + std::string(abi == Abi::Ucrt ? "ucrt" : "msvc");
    case Os::Linux:
      return arch_text + "-unknown-linux-" + std::string(abi == Abi::Musl ? "musl" : "gnu");
    case Os::MacOS:
      return arch_text + "-apple-darwin";
    case Os::Freestanding:
      return arch_text + "-unknown-none";
  }
  return arch_text + "-unknown";
}

std::string TargetInfo::describe() const {
  std::ostringstream out;
  out << "target " << triple << '\n'
      << "  os " << os_name(os) << '\n'
      << "  arch " << arch_name(arch) << '\n'
      << "  abi " << abi_name(abi) << '\n'
      << "  endianness " << (endianness == Endianness::Little ? "little" : "big") << '\n'
      << "  pointer " << pointer_bits << "-bit (align " << pointer_align << ")\n"
      << "  char " << (char_signed ? "signed" : "unsigned") << '\n'
      << "  c-types: short " << short_bits << '/' << short_align << ", int " << int_bits << '/'
      << int_align << ", long " << long_bits << '/' << long_align << ", long long "
      << long_long_bits << '/' << long_long_align << '\n'
      << "  float " << float_bits << '/' << float_align << ", double " << double_bits << '/'
      << double_align << ", long double " << long_double_bits << '/' << long_double_align
      << '\n'
      << "  size_t " << size_t_bits << ", ptrdiff " << ptrdiff_bits << '\n'
      << "  data-layout " << data_layout << '\n'
      << "  eh " << eh_abi_name(eh_abi) << '\n'
      << "  crt " << crt_name(crt) << '\n'
      << "  atomics: lock-free up to " << max_lockfree_atomic_bits << " bit\n"
      << "  threads " << (has_threads ? "yes" : "no") << ", tls " << (has_tls ? "yes" : "no")
      << ", dynamic-linking " << (has_dynamic_linking ? "yes" : "no") << '\n';
  return out.str();
}

Result<TargetInfo, TargetErrorInfo> parse_target(std::string_view triple) {
  const auto parts = split_triple(triple);
  if (parts.size() < 3 || parts.size() > 4 ||
      std::find(parts.begin(), parts.end(), std::string_view{}) != parts.end()) {
    return Result<TargetInfo, TargetErrorInfo>::err(
        {TargetError::MalformedTriple,
         "malformed target triple '" + std::string(triple) +
             "' (expected <arch>-<vendor>-<os>[-<abi>])"});
  }

  const auto arch = arch_from(parts[0]);
  if (!arch) {
    return Result<TargetInfo, TargetErrorInfo>::err(
        {TargetError::UnknownArch, "unknown target architecture '" + std::string(parts[0]) + "'"});
  }

  // Accept the vendor-less <arch>-<os>-<abi> spelling as well as a full triple.
  const std::size_t os_index = parts.size() == 3 && os_from(parts[1]) ? 1 : 2;
  const auto os = os_from(parts[os_index]);
  if (!os) {
    return Result<TargetInfo, TargetErrorInfo>::err(
        {TargetError::UnknownOs, "unknown target OS in '" + std::string(triple) + "'"});
  }

  Abi abi = default_abi(*os);
  if (os_index + 1 < parts.size()) {
    const auto parsed = abi_from(parts.back());
    if (!parsed) {
      return Result<TargetInfo, TargetErrorInfo>::err(
          {TargetError::UnknownAbi,
           "unknown target ABI '" + std::string(parts.back()) + "' in '" + std::string(triple) +
               "'"});
    }
    abi = *parsed;
  }

  return make_target(*os, *arch, abi);
}

Result<TargetInfo, TargetErrorInfo> parse_target_option(std::string_view spec) {
  const auto parts = split_triple(spec);
  // Full triples start with the architecture; the language CLI spelling starts with the OS.
  if (parts.size() >= 3 && arch_from(parts[0])) return parse_target(spec);
  if (parts.empty() || parts.size() > 3) {
    return Result<TargetInfo, TargetErrorInfo>::err(
        {TargetError::MalformedTriple,
         "malformed --target '" + std::string(spec) +
             "' (expected <os>[-<arch>[-<abi>]])"});
  }

  const auto os = os_from(parts[0]);
  if (!os) {
    return Result<TargetInfo, TargetErrorInfo>::err(
        {TargetError::UnknownOs, "unknown target OS '" + std::string(parts[0]) + "'"});
  }
  if (*os == Os::Freestanding) {
    return Result<TargetInfo, TargetErrorInfo>::err(
        {TargetError::UnknownOs,
         "freestanding is not selectable with --target (0.1 targets are Windows/Linux/macOS)"});
  }

  Arch arch = host_target().arch;
  if (parts.size() >= 2) {
    const auto parsed = arch_from(parts[1]);
    if (!parsed) {
      return Result<TargetInfo, TargetErrorInfo>::err(
          {TargetError::UnknownArch,
           "unknown target architecture '" + std::string(parts[1]) +
               "' (the ABI must follow an explicit arch)"});
    }
    arch = *parsed;
  }

  Abi abi = default_abi(*os);
  if (parts.size() == 3) {
    const auto parsed = abi_from(parts[2]);
    if (!parsed) {
      return Result<TargetInfo, TargetErrorInfo>::err(
          {TargetError::UnknownAbi, "unknown target ABI '" + std::string(parts[2]) + "'"});
    }
    abi = *parsed;
  }

  return make_target(*os, arch, abi);
}

std::vector<TargetInfo> supported_targets() {
  static constexpr Os kOs[] = {Os::Windows, Os::Linux, Os::MacOS, Os::Freestanding};
  static constexpr Arch kArch[] = {Arch::X86_64, Arch::AArch64};
  static constexpr Abi kAbi[] = {Abi::Msvc, Abi::Ucrt, Abi::Gnu, Abi::Musl, Abi::Darwin,
                                 Abi::None};
  std::vector<TargetInfo> targets;
  for (Os os : kOs) {
    for (Arch arch : kArch) {
      for (Abi abi : kAbi) {
        auto target = make_target(os, arch, abi);
        if (target) targets.push_back(std::move(target.value()));
      }
    }
  }
  return targets;
}

bool data_layout_matches(std::string_view expected, std::string_view actual) {
  // Pointer address-space specs (`p270:32:32`, ...) and the AArch64 function
  // alignment (`Fn32`) are LLVM-version-specific and do not participate in the
  // compiler's type layout. LLVM 18 omits them while 21/23 add them, so compare
  // the remaining components exactly.
  const auto normalize = [](std::string_view layout) {
    std::string result;
    std::size_t begin = 0;
    while (begin <= layout.size()) {
      const std::size_t dash = layout.find('-', begin);
      const std::string_view component =
          dash == std::string_view::npos ? layout.substr(begin)
                                         : layout.substr(begin, dash - begin);
      const bool pointer_spec = component.size() > 1 && component[0] == 'p' &&
                                component[1] >= '0' && component[1] <= '9';
      if (!component.empty() && component != "Fn32" && !pointer_spec) {
        if (!result.empty()) result.push_back('-');
        result.append(component);
      }
      if (dash == std::string_view::npos) break;
      begin = dash + 1;
    }
    return result;
  };
  return normalize(expected) == normalize(actual);
}

TargetInfo host_target() {
#if defined(_WIN32)
  constexpr Os kHostOs = Os::Windows;
#if defined(_UCRT)
  constexpr Abi kHostAbi = Abi::Ucrt;
#else
  constexpr Abi kHostAbi = Abi::Msvc;
#endif
#elif defined(__APPLE__)
  constexpr Os kHostOs = Os::MacOS;
  constexpr Abi kHostAbi = Abi::Darwin;
#elif defined(__linux__)
  constexpr Os kHostOs = Os::Linux;
  constexpr Abi kHostAbi = Abi::Gnu;
#else
  constexpr Os kHostOs = Os::Freestanding;
  constexpr Abi kHostAbi = Abi::None;
#endif

#if defined(__x86_64__) || defined(_M_X64)
  constexpr Arch kHostArch = Arch::X86_64;
#elif defined(__aarch64__) || defined(_M_ARM64)
  constexpr Arch kHostArch = Arch::AArch64;
#else
#error "muc: unsupported host architecture"
#endif

  return make_target(kHostOs, kHostArch, kHostAbi).value();
}

}  // namespace muc
