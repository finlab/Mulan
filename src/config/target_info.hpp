// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the immutable description of one compilation target (layout, C ABI, EH, runtime facts)
// not:       type layout computation (types/Layout), CLI parsing, or host detection policy
// pass:      config onwards
// concept:   target

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "base/result.hpp"

namespace muc {

enum class Os { Windows, Linux, MacOS, Freestanding };
enum class Arch { X86_64, AArch64 };
enum class Abi { Msvc, Ucrt, Gnu, Musl, Darwin, None };
enum class Endianness { Little, Big };
enum class EhAbi { Itanium, ItaniumSeh, MsvcSeh, None };
enum class CrtKind { Msvcrt, Ucrt, Glibc, Musl, DarwinLibc, None };

// Comptime member spellings (S18.5.R07): TargetOS.Windows, TargetArch.X86_64, ...
[[nodiscard]] std::string_view target_os_member(Os os) noexcept;
[[nodiscard]] std::string_view target_arch_member(Arch arch) noexcept;
[[nodiscard]] std::string_view target_abi_member(Abi abi) noexcept;
[[nodiscard]] std::string_view endianness_member(Endianness endianness) noexcept;

[[nodiscard]] std::string_view os_name(Os os) noexcept;
[[nodiscard]] std::string_view arch_name(Arch arch) noexcept;
[[nodiscard]] std::string_view abi_name(Abi abi) noexcept;
[[nodiscard]] std::string_view eh_abi_name(EhAbi abi) noexcept;
[[nodiscard]] std::string_view crt_name(CrtKind crt) noexcept;

// Every layout/ABI/codegen/runtime decision reads from this struct; no pass may consult the
// host's sizeof/pointer width/OS macros. Widths are in bits, alignments in bytes.
struct TargetInfo {
  // identity
  std::string triple;  // canonical triple, see canonical_triple()
  Os os = Os::Windows;
  Arch arch = Arch::X86_64;
  Abi abi = Abi::Msvc;
  Endianness endianness = Endianness::Little;

  // C ABI layout facts
  std::uint32_t pointer_bits = 64;
  std::uint32_t pointer_align = 8;
  bool char_signed = true;
  std::uint32_t short_bits = 16;
  std::uint32_t short_align = 2;
  std::uint32_t int_bits = 32;
  std::uint32_t int_align = 4;
  std::uint32_t long_bits = 32;
  std::uint32_t long_align = 4;
  std::uint32_t long_long_bits = 64;
  std::uint32_t long_long_align = 8;
  std::uint32_t float_bits = 32;
  std::uint32_t float_align = 4;
  std::uint32_t double_bits = 64;
  std::uint32_t double_align = 8;
  std::uint32_t long_double_bits = 64;
  std::uint32_t long_double_align = 8;
  std::uint32_t size_t_bits = 64;
  std::uint32_t ptrdiff_bits = 64;
  std::string data_layout;  // LLVM DataLayout string

  // runtime / ABI facts
  EhAbi eh_abi = EhAbi::None;
  CrtKind crt = CrtKind::None;
  std::uint32_t max_lockfree_atomic_bits = 64;
  bool has_threads = false;
  bool has_tls = false;
  bool has_dynamic_linking = false;

  [[nodiscard]] bool is_64bit() const noexcept { return pointer_bits == 64; }
  [[nodiscard]] bool supports_exceptions() const noexcept { return eh_abi != EhAbi::None; }
  // The M:N task runtime backend (carriers, context switch, stack checks) exists for
  // x86_64 Windows/Linux and aarch64 Linux/macOS. Codegen safepoints and the driver's
  // runtime link step both gate on this fact.
  [[nodiscard]] bool supports_task_runtime() const noexcept {
    if (arch == Arch::X86_64) return os == Os::Windows || os == Os::Linux;
    return arch == Arch::AArch64 && (os == Os::Linux || os == Os::MacOS);
  }

  // `<arch>-<vendor>-<os>[-<abi>]`, e.g. "x86_64-pc-windows-msvc", "aarch64-apple-darwin".
  [[nodiscard]] std::string canonical_triple() const;
  // Human-readable dump of every fact, used by the CLI and golden tests.
  [[nodiscard]] std::string describe() const;

  friend bool operator==(const TargetInfo& lhs, const TargetInfo& rhs) = default;
};

enum class TargetError { MalformedTriple, UnknownArch, UnknownOs, UnknownAbi, UnsupportedCombination };

struct TargetErrorInfo {
  TargetError kind = TargetError::MalformedTriple;
  std::string message;
};

// Parses a target triple into facts. Supported combinations are those returned by
// supported_targets(); anything else is an UnsupportedCombination error, never a silent
// fallback to the host.
[[nodiscard]] Result<TargetInfo, TargetErrorInfo> parse_target(std::string_view triple);

// Parses the language CLI spelling `os[-arch[-abi]]` (S18.5.R11), or a full
// `<arch>-<vendor>-<os>[-<abi>]` triple for convenience. Omitted arch/abi take the
// host arch and the OS default ABI.
[[nodiscard]] Result<TargetInfo, TargetErrorInfo> parse_target_option(std::string_view spec);

[[nodiscard]] std::vector<TargetInfo> supported_targets();

// TargetInfo stores the data layout as a version-independent target fact. LLVM
// may append components it derives itself (for example `-Fn32` on AArch64 since
// LLVM 21); those components are accepted as long as the rest matches exactly.
[[nodiscard]] bool data_layout_matches(std::string_view expected, std::string_view actual);

// The only place allowed to inspect host OS/arch macros. The driver calls it when `--target`
// is absent; passes never do, so a CompileContext always names an explicit target.
[[nodiscard]] TargetInfo host_target();

}  // namespace muc
