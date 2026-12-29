// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for config/target_info.hpp
// not:       codegen or layout computation
// pass:      tests
// concept:   target

#include <string>
#include <vector>

#include "config/target_info.hpp"
#include "test_framework.hpp"

MU_TEST(target, parses_windows_msvc) {
  auto parsed = muc::parse_target("x86_64-pc-windows-msvc");
  CHECK(parsed.has_value());
  const muc::TargetInfo& target = parsed.value();

  CHECK(target.os == muc::Os::Windows);
  CHECK(target.arch == muc::Arch::X86_64);
  CHECK(target.abi == muc::Abi::Msvc);
  CHECK_EQ(target.pointer_bits, 64u);
  CHECK_EQ(target.long_bits, 32u);
  CHECK_EQ(target.long_double_bits, 64u);
  CHECK_EQ(target.size_t_bits, target.pointer_bits);
  CHECK(target.char_signed);
  CHECK(target.eh_abi == muc::EhAbi::MsvcSeh);
  CHECK(target.crt == muc::CrtKind::Ucrt);
  CHECK(target.data_layout.find("m:w") != std::string::npos);
  CHECK_EQ(target.canonical_triple(), std::string("x86_64-pc-windows-msvc"));
}

MU_TEST(target, parses_cli_target_option) {
  auto windows = muc::parse_target_option("windows");
  CHECK(windows.has_value());
  CHECK(windows.value().os == muc::Os::Windows);
  CHECK(windows.value().arch == muc::host_target().arch);
  CHECK(windows.value().abi == muc::Abi::Ucrt);
  CHECK(windows.value().crt == muc::CrtKind::Ucrt);
  CHECK(windows.value().eh_abi == muc::EhAbi::ItaniumSeh);

  auto linux_arm = muc::parse_target_option("linux-aarch64");
  CHECK(linux_arm.has_value());
  CHECK(linux_arm.value().os == muc::Os::Linux);
  CHECK(linux_arm.value().arch == muc::Arch::AArch64);
  CHECK(linux_arm.value().abi == muc::Abi::Gnu);

  auto macos = muc::parse_target_option("macos");
  CHECK(macos.has_value());
  CHECK(macos.value().os == muc::Os::MacOS);
  CHECK(macos.value().abi == muc::Abi::Darwin);

  auto full = muc::parse_target_option("x86_64-pc-windows-ucrt");
  CHECK(full.has_value());
  CHECK(full.value() == muc::parse_target("x86_64-pc-windows-ucrt").value());

  CHECK(!muc::parse_target_option("plan9").has_value());
  CHECK(!muc::parse_target_option("linux-riscv64").has_value());
  // An ABI must follow an explicit arch.
  CHECK(!muc::parse_target_option("linux-gnu").has_value());
}

MU_TEST(target, parses_linux_aarch64_facts) {
  auto parsed = muc::parse_target("aarch64-unknown-linux-gnu");
  CHECK(parsed.has_value());
  const muc::TargetInfo& target = parsed.value();

  CHECK(target.os == muc::Os::Linux);
  CHECK(target.arch == muc::Arch::AArch64);
  CHECK(target.abi == muc::Abi::Gnu);
  CHECK_EQ(target.long_bits, 64u);
  CHECK_EQ(target.long_double_bits, 128u);
  CHECK(!target.char_signed);  // AAPCS64: plain char is unsigned
  CHECK(target.eh_abi == muc::EhAbi::Itanium);
  CHECK(target.crt == muc::CrtKind::Glibc);
  CHECK(target.data_layout.find("i8:8:32") != std::string::npos);
}

MU_TEST(target, parses_macos_arm64) {
  auto parsed = muc::parse_target("arm64-apple-darwin");
  CHECK(parsed.has_value());
  const muc::TargetInfo& target = parsed.value();

  CHECK(target.os == muc::Os::MacOS);
  CHECK(target.arch == muc::Arch::AArch64);
  CHECK(target.abi == muc::Abi::Darwin);
  CHECK_EQ(target.long_double_bits, 64u);
  CHECK_EQ(target.long_double_align, 8u);
  CHECK(target.data_layout.find("m:o") != std::string::npos);
  CHECK_EQ(target.canonical_triple(), std::string("aarch64-apple-darwin"));
}

MU_TEST(target, parses_freestanding_subset) {
  auto parsed = muc::parse_target("x86_64-unknown-none");
  CHECK(parsed.has_value());
  const muc::TargetInfo& target = parsed.value();

  CHECK(target.os == muc::Os::Freestanding);
  CHECK(!target.supports_exceptions());
  CHECK(target.crt == muc::CrtKind::None);
  CHECK(!target.has_threads);
  CHECK(!target.has_tls);
  CHECK(!target.has_dynamic_linking);
}

MU_TEST(target, task_runtime_support_requires_implemented_backend) {
  CHECK(muc::parse_target("x86_64-pc-windows-msvc").value().supports_task_runtime());
  CHECK(muc::parse_target("x86_64-pc-windows-ucrt").value().supports_task_runtime());
  CHECK(muc::parse_target("x86_64-unknown-linux-gnu").value().supports_task_runtime());
  CHECK(muc::parse_target("x86_64-unknown-linux-musl").value().supports_task_runtime());
  CHECK(muc::parse_target("aarch64-unknown-linux-gnu").value().supports_task_runtime());
  CHECK(muc::parse_target("aarch64-unknown-linux-musl").value().supports_task_runtime());
  CHECK(!muc::parse_target("aarch64-pc-windows-msvc").value().supports_task_runtime());
  CHECK(!muc::parse_target("x86_64-apple-darwin").value().supports_task_runtime());
  CHECK(!muc::parse_target("aarch64-apple-darwin").value().supports_task_runtime());
  CHECK(!muc::parse_target("x86_64-unknown-none").value().supports_task_runtime());
  CHECK(!muc::parse_target("aarch64-unknown-none").value().supports_task_runtime());
}

MU_TEST(target, rejects_malformed_and_unknown_triples) {
  auto malformed = muc::parse_target("x86_64");
  CHECK(!malformed.has_value());
  CHECK(malformed.error().kind == muc::TargetError::MalformedTriple);

  auto unknown_arch = muc::parse_target("riscv64-unknown-linux-gnu");
  CHECK(!unknown_arch.has_value());
  CHECK(unknown_arch.error().kind == muc::TargetError::UnknownArch);

  auto unknown_os = muc::parse_target("x86_64-unknown-plan9");
  CHECK(!unknown_os.has_value());
  CHECK(unknown_os.error().kind == muc::TargetError::UnknownOs);

  auto unknown_abi = muc::parse_target("x86_64-unknown-linux-bogus");
  CHECK(!unknown_abi.has_value());
  CHECK(unknown_abi.error().kind == muc::TargetError::UnknownAbi);
}

MU_TEST(target, rejects_unsupported_os_abi_combination) {
  auto parsed = muc::parse_target("x86_64-pc-windows-gnu");
  CHECK(!parsed.has_value());
  CHECK(parsed.error().kind == muc::TargetError::UnsupportedCombination);
}

MU_TEST(target, every_supported_target_round_trips) {
  const std::vector<muc::TargetInfo> targets = muc::supported_targets();
  CHECK_EQ(targets.size(), 12u);
  for (const muc::TargetInfo& target : targets) {
    auto parsed = muc::parse_target(target.triple);
    CHECK(parsed.has_value());
    CHECK(parsed.value() == target);
    CHECK_EQ(parsed.value().triple, target.triple);
    CHECK(!target.data_layout.empty());
    CHECK_EQ(target.size_t_bits, target.pointer_bits);
    CHECK_EQ(target.ptrdiff_bits, target.pointer_bits);
  }
}

MU_TEST(target, host_target_is_supported_and_parseable) {
  const muc::TargetInfo host = muc::host_target();
  auto parsed = muc::parse_target(host.triple);
  CHECK(parsed.has_value());
  CHECK(parsed.value() == host);
  CHECK_EQ(host.pointer_bits, 64u);
}

MU_TEST(target, describe_lists_the_important_facts) {
  auto parsed = muc::parse_target("x86_64-pc-windows-msvc");
  CHECK(parsed.has_value());
  const std::string text = parsed.value().describe();
  CHECK(text.find("target x86_64-pc-windows-msvc") != std::string::npos);
  CHECK(text.find("data-layout e-m:w") != std::string::npos);
  CHECK(text.find("eh msvc-seh") != std::string::npos);
}

MU_TEST(target, data_layout_accepts_the_llvm_aarch64_function_pointer_suffix) {
  CHECK(muc::data_layout_matches("e-m:e-i64:64", "e-m:e-i64:64"));
  CHECK(muc::data_layout_matches("e-m:e-i64:64", "e-m:e-i64:64-Fn32"));
  CHECK(!muc::data_layout_matches("e-m:e-i64:64", "e-m:e-i64:64-Fn64"));
  CHECK(!muc::data_layout_matches("e-m:e-i64:64", "e-m:e-i64:64-extra-Fn32"));
  CHECK(!muc::data_layout_matches("e-m:e-i64:64", "e-m:w-i64:64-Fn32"));
}

MU_TEST(target, data_layout_tolerates_pointer_spec_versions) {
  constexpr std::string_view kLlvm18 =
      "e-m:e-i8:8:32-i16:16:32-i64:64-i128:128-n32:64-S128";
  constexpr std::string_view kLlvm21 =
      "e-m:e-p270:32:32-p271:32:32-p272:64:64-i8:8:32-i16:16:32-i64:64-i128:128-"
      "n32:64-S128-Fn32";
  CHECK(muc::data_layout_matches(kLlvm18, kLlvm21));
  CHECK(muc::data_layout_matches(kLlvm21, kLlvm18));
  CHECK(!muc::data_layout_matches("e-m:e-i8:8:32", "e-m:w-i8:8:32"));
}

MU_TEST(target, rejects_triples_with_empty_or_unconsumed_components) {
  for (const auto* triple : {"x86_64--linux-gnu", "x86_64-unknown-linux-extra-gnu",
                             "x86_64-unknown-linux-"}) {
    const auto parsed = muc::parse_target(triple);
    CHECK(!parsed.has_value());
    CHECK(parsed.error().kind == muc::TargetError::MalformedTriple);
  }
  CHECK(muc::parse_target("aarch64-linux-musl").has_value());
}

MU_TEST(target, rejects_32_bit_arm_eabi_aliases_for_64_bit_architectures) {
  const std::vector<std::string> triples{
      "x86_64-unknown-linux-gnueabi",
      "x86_64-unknown-linux-gnueabihf",
      "aarch64-unknown-linux-gnueabi",
      "aarch64-unknown-linux-gnueabihf",
      "x86_64-unknown-linux-musleabi",
      "x86_64-unknown-linux-musleabihf",
      "aarch64-unknown-linux-musleabi",
      "aarch64-unknown-linux-musleabihf"};
  for (const std::string& triple : triples) {
    const auto parsed = muc::parse_target(triple);
    if (parsed.has_value()) {
      CHECK(false);
    } else {
      CHECK(parsed.error().kind == muc::TargetError::UnknownAbi);
    }
  }
}
