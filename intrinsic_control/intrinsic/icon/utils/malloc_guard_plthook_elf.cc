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
#include <elf.h>
#include <link.h>
#include <sys/auxv.h>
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
#include <new>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "intrinsic/icon/utils/malloc_guard.h"
#include "plthook.h"

namespace intrinsic::icon {
namespace {

// Address of the first non-empty PT_LOAD segment. Unique among currently
// mapped objects, but a later load can occupy the same address.
using LoadedLibraryId = std::uintptr_t;

struct HookedGotSlot {
  void** got_slot = nullptr;
  void* original_func = nullptr;
  void* hook_func = nullptr;
};

struct HookedLibraryState {
  std::string libname;
  std::uint64_t generation = 0;
  // Every GOT slot rewritten for this library (covering both `R_*_JUMP_SLOT`
  // and `R_*_GLOB_DAT` entries, which may even hold distinct pre-hook values in
  // a non-PIE process). Always non-empty for entries stored in
  // `OriginalFunctionsMap()`. The first entry also acts as a witness to detect
  // if a library was unmapped and another library was mapped at the exact same
  // `LoadedLibraryId` before `PruneUnloadedDynamicGotHooks()` ran.
  std::vector<HookedGotSlot> hooked_slots;
};

// Returns the map of hooked library mappings and their pre-hook GOT pointers.
//
// Constructed lazily via placement `new` into aligned static storage rather
// than as a plain `static std::unordered_map` so its destructor is never
// registered with `__cxa_atexit` and never runs during process shutdown (for
// example, when `_dl_fini` invokes `dlclose()` after static destructors run).
// Placement `new` into static storage keeps C++11 thread-safe once-init and
// avoids a separate heap allocation for the map object itself.
std::unordered_map<LoadedLibraryId, HookedLibraryState>&
OriginalFunctionsMap() {
  using Map = std::unordered_map<LoadedLibraryId, HookedLibraryState>;
  alignas(Map) static std::byte storage[sizeof(Map)];
  static Map* map = ::new (static_cast<void*>(storage)) Map();
  return *map;
}

constinit std::uint64_t current_hook_generation = 0;
// Require `std::mutex` to be trivially destructible so no `__cxa_atexit`
// destructor is registered and `original_functions_mutex` remains valid during
// process shutdown (for example, when `_dl_fini` invokes `dlclose()` after
// static destructors run). If a future standard library makes `std::mutex`
// non-trivially destructible, replace this with a non-destructed wrapper.
static_assert(std::is_trivially_destructible_v<std::mutex>);
// Protects `OriginalFunctionsMap()` and `current_hook_generation`.
// Pure leaf lock: acquired inside `dl_iterate_phdr()` callbacks while glibc's
// `dl_load_write_lock` is held, so nothing may acquire another mutex or call
// any dynamic-linker function (`dl_iterate_phdr`, `dlopen`, `dlmopen`,
// `dlclose`, `dlsym`, `dladdr`, `dladdr1`) while holding this mutex.
constinit std::mutex original_functions_mutex;

#if defined(__GLIBC__) && defined(__LP64__)
// Matches the fixed 96-byte public ABI of glibc >= 2.35 `struct dl_find_object`
// (`<dlfcn.h>` on LP64 targets, where `DLFO_STRUCT_HAS_EH_DBASE` and
// `DLFO_STRUCT_HAS_EH_COUNT` are 0). Declared locally so builds targeting an
// older glibc sysroot can still query `_dl_find_object()` opportunistically at
// runtime via `dlsym()`.
struct GlibcDlFindObject {
  unsigned long long dlfo_flags;
  void* dlfo_map_start;
  void* dlfo_map_end;
  struct link_map* dlfo_link_map;
  void* dlfo_eh_frame;
  void* dlfo_sframe;
  unsigned long long dlfo_reserved[6];
};
static_assert(sizeof(GlibcDlFindObject) == 96);
using DlFindObjectFn = int(void* address, GlibcDlFindObject* result);
constinit std::atomic<DlFindObjectFn*> dl_find_object_fn{nullptr};
static_assert(std::atomic<DlFindObjectFn*>::is_always_lock_free);
#endif

thread_local int plthook_operation_depth = 0;

struct ScopedPlthookOperation {
  ScopedPlthookOperation() { ++plthook_operation_depth; }
  ~ScopedPlthookOperation() { --plthook_operation_depth; }
  ScopedPlthookOperation(const ScopedPlthookOperation&) = delete;
  ScopedPlthookOperation& operator=(const ScopedPlthookOperation&) = delete;
};

// Returns the runtime start address (`dlpi_addr + p_vaddr`) of `info`'s first
// non-empty `PT_LOAD` segment (`dl_iterate_phdr(3)`). Unlike raw `dlpi_addr`
// (which can be 0 for multiple objects at once: non-PIE `ET_EXEC`, prelinked
// DSOs, and `--image-base` DSOs mapped at their preferred address), mapped
// `PT_LOAD` segments of simultaneously loaded objects are strictly disjoint.
LoadedLibraryId GetLoadedLibraryId(const struct dl_phdr_info* info) {
  for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
    const ElfW(Phdr) & phdr = info->dlpi_phdr[i];
    if (phdr.p_type == PT_LOAD && phdr.p_memsz > 0) {
      return static_cast<LoadedLibraryId>(info->dlpi_addr + phdr.p_vaddr);
    }
  }
  return static_cast<LoadedLibraryId>(info->dlpi_addr);
}

// linux-vdso is a kernel-injected virtual dynamic shared object used to
// accelerate certain syscalls. It does not use standard PLT/GOT mechanisms, so
// we cannot and do not need to hook it. See
// https://man7.org/linux/man-pages/man7/vdso.7.html
bool IsVdso(const struct dl_phdr_info* info, std::string_view libname) {
  // Compare `AT_SYSINFO_EHDR` (the runtime address of the vDSO ELF header) to
  // `GetLoadedLibraryId(info)` (`dlpi_addr + p_vaddr`) rather than the raw
  // `dlpi_addr` slide: this handles vDSOs with a non-zero base `p_vaddr` and
  // cannot collide with a `--image-base` DSO whose slide happens to match.
  static const LoadedLibraryId kVdsoId =
      static_cast<LoadedLibraryId>(getauxval(AT_SYSINFO_EHDR));
  if (kVdsoId != 0 && GetLoadedLibraryId(info) == kVdsoId) {
    return true;
  }
  return libname == "linux-vdso.so.1" || libname == "linux-gate.so.1";
}

// Checks if the GOT slot at `slot` falls within a readable `PT_LOAD` segment
// (`[dlpi_addr + p_vaddr, dlpi_addr + p_vaddr + p_memsz)`) of `info`.
bool IsSlotInLoadedSegments(const struct dl_phdr_info* info, void** slot) {
  const auto slot_addr = reinterpret_cast<std::uintptr_t>(slot);
  if (sizeof(void*) > UINTPTR_MAX - slot_addr) {
    return false;
  }
  const std::uintptr_t slot_end = slot_addr + sizeof(void*);
  for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
    const ElfW(Phdr) & phdr = info->dlpi_phdr[i];
    if (phdr.p_type != PT_LOAD || (phdr.p_flags & PF_R) == 0) {
      continue;
    }
    const std::uintptr_t start = info->dlpi_addr + phdr.p_vaddr;
    if (phdr.p_memsz > UINTPTR_MAX - start) {
      continue;
    }
    if (slot_addr >= start && slot_end <= start + phdr.p_memsz) {
      return true;
    }
  }
  return false;
}

// Returns true if `dynamic_section` contains a relocation table (`DT_JMPREL` or
// `DT_RELA`/`DT_REL`) that `plthook` inspects. Data-only or `DT_RELR`-only DSOs
// lack both and have no GOT/PLT function entries to hook.
bool HasPlthookRelocationTable(const ElfW(Dyn) * dynamic_section) {
#if defined(__i386__) || (defined(__arm__) && !defined(__aarch64__))
  constexpr ElfW(Sxword) kPlthookDtRel = DT_REL;
#else
  constexpr ElfW(Sxword) kPlthookDtRel = DT_RELA;
#endif
  for (const ElfW(Dyn)* dyn = dynamic_section; dyn->d_tag != DT_NULL; ++dyn) {
    if (dyn->d_tag == DT_JMPREL || dyn->d_tag == kPlthookDtRel) {
      return true;
    }
  }
  return false;
}

enum class OpenPlthookResult {
  kOk,
  // The object has no GOT/PLT entries ready to hook (e.g., a pure-data DSO
  // without `DT_JMPREL`/`DT_REL(A)`, or an object still mid-relocation in an
  // unintercepted concurrent loader call).
  kSkip,
  kError,
};

// Opens `plthook_out` for `info` from inside a `dl_iterate_phdr()` callback
// without acquiring glibc's `dl_load_lock`.
//
// In glibc, `dlopen()` and `dlclose()` acquire `dl_load_lock` first and
// `dl_load_write_lock` second, whereas `dl_iterate_phdr()` holds
// `dl_load_write_lock` while invoking its callback. Calling `dladdr1()`,
// `dlopen()`, or `dlsym()` inside the callback would acquire `dl_load_lock` and
// AB-BA deadlock against a concurrent `dlopen()` or `dlclose()`.
// - Lock definitions and ordering:
//   https://sourceware.org/git/?p=glibc.git;a=blob;f=sysdeps/generic/ldsodefs.h
//   https://sourceware.org/git/?p=glibc.git;a=blob;f=elf/dl-open.c
//   https://sourceware.org/git/?p=glibc.git;a=blob;f=elf/dl-close.c
//   https://sourceware.org/git/?p=glibc.git;a=blob;f=elf/dl-iteratephdr.c
//   https://sourceware.org/git/?p=glibc.git;a=blob;f=elf/dl-addr.c
//
// Instead, we walk `_r_debug.r_map` directly to locate `struct link_map*` for
// `info`. Holding `dl_load_write_lock` keeps the default-namespace link-map
// list stable throughout the callback. See the glibc manual on `_r_debug` and
// `struct link_map`:
//   https://sourceware.org/glibc/manual/latest/html_node/Dynamic-Linker-Introspection.html
//
// We then pass that `link_map*` to `plthook_open_by_handle()`, which calls
// `dlinfo(..., RTLD_DI_LINKMAP, ...)`. In glibc's `dlinfo_doit()`,
// `RTLD_DI_LINKMAP` returns the `link_map*` directly without acquiring
// `dl_load_lock`:
//   https://man7.org/linux/man-pages/man3/dlinfo.3.html
//   https://sourceware.org/git/?p=glibc.git;a=blob;f=dlfcn/dlinfo.c
OpenPlthookResult OpenPlthookForLibrary(const struct dl_phdr_info* info,
                                        bool skip_if_unrelocated,
                                        plthook_t** plthook_out,
                                        const char** error_out) {
  const ElfW(Dyn)* dynamic_section = nullptr;
  for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
    const ElfW(Phdr) & phdr = info->dlpi_phdr[i];
    if (phdr.p_type == PT_DYNAMIC) {
      dynamic_section =
          reinterpret_cast<const ElfW(Dyn)*>(info->dlpi_addr + phdr.p_vaddr);
      break;
    }
  }
  if (dynamic_section == nullptr) {
    return OpenPlthookResult::kSkip;
  }

  struct link_map* lmap = nullptr;
  for (struct link_map* lm = _r_debug.r_map; lm != nullptr; lm = lm->l_next) {
    if (lm->l_ld == dynamic_section && lm->l_addr == info->dlpi_addr) {
      lmap = lm;
      break;
    }
  }
  if (lmap == nullptr) {
    if (error_out != nullptr) {
      *error_out = "could not locate link_map for loaded object";
    }
    return OpenPlthookResult::kError;
  }
#if defined(__GLIBC__) && defined(__LP64__)
  // On glibc >= 2.35, `_dl_find_object()` is thread-safe and async-signal-safe
  // (lock-free), so it can be called inside `dl_iterate_phdr()` without
  // acquiring `dl_load_lock`:
  //   https://sourceware.org/glibc/manual/latest/html_node/Dynamic-Linker-Introspection.html
  //   https://sourceware.org/git/?p=glibc.git;a=blob;f=elf/dl-find_object.c
  //
  // Glibc registers a newly loaded object with `_dl_find_object()` only after
  // `_dl_relocate_object()` and `_dl_protect_relro()` finish (see
  // `elf/dl-open.c`). Checking `dlfo_link_map == lmap` skips any object still
  // mid-relocation in an unintercepted concurrent loader call (such as a
  // pre-install `dlopen()` or glibc-internal `__libc_dlopen_mode()`), avoiding
  // reading uninitialized GOT entries or racing with `PT_GNU_RELRO` page
  // protection.
  if (skip_if_unrelocated) {
    if (DlFindObjectFn* find_obj =
            dl_find_object_fn.load(std::memory_order_acquire);
        find_obj != nullptr) {
      GlibcDlFindObject dlfo{};
      void* seg_addr = reinterpret_cast<void*>(GetLoadedLibraryId(info));
      if (find_obj(seg_addr, &dlfo) != 0 || dlfo.dlfo_link_map != lmap) {
        return OpenPlthookResult::kSkip;
      }
    }
  }
#endif
  if (!HasPlthookRelocationTable(lmap->l_ld)) {
    return OpenPlthookResult::kSkip;
  }

  int status = (lmap == _r_debug.r_map)
                   ? plthook_open(plthook_out, nullptr)
                   : plthook_open_by_handle(plthook_out, lmap);
  if (status != 0) {
    if (error_out != nullptr) {
      *error_out = plthook_error();
    }
    return OpenPlthookResult::kError;
  }
  return OpenPlthookResult::kOk;
}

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

// Returns true if `info` is still the same hooked library mapping recorded in
// `state`, rather than a newly loaded library mapped at the same
// `LoadedLibraryId` after `dlclose()` unmapped the previous one.
bool IsSameHookedLibrary(const struct dl_phdr_info* info,
                         std::string_view libname,
                         const HookedLibraryState& state) {
  if (state.libname != libname || state.hooked_slots.empty()) {
    return false;
  }
  const HookedGotSlot& witness = state.hooked_slots.front();
  if (witness.got_slot == nullptr ||
      !IsSlotInLoadedSegments(info, witness.got_slot)) {
    return false;
  }
  // Copy the bytes at `witness.got_slot` via `memcpy` rather than
  // dereferencing the `void**` directly. `IsSlotInLoadedSegments()` verified
  // that the address lies within a readable `PT_LOAD` segment of `info`, but if
  // a replacement library was mapped at the same address and path, the memory
  // at that offset may hold unrelated data or code rather than a `void*` GOT
  // entry.
  void* current_value = nullptr;
  std::memcpy(&current_value, witness.got_slot, sizeof(current_value));
  return current_value == witness.hook_func;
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
  if (IsVdso(info, libname_str)) {
    return 0;
  }

  const auto* targets = static_cast<const std::span<const HookTarget>*>(data);
  if (targets == nullptr) {
    return 0;
  }

  const LoadedLibraryId library_id = GetLoadedLibraryId(info);
  {
    std::lock_guard<std::mutex> lock(original_functions_mutex);
    auto& map = OriginalFunctionsMap();
    auto it = map.find(library_id);
    if (it != map.end()) {
      if (IsSameHookedLibrary(info, libname_str, it->second)) {
        // The same library was loaded already and didn't change since then.
        // Nothing to do.
        return 0;
      }
      // The previous library at `library_id` was unmapped and replaced at the
      // same address. Drop its stale metadata before inspecting the new one.
      map.erase(it);
    }
  }

  plthook_t* plthook = nullptr;

  const char* open_error = "";
  switch (OpenPlthookForLibrary(info, /*skip_if_unrelocated=*/true, &plthook,
                                &open_error)) {
    case OpenPlthookResult::kOk:
      break;
    case OpenPlthookResult::kSkip:
      return 0;
    case OpenPlthookResult::kError:
      RtSafeLog("plthook_open failed for ",
                libname_str.empty() ? "main executable" : libname_str.c_str(),
                ": ", open_error);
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
    HookedLibraryState& state = OriginalFunctionsMap()[library_id];
    if (state.hooked_slots.empty()) {
      state.libname = libname_str;
      state.generation = ++current_hook_generation;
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

// Records each mapped library's ID so pruning can discard unloaded mappings.
int CollectLoadedLibrariesCallback(struct dl_phdr_info* info, size_t size,
                                   void* data) {
  const char* libname = info->dlpi_name;
  std::string_view libname_view = libname ? libname : "";
  if (IsVdso(info, libname_view)) {
    return 0;
  }
  auto* loaded_libraries =
      static_cast<std::unordered_set<LoadedLibraryId>*>(data);
  loaded_libraries->insert(GetLoadedLibraryId(info));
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
  if (IsVdso(info, libname_str)) {
    return 0;
  }

  const LoadedLibraryId library_id = GetLoadedLibraryId(info);
  std::vector<HookedGotSlot> saved_slots;
  {
    std::lock_guard<std::mutex> map_lock(original_functions_mutex);
    auto& map = OriginalFunctionsMap();
    auto lib_it = map.find(library_id);
    if (lib_it == map.end() || lib_it->second.hooked_slots.empty() ||
        !IsSameHookedLibrary(info, libname_str, lib_it->second)) {
      // Skip libraries we never hooked, including any library newly mapped at
      // an unloaded library's `library_id` before pruning could run.
      return 0;
    }
    saved_slots = lib_it->second.hooked_slots;
  }

  plthook_t* plthook = nullptr;
  const char* open_error = "";
  switch (OpenPlthookForLibrary(info, /*skip_if_unrelocated=*/false, &plthook,
                                &open_error)) {
    case OpenPlthookResult::kOk:
      break;
    case OpenPlthookResult::kSkip:
      RtSafeLog("Previously hooked library ",
                libname_str.empty() ? "main executable" : libname_str.c_str(),
                " unexpectedly has no hookable relocation table during "
                "unhook.");
      std::abort();
    case OpenPlthookResult::kError:
      RtSafeLog("plthook_open failed for ",
                libname_str.empty() ? "main executable" : libname_str.c_str(),
                ": ", open_error);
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
      // `OriginalFunctionsMap()` would leave stale GOT hooks behind.
      std::abort();
    }
  }

  plthook_close(plthook);
  return 0;
}

}  // namespace

bool IsInPlthookOperation() { return plthook_operation_depth > 0; }

void InitDynamicGotHookHelpers() {
#if defined(__GLIBC__) && defined(__LP64__)
  // Dynamically look up glibc >= 2.35's `_dl_find_object()` so binaries built
  // against an older glibc sysroot can still use it when running on a newer
  // glibc. Once published into `dl_find_object_fn`, `OpenPlthookForLibrary()`
  // can call it lock-free inside `dl_iterate_phdr()` to skip objects still
  // mid-relocation in unintercepted concurrent loader calls.
  auto* fn = reinterpret_cast<DlFindObjectFn*>(
      ::dlsym(RTLD_DEFAULT, "_dl_find_object"));
  if (fn != nullptr) {
    dl_find_object_fn.store(fn, std::memory_order_release);
  } else {
    // Clear the missing-symbol error on glibc < 2.35 so caller `dlerror()`
    // state is not polluted.
    (void)::dlerror();
  }
#endif
}

void* FindMainExecutableGotTarget(const char* symbol_name,
                                  void* excluded_target) {
  ScopedPlthookOperation op_guard;
  plthook_t* plthook = nullptr;
  if (plthook_open(&plthook, nullptr) != 0) {
    return nullptr;
  }
  void* target = nullptr;
  unsigned int pos = 0;
  const char* name = nullptr;
  void** got_slot = nullptr;
  while (plthook_enum(plthook, &pos, &name, &got_slot) == 0) {
    if (!SymbolNameMatches(name, symbol_name) || got_slot == nullptr) {
      continue;
    }
    void* candidate = *got_slot;
    if (candidate != nullptr && candidate != excluded_target) {
      target = candidate;
      break;
    }
  }
  plthook_close(plthook);
  return target;
}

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

void PruneUnloadedDynamicGotHooks() {
  ScopedPlthookOperation op_guard;
  std::uint64_t snapshot_generation = 0;
  {
    std::lock_guard<std::mutex> lock(original_functions_mutex);
    snapshot_generation = current_hook_generation;
  }

  std::unordered_set<LoadedLibraryId> loaded_libraries;
  if (dl_iterate_phdr(CollectLoadedLibrariesCallback, &loaded_libraries) != 0) {
    return;
  }

  std::lock_guard<std::mutex> lock(original_functions_mutex);
  auto& map = OriginalFunctionsMap();
  for (auto it = map.begin(); it != map.end();) {
    // Skip entries added or refreshed concurrently after `snapshot_generation`
    // so we never prune a library loaded after our `dl_iterate_phdr` pass.
    if (it->second.generation <= snapshot_generation &&
        !loaded_libraries.contains(it->first)) {
      it = map.erase(it);
    } else {
      ++it;
    }
  }
}

void UninstallDynamicGotHooks() {
  ScopedPlthookOperation op_guard;
  auto dl_iterate_result [[maybe_unused]] =
      dl_iterate_phdr(UnhookLibraryCallback, nullptr);
  {
    std::lock_guard<std::mutex> lock(original_functions_mutex);
    OriginalFunctionsMap().clear();
  }
  RtSafeLog("Custom GOT hooks successfully removed.");
}

}  // namespace intrinsic::icon
