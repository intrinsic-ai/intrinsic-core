// Copyright 2026 Intrinsic Innovation LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "malloc_guard_plthook_elf.h"

#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

#include <atomic>
#include <cassert>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "intrinsic/icon/utils/malloc_guard.h"
#include "plthook.h"

namespace intrinsic::icon {
namespace {

struct HookedGotSlot {
  void** got_slot = nullptr;
  void* original_func = nullptr;
  void* hook_func = nullptr;
};

struct HookedLibraryState {
  std::string libname;
  // Every GOT slot rewritten for this library (covering both `R_*_JUMP_SLOT`
  // and `R_*_GLOB_DAT` entries, which may even hold distinct pre-hook values in
  // a non-PIE process).
  std::vector<HookedGotSlot> hooked_slots;
};

std::unordered_map<std::string, HookedLibraryState> original_functions_map;
std::mutex original_functions_mutex;

thread_local int plthook_operation_depth = 0;

struct ScopedPlthookOperation {
  ScopedPlthookOperation() { ++plthook_operation_depth; }
  ~ScopedPlthookOperation() { --plthook_operation_depth; }
  ScopedPlthookOperation(const ScopedPlthookOperation&) = delete;
  ScopedPlthookOperation& operator=(const ScopedPlthookOperation&) = delete;
};

// Returns true if `sym_name` matches `target_name` (exact match or ELF
// versioned symbol `target_name@VERSION`).
constexpr bool SymbolNameMatches(std::string_view sym_name,
                                 std::string_view target_name) {
  if (sym_name.empty() || target_name.empty()) {
    return false;
  }
  if (!sym_name.starts_with(target_name)) {
    return false;
  }
  if (sym_name.size() > target_name.size() &&
      sym_name.at(target_name.size()) != '@') {
    return false;
  }
  // `sym_name` is either identical to `target_name`, or it has an "@..." suffix
  return true;
}

// Returns the cached system page size in bytes, or 4096 if sysconf fails.
std::size_t GetPageSize() {
  static const std::size_t kPageSize = []() {
    const long page_size = ::sysconf(_SC_PAGESIZE);
    return (page_size > 0) ? static_cast<std::size_t>(page_size)
                           : std::size_t{4096};
  }();
  return kPageSize;
}

// Stores `value` in a writable GOT slot, ordering prior writes before the
// store.
void StoreGotSlotRelease(void** got_slot, void* value) {
  assert(got_slot != nullptr);
  static_assert(std::atomic_ref<void*>::is_always_lock_free);
  const auto slot_addr = reinterpret_cast<std::uintptr_t>(got_slot);
  // Make sure that no reads *or writes* get reordered after our store to the
  // GOT slot. If we did not do this, there would be a chance that
  // 1. Something writes a function pointer to memory
  // 2. A caller of StoreGotSlotRelease reads from that memory
  // 3. The write from 1. gets realized
  // 4. `StoreGotSlotRelease()` writes the wrong pointer into `got_slot`
  // Whether reads and writes actually do get reordered like that (without
  // `atomic_ref` or `atomic_thread_fence`) depends on the CPU architecture, but
  // better safe than sorry.
  if ((slot_addr % std::atomic_ref<void*>::required_alignment) == 0) {
    // An aligned slot supports a single atomic release store.
    std::atomic_ref<void*>(*got_slot).store(value, std::memory_order_release);
  } else {
    // The slot does not meet atomic_ref's alignment. The fence orders the
    // plain store but does not make it atomic.
    std::atomic_thread_fence(std::memory_order_release);
    *got_slot = value;
  }
}

// Writes `new_func` to a GOT slot, temporarily enabling writes if necessary.
// Returns true with `new_func` in the slot, or false with its original value.
//
// Panics if `got_slot == nullptr`.
bool WriteGotSlot(void** got_slot, int prot, void* new_func,
                  const char* symbol_name, const std::string& libname) {
  assert(got_slot != nullptr);
  const char* display_lib =
      libname.empty() ? "main executable" : libname.c_str();
  if (prot == 0) {
    RtSafeLog("Could not determine memory permissions for GOT slot ",
              static_cast<const void*>(got_slot), " in ", display_lib, ".");
    return false;
  }

  const std::size_t page_size = GetPageSize();
  const auto slot_addr = reinterpret_cast<std::uintptr_t>(got_slot);
  const std::uintptr_t page_start_addr = slot_addr & ~(page_size - 1);
  void* page_start = reinterpret_cast<void*>(page_start_addr);
  const std::size_t protect_len =
      (slot_addr + sizeof(void*) > page_start_addr + page_size) ? 2 * page_size
                                                                : page_size;
  const bool needs_mprotect = (prot & PROT_WRITE) == 0;

  if (needs_mprotect &&
      ::mprotect(page_start, protect_len, prot | PROT_READ | PROT_WRITE) != 0) {
    const int err = errno;
    if (symbol_name != nullptr) {
      RtSafeLog("mprotect(PROT_WRITE) failed for ", symbol_name, " in ",
                display_lib, " (errno=", static_cast<int64_t>(err), ").");
    } else {
      RtSafeLog("mprotect(PROT_WRITE) failed for GOT slot ",
                static_cast<const void*>(got_slot), " in ", display_lib,
                " (errno=", static_cast<int64_t>(err), ").");
    }
    return false;
  }

  void* const previous_func = *got_slot;
  StoreGotSlotRelease(got_slot, new_func);

  if (needs_mprotect && ::mprotect(page_start, protect_len, prot) != 0) {
    const int err = errno;
    // Roll back the slot write before returning failure.
    StoreGotSlotRelease(got_slot, previous_func);
    if (symbol_name != nullptr) {
      RtSafeLog("mprotect restore failed for ", symbol_name, " in ",
                display_lib, " (errno=", static_cast<int64_t>(err), ").");
    } else {
      RtSafeLog("mprotect restore failed for GOT slot ",
                static_cast<const void*>(got_slot), " in ", display_lib,
                " (errno=", static_cast<int64_t>(err), ").");
    }
    return false;
  }
  return true;
}

// Callback executed by dl_iterate_phdr for each loaded shared library.
// Opens each library's GOT/PLT using plthook and rewrites every matching
// relocation slot (`R_*_JUMP_SLOT` and `R_*_GLOB_DAT`) for the target functions
// to point to malloc_guard's interceptor functions.
//
// Returns 0 to continue to the next library, or 1 to abort iteration.
int HookLibraryCallback(struct dl_phdr_info* info, size_t /*size*/,
                        void* data) {
  assert(info != nullptr);

  const char* const libname = info->dlpi_name;
  const std::string libname_str = libname ? libname : "";
  // linux-vdso is a kernel-injected virtual dynamic shared object used to
  // accelerate certain syscalls. It does not use standard PLT/GOT mechanisms,
  // so we cannot and do not need to hook it. See
  // https://man7.org/linux/man-pages/man7/vdso.7.html
  if (libname_str == "linux-vdso.so.1") {
    return 0;
  }

  const auto* targets = static_cast<const std::span<const HookTarget>*>(data);
  if (targets == nullptr) {
    return 0;
  }

  {
    std::lock_guard<std::mutex> lock(original_functions_mutex);
    if (original_functions_map.contains(libname_str)) {
      return 0;
    }
  }

  plthook_t* plthook = nullptr;
  const char* const target_filename =
      libname_str.empty() ? nullptr : libname_str.c_str();
  const int open_status = plthook_open(&plthook, target_filename);
  if (open_status != 0) {
    RtSafeLog("plthook_open failed for ",
              libname_str.empty() ? "main executable" : libname_str.c_str(),
              ": ", plthook_error());
    return 1;
  }

  assert(plthook != nullptr);
  // Track addresses so we do not rewrite the same GOT slot more than once.
  std::unordered_set<void**> hooked_slot_addrs;

  unsigned int pos = 0;
  const char* sym_name = nullptr;
  void** got_slot = nullptr;
  int prot = 0;
  int enum_rv = 0;
  // Walk all relocation entries (`R_*_JUMP_SLOT` and `R_*_GLOB_DAT`) rather
  // than calling `plthook_replace()`, which stops after the first match and
  // would leave a second slot (e.g., `R_*_GLOB_DAT` for `&malloc`) unhooked.
  //
  // We assume that `plthook_enum_with_prot()` points `sym_name` at a
  // zero-terminated string. In ELF binaries, `sym_name` comes directly from a
  // string table. See https://man7.org/linux/man-pages/man5/elf.5.html and
  // specifically the section about "String and symbol tables": > String table
  // sections hold null-terminated character sequences [...]
  while ((enum_rv = plthook_enum_with_prot(plthook, &pos, &sym_name, &got_slot,
                                           &prot)) == 0) {
    const HookTarget* target = nullptr;
    for (const HookTarget& candidate : *targets) {
      if (SymbolNameMatches(sym_name, candidate.name)) {
        target = &candidate;
        break;
      }
    }
    if (target == nullptr || got_slot == nullptr ||
        !hooked_slot_addrs.insert(got_slot).second) {
      continue;
    }
    void* library_function = *got_slot;
    if (library_function == nullptr) {
      // Unresolved weak references resolve to nullptr under eager binding.
      // Leave them untouched so null checks keep working.
      continue;
    }

    if (!WriteGotSlot(got_slot, prot, target->hook_func, target->name,
                      libname_str)) {
      plthook_close(plthook);
      return 1;
    }

    std::lock_guard<std::mutex> map_lock(original_functions_mutex);
    HookedLibraryState& state = original_functions_map[libname_str];
    if (state.hooked_slots.empty()) {
      state.libname = libname_str;
    }
    state.hooked_slots.push_back({.got_slot = got_slot,
                                  .original_func = library_function,
                                  .hook_func = target->hook_func});
  }
  if (enum_rv != EOF) {
    RtSafeLog("plthook_enum_with_prot failed for ",
              libname_str.empty() ? "main executable" : libname_str.c_str(),
              ": ", plthook_error());
    plthook_close(plthook);
    return 1;
  }

  plthook_close(plthook);
  return 0;
}

// Opens each hooked library's GOT/PLT using plthook and rewrites every hooked
// slot back to its original unhooked function pointer. Aborts on failure rather
// than leaving stale hooks behind.
int UnhookLibraryCallback(struct dl_phdr_info* info, size_t /*size*/,
                          void* /*data*/) {
  assert(info != nullptr);
  const char* const libname = info->dlpi_name;
  const std::string libname_str = libname ? libname : "";
  if (libname_str == "linux-vdso.so.1") {
    return 0;
  }

  std::vector<HookedGotSlot> saved_slots;
  {
    std::lock_guard<std::mutex> map_lock(original_functions_mutex);
    auto lib_it = original_functions_map.find(libname_str);
    if (lib_it == original_functions_map.end() ||
        lib_it->second.hooked_slots.empty()) {
      return 0;
    }
    saved_slots = lib_it->second.hooked_slots;
  }

  plthook_t* plthook = nullptr;
  const char* const target_filename =
      libname_str.empty() ? nullptr : libname_str.c_str();
  const int open_status = plthook_open(&plthook, target_filename);
  if (open_status != 0) {
    RtSafeLog("plthook_open failed for ",
              libname_str.empty() ? "main executable" : libname_str.c_str(),
              ": ", plthook_error());
    std::abort();
  }

  assert(plthook != nullptr);
  std::unordered_map<void**, int> slot_prots;
  unsigned int pos = 0;
  const char* sym_name = nullptr;
  void** got_slot = nullptr;
  int prot = 0;
  int enum_rv = 0;
  while ((enum_rv = plthook_enum_with_prot(plthook, &pos, &sym_name, &got_slot,
                                           &prot)) == 0) {
    if (got_slot != nullptr) {
      slot_prots.emplace(got_slot, prot);
    }
  }
  if (enum_rv != EOF) {
    RtSafeLog("plthook_enum_with_prot failed during unhook for ",
              libname_str.empty() ? "main executable" : libname_str.c_str(),
              ": ", plthook_error());
    std::abort();
  }

  for (const HookedGotSlot& entry : saved_slots) {
    auto prot_it = slot_prots.find(entry.got_slot);
    if (prot_it == slot_prots.end()) {
      RtSafeLog("Previously hooked GOT slot ",
                static_cast<const void*>(entry.got_slot), " missing in ",
                libname_str.empty() ? "main executable" : libname_str.c_str(),
                " during unhook.");
      std::abort();
    }
    if (!WriteGotSlot(entry.got_slot, prot_it->second, entry.original_func,
                      /*symbol_name=*/nullptr, libname_str)) {
      // Leaving a library only partially unhooked while clearing
      // `original_functions_map` would leave stale GOT hooks behind.
      std::abort();
    }
  }

  plthook_close(plthook);
  return 0;
}

}  // namespace

bool IsInPlthookOperation() { return plthook_operation_depth > 0; }

bool InstallDynamicGotHooks(std::span<const HookTarget> targets) {
  ScopedPlthookOperation op_guard;
  // Loop over all shared libraries and the main executable.
  if (dl_iterate_phdr(HookLibraryCallback, &targets) != 0) {
    RtSafeLog("Failed to install custom GOT hooks for dynamic loading.");
    return false;
  }
  RtSafeLog("Custom GOT hooks successfully installed for dynamic loading.");
  return true;
}

void UninstallDynamicGotHooks() {
  ScopedPlthookOperation op_guard;
  auto dl_iterate_result [[maybe_unused]] =
      dl_iterate_phdr(UnhookLibraryCallback, nullptr);
  {
    std::lock_guard<std::mutex> lock(original_functions_mutex);
    original_functions_map.clear();
  }
  RtSafeLog("Custom GOT hooks successfully removed.");
}

}  // namespace intrinsic::icon
