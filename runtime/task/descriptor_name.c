// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      descriptor name queries shared by the exception and task runtimes
// not:       task scheduling or unwinding
// pass:      runtime
// concept:   runtime ABI

#include <stdint.h>
#include <string.h>

// The descriptor prefix is shared with compiler-emitted EH metadata: uint64 magic, then
// name. This translation unit is compiled on every target (the exception runtime's unit
// tests link it even where the task runtime backend does not exist), so the queries do not
// pull in the unwinding runtime or the x86_64-only task runtime.
const char* muc_rt_descriptor_name(const void* type_descriptor) {
  const char* name = NULL;
  if (type_descriptor != NULL) {
    memcpy(&name, (const unsigned char*)type_descriptor + sizeof(uint64_t), sizeof(name));
  }
  return (name != NULL) ? name : "";
}

uint64_t muc_rt_descriptor_name_len(const void* type_descriptor) {
  return (uint64_t)strlen(muc_rt_descriptor_name(type_descriptor));
}
