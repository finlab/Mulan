// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for the exception runtime ABI helpers
// not:       unwinding behavior (covered by end-to-end IR/regression tests)
// pass:      tests
// concept:   exception runtime

#include <cstdint>
#include <cstring>
#include <vector>

#include "muc_eh.h"
#include "test_framework.hpp"

// The exception runtime calls the module's RC hooks; these stubs satisfy the link.
extern "C" void muc_rt_retain(void*) {}
extern "C" void muc_rt_release(void*) {}

namespace {

muc_type_descriptor interface_descriptor(const char* name, std::uint32_t flags) {
  muc_type_descriptor descriptor{};
  descriptor.magic = MUC_TYPE_DESCRIPTOR_MAGIC;
  descriptor.name = name;
  descriptor.flags = flags | MUC_TYPE_INTERFACE;
  return descriptor;
}

muc_type_descriptor class_descriptor(
    const char* name, std::uint32_t flags,
    std::vector<const muc_type_descriptor*>& interfaces) {
  muc_type_descriptor descriptor{};
  descriptor.magic = MUC_TYPE_DESCRIPTOR_MAGIC;
  descriptor.name = name;
  descriptor.flags = flags;
  descriptor.interface_count = static_cast<std::uint32_t>(interfaces.size());
  descriptor.interfaces = interfaces.data();
  return descriptor;
}

}  // namespace

MU_TEST(eh, runtime_version_is_stable) { CHECK_EQ(muc_rt_version(), MUC_RUNTIME_VERSION); }

MU_TEST(eh, descriptor_name_queries_are_null_safe) {
  muc_type_descriptor named = interface_descriptor("NamedException", 0);
  CHECK_EQ(std::strcmp(muc_rt_descriptor_name(&named), "NamedException"), 0);
  CHECK_EQ(muc_rt_descriptor_name_len(&named), 14u);
  CHECK_EQ(std::strcmp(muc_rt_descriptor_name(nullptr), ""), 0);
  CHECK_EQ(muc_rt_descriptor_name_len(nullptr), 0u);
}

MU_TEST(eh, class_catch_is_pointer_equality) {
  std::vector<const muc_type_descriptor*> none;
  muc_type_descriptor concrete = class_descriptor("MyException", MUC_TYPE_THROWABLE, none);
  muc_type_descriptor other = class_descriptor("OtherException", MUC_TYPE_THROWABLE, none);
  CHECK(muc_rt_type_matches(&concrete, &concrete));
  CHECK(!muc_rt_type_matches(&concrete, &other));
}

MU_TEST(eh, interface_catch_walks_the_conformance_closure) {
  muc_type_descriptor exception =
      interface_descriptor("Exception", MUC_TYPE_THROWABLE | MUC_TYPE_EXCEPTION);
  muc_type_descriptor app = interface_descriptor("AppException", MUC_TYPE_EXCEPTION);
  muc_type_descriptor unrelated = interface_descriptor("OtherInterface", 0);
  std::vector<const muc_type_descriptor*> conformed{&exception, &app};
  muc_type_descriptor concrete = class_descriptor(
      "MyException", MUC_TYPE_THROWABLE | MUC_TYPE_EXCEPTION, conformed);
  CHECK(muc_rt_type_matches(&concrete, &exception));
  CHECK(muc_rt_type_matches(&concrete, &app));
  CHECK(!muc_rt_type_matches(&concrete, &unrelated));
  // A concrete class catch still needs the exact descriptor.
  CHECK(muc_rt_type_matches(&concrete, &concrete));
}

MU_TEST(eh, lsda_lookup_selects_the_call_site_action) {
  // LPStart/TType omitted, call-site encoding udata4, one catch and one cleanup entry.
  const std::vector<std::uint8_t> lsda = {
      0xff, 0xff, 0x03, 0x1a,                          // header
      0x10, 0x00, 0x00, 0x00,                          // start = 0x10
      0x04, 0x00, 0x00, 0x00,                          // length = 4
      0x20, 0x00, 0x00, 0x00,                          // landing pad = 0x20
      0x01,                                            // action = catch
      0x20, 0x00, 0x00, 0x00,                          // start = 0x20
      0x08, 0x00, 0x00, 0x00,                          // length = 8
      0x40, 0x00, 0x00, 0x00,                          // landing pad = 0x40
      0x00,                                            // action = cleanup
  };
  const std::uintptr_t region = 0x1000;
  muc_lsda_action hit{};

  CHECK(muc_rt_lsda_lookup(lsda.data(), region + 0x11, region, &hit));
  CHECK_EQ(hit.landing_pad, region + 0x20);
  CHECK_EQ(hit.action, 1u);

  CHECK(muc_rt_lsda_lookup(lsda.data(), region + 0x21, region, &hit));
  CHECK_EQ(hit.landing_pad, region + 0x40);
  CHECK_EQ(hit.action, 0u);

  CHECK(!muc_rt_lsda_lookup(lsda.data(), region + 0x14, region, &hit));
  CHECK(!muc_rt_lsda_lookup(lsda.data(), region + 0x28, region, &hit));
}
