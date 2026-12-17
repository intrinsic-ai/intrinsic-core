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

#include "intrinsic/icon/utils/malloc_guard.h"

#include <dlfcn.h>
#include <elf.h>
#include <execinfo.h>
#include <link.h>
#include <pthread.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

#include "intrinsic/icon/utils/log.h"
#include "intrinsic/icon/utils/realtime_stack_trace.h"
#include "malloc_guard_plthook_elf.h"

#if defined(__has_feature)
#if __has_feature(realtime_sanitizer)
#define MALLOC_GUARD_HAS_RTSAN 1
#endif
#endif

#if MALLOC_GUARD_HAS_RTSAN
#include <sanitizer/rtsan_interface.h>

extern "C" {
// Exported by compiler-rt's RTSan runtime (injected by Clang for
// `[[clang::nonblocking]]`), not declared in `<sanitizer/rtsan_interface.h>`.
void __rtsan_realtime_enter();
void __rtsan_realtime_exit();
}
#endif

namespace intrinsic::icon {
namespace {
// Convenience wrappers to keep the rest of the file as clear of preprocessor
// directives as possible.

void RtSanRealtimeEnter() {
#if MALLOC_GUARD_HAS_RTSAN
  __rtsan_realtime_enter();
#endif
}
void RtSanRealtimeExit() {
#if MALLOC_GUARD_HAS_RTSAN
  __rtsan_realtime_enter();
#endif
}
void RtSanEnable() {
#if MALLOC_GUARD_HAS_RTSAN
  __rtsan_enable();
#endif
}
void RtSanDisable() {
#if MALLOC_GUARD_HAS_RTSAN
  __rtsan_disable();
#endif
}

void* MallocGuardInterceptMalloc(std::size_t size);
void* MallocGuardInterceptCalloc(std::size_t num, std::size_t size);
void* MallocGuardInterceptRealloc(void* ptr, std::size_t new_size);
void MallocGuardInterceptFree(void* ptr);
int MallocGuardInterceptPosixMemalign(void** memptr, std::size_t alignment,
                                      std::size_t size);
void* MallocGuardInterceptDlopen(const char*, int);
void* MallocGuardInterceptDlmopen(Lmid_t, const char*, int);
int MallocGuardInterceptDlclose(void*);

using MallocFn = void*(std::size_t size);
using CallocFn = void*(std::size_t num, std::size_t size);
using ReallocFn = void*(void* ptr, std::size_t new_size);
using FreeFn = void(void* ptr);
using PosixMemalignFn = int(void** memptr, std::size_t alignment,
                            std::size_t size);

using DlopenFn = void*(const char*, int);
using DlmopenFn = void*(Lmid_t, const char*, int);
using DlcloseFn = int(void*);

constexpr std::size_t SaturatingMul(std::size_t a, std::size_t b) {
  if (b != 0 && a > std::numeric_limits<std::size_t>::max() / b) {
    return std::numeric_limits<std::size_t>::max();
  }
  return a * b;
}

template <typename Fn>
struct ResolvedSymbol {
  std::atomic<Fn*> real_fn{nullptr};
  // Address of the main executable's canonical Procedure Linkage Table (PLT)
  // stub for this symbol, or nullptr if none exists. A "canonical PLT stub"
  // exists when an entry in the symbol table has its section header set to
  // `SHN_UNDEF`, but still has a value. That value points to the PLT entry for
  // the function, rather than the function body itself. The linker creates such
  // entries in some situations to ensure pointer equality comparisons on a
  // function address work as expected, even in the presence of dynamic linking.
  //
  // See the System V ABI Processor Supplement for AMD64 [1] for  more
  // information about this mechanism, and the Global Offset Table (GOT) and PLT
  // in general, particularly the section "Function Addresses".
  //
  // tl;dr:
  // Sometimes a pointer to a function does not point to the function itself,
  // but to its PLT entry. We need to take this into account when hooking
  // functions, and take care not to call that PLT entry like a function, so we
  // save the pointer.
  //
  // [1]:
  // https://gitlab.com/x86-psABIs/x86-64-ABI/-/jobs/artifacts/master/raw/x86-64-ABI/abi.pdf?job=build
  std::atomic<void*> canonical_plt_stub{nullptr};
};

constinit ResolvedSymbol<MallocFn> real_malloc;
constinit ResolvedSymbol<CallocFn> real_calloc;
constinit ResolvedSymbol<ReallocFn> real_realloc;
constinit ResolvedSymbol<PosixMemalignFn> real_posix_memalign;
constinit ResolvedSymbol<FreeFn> real_free;
constinit ResolvedSymbol<DlopenFn> real_dlopen;
constinit ResolvedSymbol<DlmopenFn> real_dlmopen;
constinit ResolvedSymbol<DlcloseFn> real_dlclose;
static_assert(std::atomic<void*>::is_always_lock_free);
static_assert(std::atomic<MallocFn*>::is_always_lock_free);
static_assert(std::atomic<CallocFn*>::is_always_lock_free);
static_assert(std::atomic<ReallocFn*>::is_always_lock_free);
static_assert(std::atomic<PosixMemalignFn*>::is_always_lock_free);
static_assert(std::atomic<FreeFn*>::is_always_lock_free);
static_assert(std::atomic<DlopenFn*>::is_always_lock_free);
static_assert(std::atomic<DlmopenFn*>::is_always_lock_free);
static_assert(std::atomic<DlcloseFn*>::is_always_lock_free);

constexpr const char* kAllocatorSymbols[] = {"malloc", "calloc", "realloc",
                                             "free", "posix_memalign"};

#if defined(__has_feature)
#define INTRINSIC_HAS_SANITIZER                                           \
  (__has_feature(address_sanitizer) || __has_feature(memory_sanitizer) || \
   __has_feature(thread_sanitizer))
#else
#define INTRINSIC_HAS_SANITIZER 0
#endif

// ASan, MSan and TSan replace the allocator, which conflicts with the malloc
// hooks, so `MallocGuard` is a no-op when used with them.
#if defined(ADDRESS_SANITIZER) || defined(__SANITIZE_ADDRESS__) || \
    defined(MEMORY_SANITIZER) || defined(__SANITIZE_MEMORY__) ||   \
    defined(THREAD_SANITIZER) || defined(__SANITIZE_THREAD__) ||   \
    INTRINSIC_HAS_SANITIZER
constexpr bool kMallocGuardDisabledByAllocatorSanitizer = true;
#else
constexpr bool kMallocGuardDisabledByAllocatorSanitizer = false;
#endif

#undef INTRINSIC_HAS_SANITIZER

// File-scope `constinit std::mutex` globals below are used by GOT interceptors
// that may remain active during process shutdown (for example, when `_dl_fini`
// invokes `dlclose()` after static destructors run). Require `std::mutex` to
// be trivially destructible so no `__cxa_atexit` destructor is registered and
// these mutexes remain valid until process exit. If a future standard library
// makes `std::mutex` non-trivially destructible, replace these globals with a
// non-destructed wrapper (such as placement `new` into static storage or a
// `pthread_mutex_t` wrapper).
static_assert(std::is_trivially_destructible_v<std::mutex>);

// Count of how many times the malloc guard was enabled. Decreased when it was
// disabled again.
volatile std::atomic_int malloc_guard_install_counter = 0;
static_assert(std::atomic_int::is_always_lock_free);
// Mutex to protect concurrent enabling/disabling and GOT synchronization of
// MallocGuard. Never call `dlopen`/`dlmopen`/`dlclose`/`dlsym`/`dladdr` while
// holding this mutex (see lock-order comment on `dl_operation_mutex`).
constinit std::mutex malloc_guard_install_counter_mutex;

// The global malloc guard reaction that is used when no thread local reaction
// is set.
volatile std::atomic<MallocGuardReaction> global_malloc_guard_reaction =
    MallocGuardReaction::kLog;
static_assert(std::atomic<MallocGuardReaction>::is_always_lock_free);
// Thread local malloc guard reaction that takes precedence over the global
// reaction, but is optional.
thread_local std::optional<MallocGuardReaction>
    thread_local_malloc_guard_reaction = {};

// Custom callback storage
constinit std::mutex global_malloc_guard_callback_mutex;
constinit MallocGuardCallback global_malloc_guard_callback = nullptr;
thread_local constinit MallocGuardCallback thread_local_malloc_guard_callback =
    nullptr;

// Keeps count how many MallocGuards were instantiated in a single thread.
// This variable needs to be an atomic. Otherwise, it can happen that the
// counter value is read before it is written in the malloc hook (maybe because
// the malloc function is exchanged at link time?). This issues occurred in one
// of the checks of the `CheckMallocHandlerInstalled()` function.
std::atomic_int64_t thread_local local_malloc_guard_counter = 0;
static_assert(std::atomic_int64_t::is_always_lock_free);

thread_local std::atomic_int64_t local_ignore_counter = 0;

MallocGuardViolations& GetThreadLocalMallocViolationsPrivate() {
  static thread_local MallocGuardViolations malloc_guard_violations = {};
  return malloc_guard_violations;
}
constexpr size_t kMaxPosixThreadNameLen = 16;

std::array<char, kMaxPosixThreadNameLen> GetNameOfCurrentThread() {
  std::array<char, kMaxPosixThreadNameLen> buf{};
  int res =
      pthread_getname_np(pthread_self(), buf.data(), kMaxPosixThreadNameLen);
  if (res != 0) {
    buf[0] = '\0';
  }
  return buf;
}

thread_local int in_malloc_hook = 0;
struct ScopedInMallocHook {
  ScopedInMallocHook() { ++in_malloc_hook; }
  ~ScopedInMallocHook() { --in_malloc_hook; }
  ScopedInMallocHook(const ScopedInMallocHook&) = delete;
  ScopedInMallocHook& operator=(const ScopedInMallocHook&) = delete;
};
bool IsInMallocHook() { return in_malloc_hook > 0; }

constexpr std::size_t kFallbackBufferAlignment = alignof(std::max_align_t);
alignas(kFallbackBufferAlignment) static char calloc_fallback_buffer[1024];
static std::atomic<std::size_t> calloc_fallback_pos{0};
static_assert(std::atomic<std::size_t>::is_always_lock_free);

// Allocates `size` zero-initialized bytes with fundamental alignment from
// `calloc_fallback_buffer`. Used to break infinite recursion when `dlsym()`
// allocates memory while resolving the real `malloc` or `calloc`. Aborts if the
// buffer is exhausted.
void* AllocateFromFallbackBuffer(std::size_t size, const char* caller_name) {
  constexpr std::size_t kAlignMask = kFallbackBufferAlignment - 1;
  static_assert((kFallbackBufferAlignment & kAlignMask) == 0,
                "Alignment must be a power of two.");
  static_assert(sizeof(calloc_fallback_buffer) % kFallbackBufferAlignment == 0);
  if (size > sizeof(calloc_fallback_buffer)) {
    RtSafeLog(caller_name, " fallback buffer exhausted.");
    std::abort();
  }
  // Reserve at least one alignment granule so a zero-size request still returns
  // a unique, aligned pointer strictly inside `calloc_fallback_buffer` (which
  // `MallocGuardInterceptFree()` recognizes and ignores).
  const std::size_t aligned_size = (size == 0)
                                       ? kFallbackBufferAlignment
                                       : ((size + kAlignMask) & ~kAlignMask);
  const std::size_t current_pos =
      calloc_fallback_pos.fetch_add(aligned_size, std::memory_order_relaxed);
  if (current_pos > sizeof(calloc_fallback_buffer) ||
      aligned_size > sizeof(calloc_fallback_buffer) - current_pos) {
    RtSafeLog(caller_name, " fallback buffer exhausted.");
    std::abort();
  }
  return calloc_fallback_buffer + current_pos;
}

// Resolves `symbol_name` to its active global implementation.
// - Falls back to `RTLD_NEXT` if `RTLD_DEFAULT` resolves to `interceptor`.
// - If `RTLD_DEFAULT` returns a canonical PLT stub, records the stub in
//   `*canonical_plt_out` and resolves the real implementation from the main
//   executable's GOT slot (falling back to `RTLD_NEXT`). Without this, we'd run
//   into two problems:
//   - Our interceptor function would call the stub, which would resolve to our
//     interceptor, which would call the stub, ...
//   - We would not be able to find and hook shared-library `R_*_JUMP_SLOT`
//     entries (which point to the real implementation rather than the canonical
//     stub), but falsely count the library as using "custom allocators".
// For more information on "canonical PLT stubs", see "Function Addresses" in
// the System V ABI Processor Supplement for AMD64:
// https://gitlab.com/x86-psABIs/x86-64-ABI/-/jobs/artifacts/master/raw/x86-64-ABI/abi.pdf?job=build
template <typename Fn>
  requires std::is_function_v<Fn>
Fn* ResolveRealSymbol(const char* symbol_name, Fn* interceptor,
                      void** canonical_plt_out = nullptr) {
  // Clear `canonical_plt_out`
  if (canonical_plt_out != nullptr) {
    *canonical_plt_out = nullptr;
  }
  // 1. Look up `symbol_name`.
  void* raw = ::dlsym(RTLD_DEFAULT, symbol_name);

  if (raw == reinterpret_cast<void*>(interceptor)) {
    // 2. If the result of  `dlsym(RTLD_DEFAULT, symbol_name)` is the same as
    //    `interceptor`, it can't be the "real" implementation. Keep going and
    //    try `RTLD_NEXT`.
    raw = ::dlsym(RTLD_NEXT, symbol_name);
  }
  if (raw != nullptr) {
    // 3. Inspect the ELF symbol table entry for `raw`. If
    //    `st_shndx == SHN_UNDEF`, then `raw` doesn't point to the actual
    //    function body but to its PLT entry (see documentation in
    //    `ResolvedSymbol`). Record the stub so later custom-allocator selection
    //    can recognize `R_*_GLOB_DAT` entries in shared libraries that point to
    //    it as the default allocator, then follow the main executable's GOT
    //    slot (or `RTLD_NEXT`) to obtain the true implementation.
    Dl_info dl_info{};
    const ElfW(Sym)* sym = nullptr;
    if (::dladdr1(raw, &dl_info,
                  reinterpret_cast<void**>(const_cast<ElfW(Sym)**>(&sym)),
                  RTLD_DL_SYMENT) != 0 &&
        sym != nullptr && sym->st_shndx == SHN_UNDEF) {
      if (canonical_plt_out != nullptr) {
        *canonical_plt_out = raw;
      }
      void* main_target =
          FindMainExecutableGotTarget(symbol_name, /*excluded_target=*/raw);
      if (main_target != nullptr && main_target != raw &&
          main_target != reinterpret_cast<void*>(interceptor)) {
        raw = main_target;
      } else {
        raw = ::dlsym(RTLD_NEXT, symbol_name);
      }
    }
  }
  if (raw == nullptr) {
    RtSafeLog("Could not find symbol for ", symbol_name, ".");
    std::abort();
  }
  return reinterpret_cast<Fn*>(raw);
}

// Returns the cached real function pointer for `symbol`, lazily resolving and
// publishing both `real_fn` and `canonical_plt_stub` on first use. Must be
// called only where `dlsym()` and `dladdr1()` are safe to invoke (outside
// `dl_iterate_phdr()` and without holding
// `malloc_guard_install_counter_mutex`).
template <typename Fn>
Fn* EnsureRealSymbolResolved(ResolvedSymbol<Fn>& symbol,
                             const char* symbol_name, Fn* interceptor) {
  Fn* func = symbol.real_fn.load(std::memory_order_acquire);
  if (func == nullptr) [[unlikely]] {
    void* canonical_stub = nullptr;
    func = ResolveRealSymbol(symbol_name, interceptor, &canonical_stub);
    symbol.canonical_plt_stub.store(canonical_stub, std::memory_order_release);
    symbol.real_fn.store(func, std::memory_order_release);
  }
  return func;
}

using RealSymbolResolver = void(const char* symbol_name);

// Combines a `HookTarget` with its one-time symbol resolver so the hooked
// target table and `PreResolveRealFunctions()` share a single source of truth.
struct ManagedHookTarget {
  HookTarget hook_target;
  RealSymbolResolver* resolve_real_symbol;
};

template <typename Fn, ResolvedSymbol<Fn>& kRealSymbol, Fn* kInterceptor>
  requires std::is_function_v<Fn>
ManagedHookTarget MakeStaticHookTarget(const char* name) {
  return ManagedHookTarget{
      .hook_target =
          HookTarget{
              .name = name,
              .hook_func = reinterpret_cast<void*>(kInterceptor),
          },
      .resolve_real_symbol =
          [](const char* symbol_name) {
            auto result [[maybe_unused]] = EnsureRealSymbolResolved(
                kRealSymbol, symbol_name, kInterceptor);
          },
  };
}

const std::array kManagedTargets = {
    MakeStaticHookTarget<MallocFn, real_malloc, &MallocGuardInterceptMalloc>(
        "malloc"),
    MakeStaticHookTarget<CallocFn, real_calloc, &MallocGuardInterceptCalloc>(
        "calloc"),
    MakeStaticHookTarget<ReallocFn, real_realloc, &MallocGuardInterceptRealloc>(
        "realloc"),
    MakeStaticHookTarget<FreeFn, real_free, &MallocGuardInterceptFree>("free"),
    MakeStaticHookTarget<PosixMemalignFn, real_posix_memalign,
                         &MallocGuardInterceptPosixMemalign>("posix_memalign"),
    MakeStaticHookTarget<DlopenFn, real_dlopen, &MallocGuardInterceptDlopen>(
        "dlopen"),
    MakeStaticHookTarget<DlmopenFn, real_dlmopen, &MallocGuardInterceptDlmopen>(
        "dlmopen"),
    MakeStaticHookTarget<DlcloseFn, real_dlclose, &MallocGuardInterceptDlclose>(
        "dlclose"),
};

const std::array<HookTarget, kManagedTargets.size()> kTargets = []() {
  std::array<HookTarget, kManagedTargets.size()> targets{};
  for (std::size_t i = 0; i < kManagedTargets.size(); ++i) {
    targets[i] = kManagedTargets[i].hook_target;
  }
  return targets;
}();

// Eagerly resolves every cached global target once, before acquiring
// `malloc_guard_install_counter_mutex` or installing GOT hooks. This ensures:
// - Neither `dl_iterate_phdr()` callbacks nor code holding
//   `malloc_guard_install_counter_mutex` ever calls `dlsym()`/`dladdr1()`
//   (avoiding lock-order inversions against glibc's `dl_load_lock`).
// - The first post-install call to an allocator function on a real-time thread
//   never pays a lazy `dlsym()` lookup.
void PreResolveRealFunctions() {
  for (const auto& managed_target : kManagedTargets) {
    managed_target.resolve_real_symbol(managed_target.hook_target.name);
  }
}

// malloc handler
void* MallocGuardInterceptMalloc(std::size_t size) {
  static thread_local bool malloc_in_init = false;

  MallocFn* func = real_malloc.real_fn.load(std::memory_order_acquire);
  if (!func) [[unlikely]] {
    // Fallback if `dlsym()` ever triggers an intercepted allocation before
    // `real_malloc` is populated.
    if (malloc_in_init) {
      return AllocateFromFallbackBuffer(size, "malloc");
    }
    malloc_in_init = true;
    void* canonical_stub = nullptr;
    func = ResolveRealSymbol("malloc", &MallocGuardInterceptMalloc,
                             &canonical_stub);
    malloc_in_init = false;
    real_malloc.canonical_plt_stub.store(canonical_stub,
                                         std::memory_order_release);
    real_malloc.real_fn.store(func, std::memory_order_release);
  }

  if (AreMallocGuardHooksInstalled() && MallocGuard::IsMallocGuarded())
      [[unlikely]] {
    ReportAllocation(size);
  }
  ScopedMallocGuardIgnore ignore;
  return func(size);
}

// realloc handler
void* MallocGuardInterceptRealloc(void* ptr, std::size_t size) {
  ReallocFn* func = EnsureRealSymbolResolved(real_realloc, "realloc",
                                             &MallocGuardInterceptRealloc);
  if (AreMallocGuardHooksInstalled() && MallocGuard::IsMallocGuarded())
      [[unlikely]] {
    ReportAllocation(size);
  }
  ScopedMallocGuardIgnore ignore;
  return func(ptr, size);
}

// posix_memalign handler
int MallocGuardInterceptPosixMemalign(void** memptr, size_t alignment,
                                      size_t size) {
  PosixMemalignFn* func =
      EnsureRealSymbolResolved(real_posix_memalign, "posix_memalign",
                               &MallocGuardInterceptPosixMemalign);
  if (AreMallocGuardHooksInstalled() && MallocGuard::IsMallocGuarded())
      [[unlikely]] {
    ReportAllocation(size);
  }
  ScopedMallocGuardIgnore ignore;
  return func(memptr, alignment, size);
}

// calloc handler
void* MallocGuardInterceptCalloc(std::size_t nmemb, std::size_t size) {
  static thread_local bool calloc_in_init = false;

  CallocFn* func = real_calloc.real_fn.load(std::memory_order_acquire);
  if (!func) [[unlikely]] {
    if (calloc_in_init) {
      if (size != 0 && nmemb > std::numeric_limits<std::size_t>::max() / size) {
        RtSafeLog(
            "Invalid parameters for calloc, total size would overflow "
            "std::size_t");
        std::abort();
      }
      return AllocateFromFallbackBuffer(nmemb * size, "calloc");
    }
    calloc_in_init = true;
    void* canonical_stub = nullptr;
    func = ResolveRealSymbol("calloc", &MallocGuardInterceptCalloc,
                             &canonical_stub);
    calloc_in_init = false;
    real_calloc.canonical_plt_stub.store(canonical_stub,
                                         std::memory_order_release);
    real_calloc.real_fn.store(func, std::memory_order_release);
  }

  if (AreMallocGuardHooksInstalled() && MallocGuard::IsMallocGuarded())
      [[unlikely]] {
    ReportAllocation(SaturatingMul(nmemb, size));
  }
  ScopedMallocGuardIgnore ignore;
  return func(nmemb, size);
}

// free handler
void MallocGuardInterceptFree(void* ptr) {
  const auto ptr_addr = reinterpret_cast<std::uintptr_t>(ptr);
  const auto fallback_start =
      reinterpret_cast<std::uintptr_t>(calloc_fallback_buffer);
  if (ptr_addr >= fallback_start &&
      ptr_addr < fallback_start + sizeof(calloc_fallback_buffer)) {
    return;  // Ignore fallback buffer memory
  }
  static thread_local bool free_in_init = false;

  FreeFn* func = real_free.real_fn.load(std::memory_order_acquire);
  if (!func) [[unlikely]] {
    if (free_in_init) {
      return;
    }
    free_in_init = true;
    void* canonical_stub = nullptr;
    func =
        ResolveRealSymbol("free", &MallocGuardInterceptFree, &canonical_stub);
    free_in_init = false;
    real_free.canonical_plt_stub.store(canonical_stub,
                                       std::memory_order_release);
    real_free.real_fn.store(func, std::memory_order_release);
  }
  func(ptr);
}

// Serializes outermost intercepted `dlopen()`, `dlmopen()`, and `dlclose()`
// calls together with their post-call GOT hook synchronization.
//
// Global lock ordering (strictly acyclic):
//   dl_operation_mutex
//     -> glibc dl_load_lock (acquired by dlopen, dlmopen, dlclose, dlsym)
//     -> malloc_guard_install_counter_mutex
//     -> glibc dl_load_write_lock (acquired by dl_iterate_phdr)
//     -> original_functions_mutex
//
// Holding `dl_operation_mutex` across the outermost intercepted
// `dlopen()`/`dlmopen()`/`dlclose()` call and its
// `SyncDynamicGotHooksAfterOutermostDlOp()` pass ensures:
// - `InstallDynamicGotHooks()` never runs concurrently with another intercepted
//   `dlopen()` or `dlmopen()`. During a load, glibc links the new `link_map`
//   into `_r_debug.r_map` before it finishes relocating the library's GOT and
//   applying `PT_GNU_RELRO`. Serializing these calls ensures
//   `InstallDynamicGotHooks()` never inspects a half-relocated library.
// - A concurrent `dlopen(..., RTLD_NOLOAD)` cannot obtain a handle to a newly
//   loaded library before its GOT hooks have been installed.
// Nested `dlopen()`/`dlmopen()`/`dlclose()` calls invoked from `DT_INIT` or
// `DT_FINI` see `dl_intercept_depth > 0` and do not re-lock
// `dl_operation_mutex`.
constinit std::mutex dl_operation_mutex;

static thread_local int dl_intercept_depth = 0;
static thread_local bool nested_dlopen_succeeded = false;
static thread_local bool nested_dlclose_succeeded = false;
static thread_local bool unignored_secondary_namespace_load = false;

class ScopedDlIntercept {
 public:
  ScopedDlIntercept() {
    if (dl_intercept_depth == 0) {
      outer_lock_ = std::unique_lock<std::mutex>(dl_operation_mutex);
    }
    ++dl_intercept_depth;
  }
  ~ScopedDlIntercept() {
    --dl_intercept_depth;
    if (dl_intercept_depth == 0) {
      nested_dlopen_succeeded = false;
      nested_dlclose_succeeded = false;
      unignored_secondary_namespace_load = false;
      outer_lock_.unlock();
    }
  }
  ScopedDlIntercept(const ScopedDlIntercept&) = delete;
  ScopedDlIntercept& operator=(const ScopedDlIntercept&) = delete;

 private:
  std::unique_lock<std::mutex> outer_lock_;
};

[[noreturn]] void LogUnsupportedSecondaryNamespaceAndAbort(
    const char* filename) {
  if (filename != nullptr) {
    RtSafeLog("Tried to load dynamic library '", filename,
              "' into a secondary namespace. MallocGuard does not support "
              "this. Use ScopedMallocGuardIgnore with the dlmopen() call to "
              "suppress this message. Note that MallocGuard will not apply to "
              "anything in the loaded library.");
  } else {
    RtSafeLog(
        "Tried to load a dynamic library into a secondary namespace. "
        "MallocGuard does not support this. Use ScopedMallocGuardIgnore with "
        "the dlmopen() call to suppress this message. Note that MallocGuard "
        "will not apply to anything in the loaded library.");
  }
  std::abort();
}

void CheckNoCustomAllocatorOrDeepbind(void* handle, const char* filename,
                                      int flags) {
  if (flags & RTLD_DEEPBIND) {
    RtSafeLog(
        "FATAL ERROR: MallocGuard does not support loading libraries with "
        "RTLD_DEEPBIND.");
    std::abort();
  }
  for (const char* sym : kAllocatorSymbols) {
    void* local_sym = ::dlsym(handle, sym);
    if (local_sym == nullptr) {
      continue;
    }
    void* global_sym = ::dlsym(RTLD_DEFAULT, sym);
    void* next_sym = ::dlsym(RTLD_NEXT, sym);
    if (local_sym != global_sym && local_sym != next_sym) {
      RtSafeLog("FATAL ERROR: Library '", filename,
                "' uses a different allocator than the main binary. "
                "MallocGuard does not support this.");
      std::abort();
    }
  }
}

// Synchronizes GOT hooks once the outermost intercepted
// `dlopen()`/`dlmopen()`/`dlclose()` call returns.
//
// This covers nested calls inside a library's DT_INIT/DT_FINI hook.
//
// This function
// 1. Prunes data about unloaded libraries (the map from library ID to original
//    functions)
// 2. Installs new hooks for newly loaded libraries
void SyncDynamicGotHooksAfterOutermostDlOp(bool prune_unloaded,
                                           bool install_new) {
  if (dl_intercept_depth != 1) {
    // If we're nested, then
    // * we shouldn't do anything yet, so return
    // * something else may already hold `malloc_guard_install_counter_mutex`,
    //   so don't try and lock it
    return;
  }
  // Lock the install counter mutex to prevent installing / uninstalling
  // MallocGuard while we synchronize hooks.
  std::lock_guard install_counter_lock(malloc_guard_install_counter_mutex);
  if (!intrinsic::icon::AreMallocGuardHooksInstalled()) {
    return;
  }
  if (unignored_secondary_namespace_load) {
    LogUnsupportedSecondaryNamespaceAndAbort(nullptr);
  }
  const bool should_install = install_new || nested_dlopen_succeeded;
  // Also prune before installing: a newly loaded library's own DT_INIT runs
  // before its GOT is hooked, so a `dlclose()` inside that DT_INIT bypasses our
  // interceptor and does not set `nested_dlclose_succeeded`.
  const bool should_prune =
      prune_unloaded || nested_dlclose_succeeded || should_install;
  if (!should_prune && !should_install) {
    return;
  }
  ScopedMallocGuardIgnore ignore;
  if (should_prune) {
    intrinsic::icon::PruneUnloadedDynamicGotHooks();
  }
  if (should_install) {
    if (!intrinsic::icon::InstallDynamicGotHooks(intrinsic::icon::kTargets)) {
      RtSafeLog(
          "FATAL: Failed to install MallocGuard GOT hooks after loading a "
          "dynamic library.");
      std::abort();
    }
  }
}

// dlopen handler
void* MallocGuardInterceptDlopen(const char* filename, int flags) {
  DlopenFn* func = EnsureRealSymbolResolved(real_dlopen, "dlopen",
                                            &MallocGuardInterceptDlopen);

  // Bypass the interceptor if the current thread is already installing,
  // pruning, or uninstalling GOT hooks via `plthook`, so internal `dlopen()`
  // calls made by `plthook` do not trigger recursive hook synchronization.
  if (intrinsic::icon::IsInPlthookOperation()) {
    return func(filename, flags);
  }

  ScopedDlIntercept dl_intercept;
  int effective_flags = flags;
  if ((flags & RTLD_LAZY) && !(flags & RTLD_NOLOAD)) {
    effective_flags = (flags & ~RTLD_LAZY) | RTLD_NOW;
  }
  void* handle = func(filename, effective_flags);

  const bool loaded =
      (!(flags & RTLD_NOLOAD) && handle != nullptr && filename != nullptr);
  if (loaded && AreMallocGuardHooksInstalled()) [[unlikely]] {
    ScopedMallocGuardIgnore ignore;
    CheckNoCustomAllocatorOrDeepbind(handle, filename, flags);
  }
  if (loaded && dl_intercept_depth > 1) {
    nested_dlopen_succeeded = true;
  }
  SyncDynamicGotHooksAfterOutermostDlOp(/*prune_unloaded=*/false,
                                        /*install_new=*/loaded);

  return handle;
}

// dlmopen handler
void* MallocGuardInterceptDlmopen(Lmid_t lmid, const char* filename,
                                  int flags) {
  DlmopenFn* func = EnsureRealSymbolResolved(real_dlmopen, "dlmopen",
                                             &MallocGuardInterceptDlmopen);

  // Bypass the interceptor if the current thread is already installing,
  // pruning, or uninstalling GOT hooks via `plthook`, so internal `dlmopen()`
  // calls made by `plthook` do not trigger recursive hook synchronization.
  if (intrinsic::icon::IsInPlthookOperation()) {
    return func(lmid, filename, flags);
  }

  ScopedDlIntercept dl_intercept;
  int effective_flags = flags;
  if ((flags & RTLD_LAZY) && !(flags & RTLD_NOLOAD)) {
    effective_flags = (flags & ~RTLD_LAZY) | RTLD_NOW;
  }
  void* handle = func(lmid, filename, effective_flags);

  const bool loaded =
      (!(flags & RTLD_NOLOAD) && handle != nullptr && filename != nullptr);
  if (loaded && lmid != LM_ID_BASE && local_ignore_counter == 0) [[unlikely]] {
    // Only allow `dlmopen()`-ing libraries into secondary namespaces while
    // there is an active `ScopedMallocGuardIgnore`. If hooks are already live,
    // abort immediately with `filename`. Otherwise, flag the load so
    // `SyncDynamicGotHooksAfterOutermostDlOp()` re-checks under
    // `malloc_guard_install_counter_mutex` (covering a concurrent
    // `InstallMallocGuardHooks()` call whose GOT hooks are already installed
    // before `malloc_guard_install_counter` is incremented).
    if (AreMallocGuardHooksInstalled()) {
      LogUnsupportedSecondaryNamespaceAndAbort(filename);
    }
    unignored_secondary_namespace_load = true;
  }
  // `dl_iterate_phdr()` only visits `LM_ID_BASE`, so only loads into
  // `LM_ID_BASE` require a GOT hook scan.
  const bool loaded_in_base = loaded && (lmid == LM_ID_BASE);
  if (loaded_in_base && AreMallocGuardHooksInstalled()) [[unlikely]] {
    ScopedMallocGuardIgnore ignore;
    CheckNoCustomAllocatorOrDeepbind(handle, filename, flags);
  }
  if (loaded_in_base && dl_intercept_depth > 1) {
    nested_dlopen_succeeded = true;
  }
  SyncDynamicGotHooksAfterOutermostDlOp(/*prune_unloaded=*/false,
                                        /*install_new=*/loaded_in_base);

  return handle;
}

// dlclose handler
int MallocGuardInterceptDlclose(void* handle) {
  DlcloseFn* func = EnsureRealSymbolResolved(real_dlclose, "dlclose",
                                             &MallocGuardInterceptDlclose);

  // Bypass the interceptor if the current thread is already installing,
  // pruning, or uninstalling GOT hooks via `plthook`, so internal `dlclose()`
  // calls made by `plthook` do not trigger recursive hook pruning.
  if (intrinsic::icon::IsInPlthookOperation()) {
    return func(handle);
  }

  ScopedDlIntercept dl_intercept;
  // Library destructors (DT_FINI) execute inside `func(handle)` and may still
  // call allocator/free functions through our hooks, so we prune unloaded
  // libraries only after `func(handle)` returns.
  int result = func(handle);

  const bool closed = (result == 0);
  if (closed && dl_intercept_depth > 1) {
    nested_dlclose_succeeded = true;
  }
  SyncDynamicGotHooksAfterOutermostDlOp(/*prune_unloaded=*/closed,
                                        /*install_new=*/false);

  return result;
}

}  // end anonymous namespace

void ReportAllocation(size_t size) {
  if constexpr (kMallocGuardDisabledByAllocatorSanitizer) {
    return;
  }
  // Prevent recursive loop due to printing in MallocGuardReaction::kAbort mode.
  if (IsInMallocHook()) [[unlikely]] {
    return;
  }
  ScopedInMallocHook in_malloc_hook;
  if (MallocGuard::IsMallocGuarded()) [[unlikely]] {
    const MallocGuardReaction reaction = GetCurrentMallocGuardReaction();

    switch (reaction) {
      case MallocGuardReaction::kNone:
        break;
      case MallocGuardReaction::kLog: {
        auto name = GetNameOfCurrentThread();
        RtSafeLog("ERROR: Encountered malloc in realtime thread '", name.data(),
                  "'. Allocated ", size, " bytes.");
        break;
      }
      case MallocGuardReaction::kLogWithTrace: {
        auto name = GetNameOfCurrentThread();
        auto stacktrace = intrinsic::icon::GenerateRtErrorStackTrace();
        RtSafeLog("ERROR: Encountered malloc in realtime thread '", name.data(),
                  "'. Allocated ", size, " bytes.\nStacktrace:\n",
                  std::string_view(stacktrace));
        break;
      }
      case MallocGuardReaction::kStoreViolationWithTrace: {
        MallocGuardViolations& violations =
            GetThreadLocalMallocViolationsPrivate();
        auto start = std::chrono::steady_clock::now();
        StackTrace stack_trace;
        stack_trace.num_frames =
            backtrace(stack_trace.stack_trace, kMaxMallocGuardStackFrames);
        violations.latest_violation_stack_trace = stack_trace;
        auto dur = std::chrono::steady_clock::now() - start;
        violations.stack_creation_duration = dur;
      }
        [[fallthrough]];
      case MallocGuardReaction::kStoreViolation: {
        MallocGuardViolations& violations =
            GetThreadLocalMallocViolationsPrivate();
        violations.num_violations.fetch_add(1, std::memory_order_acq_rel);
        violations.allocated_bytes += size;
      } break;
      case MallocGuardReaction::kAbort: {
        auto name = GetNameOfCurrentThread();
        RtSafeLog("FATAL: Encountered malloc in realtime thread '", name.data(),
                  "'. Bailing out.");
        std::abort();
        break;
      }
      case MallocGuardReaction::kCustomCallback: {
        MallocGuardCallback cb = thread_local_malloc_guard_callback;
        if (cb) {
          cb(size);
        } else {
          std::lock_guard<std::mutex> lock(global_malloc_guard_callback_mutex);
          if (global_malloc_guard_callback) {
            global_malloc_guard_callback(size);
          }
        }
        break;
      }
      default:
        break;
    }
  }
}

namespace internal {

void RtSafeLogImpl(const char* msg) {
  auto result [[maybe_unused]] = ::write(STDERR_FILENO, msg, std::strlen(msg));
}

void RtSafeLogImpl(std::string_view msg) {
  auto result [[maybe_unused]] = ::write(STDERR_FILENO, msg.data(), msg.size());
}

void RtSafeLogImpl(size_t val) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%zu", val);
  RtSafeLogImpl(std::string_view(buf));
}

void RtSafeLogImpl(int64_t val) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%ld", val);
  RtSafeLogImpl(std::string_view(buf));
}

void RtSafeLogImpl(const void* ptr) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%p", ptr);
  RtSafeLogImpl(std::string_view(buf));
}

}  // namespace internal

bool CheckMallocHandlerInstalled(bool silent) INTRINSIC_NON_REALTIME_ONLY {
  if constexpr (kMallocGuardDisabledByAllocatorSanitizer) {
    return true;
  }
  // Save and restore any caller violation counts, thread-local reaction, and
  // active `ScopedMallocGuardIgnore` depth so verification succeeds even when
  // called inside an ignore scope and leaves thread-local state untouched.
  struct ScopedVerificationState {
    // Saves the state of global variables into the corresponding struct
    // members, then resets the state.
    ScopedVerificationState()
        : previous_reaction(thread_local_malloc_guard_reaction),
          previous_ignore_counter(
              local_ignore_counter.exchange(0, std::memory_order_acq_rel)) {
      previous_violations = GetThreadLocalMallocViolationsPrivate();
      ResetThreadLocalMallocViolations();
      thread_local_malloc_guard_reaction = MallocGuardReaction::kStoreViolation;
      // Suppress RTSan during the synthetic test allocations, deallocations,
      // and status logging performed by `CheckMallocHandlerInstalled()`.
      RtSanDisable();
    }

    // Restores the state saved by the constructor.
    ~ScopedVerificationState() {
      RtSanEnable();
      local_ignore_counter.store(previous_ignore_counter,
                                 std::memory_order_release);
      thread_local_malloc_guard_reaction = previous_reaction;
      GetThreadLocalMallocViolationsPrivate() = previous_violations;
    }

    ScopedVerificationState(const ScopedVerificationState&) = delete;

    ScopedVerificationState& operator=(const ScopedVerificationState&) = delete;

    MallocGuardViolations previous_violations;
    std::optional<MallocGuardReaction> previous_reaction;
    std::int64_t previous_ignore_counter;
  };
  ScopedVerificationState verification_state;

  bool success = true;
  MallocGuard guard;
  {  // do a malloc
    void* volatile malloc_ptr = malloc(32);

    // ensure we saw the malloc
    if (GetThreadLocalMallocViolationsPrivate().num_violations != 1) {
      if (!silent) {
        RtSafeLog(
            "malloc() handler not installed correctly: call to raw malloc did "
            "not increment counter.");
      }
      success = false;
    }
    if (GetThreadLocalMallocViolationsPrivate().allocated_bytes != 32) {
      if (!silent) {
        RtSafeLog(
            "malloc() handler not installed correctly: call to raw malloc did "
            "not count 32 bytes of requested memory.");
      }
      success = false;
    }
    // free the memory
    free(malloc_ptr);
  }

  {  // do a new
    int* volatile new_ptr = new int;

    // ensure we saw the new
    if (GetThreadLocalMallocViolationsPrivate().num_violations != 2) {
      if (!silent) {
        RtSafeLog(
            "malloc() handler not installed correctly: call to new did not "
            "increment counter.");
      }
      success = false;
    }
    if (GetThreadLocalMallocViolationsPrivate().allocated_bytes !=
        32 + sizeof(int)) {
      if (!silent) {
        RtSafeLog(
            "malloc() handler not installed correctly: call to new did not "
            "count correct new bytes for an int.");
      }
      success = false;
    }
    // free the memory
    delete new_ptr;
  }

  {  // check posix aligned memory allocation
    constexpr size_t kAlignBytes = 16;
    constexpr size_t kSize = 32;
    void* aligned_ptr = nullptr;
    if (posix_memalign(&aligned_ptr, kAlignBytes, kSize) != 0) {
      if (!silent) {
        RtSafeLog("posix_memalign() failed.");
      }
    }
    void* volatile aligned_sink = aligned_ptr;

    // ensure we saw the malloc
    if (GetThreadLocalMallocViolationsPrivate().num_violations != 3) {
      if (!silent) {
        RtSafeLog(
            "posix_memalign() handler not installed correctly: direct call to "
            "posix_memalign did not increment counter.");
      }
      success = false;
    }
    // free the memory
    free(aligned_sink);
  }

  {  // check realloc is caught
    void* volatile realloc_ptr = malloc(32);
    realloc_ptr = realloc(realloc_ptr, 64);
    // ensure we saw the realloc and malloc
    if (GetThreadLocalMallocViolationsPrivate().num_violations != 5) {
      if (!silent) {
        RtSafeLog(
            "realloc() handler not installed correctly: call to raw realloc "
            "did not increment counter.");
      }
      success = false;
    }
    // free the memory
    free(realloc_ptr);
  }

  {  // do an array new
    const size_t bytes_before =
        GetThreadLocalMallocViolationsPrivate().allocated_bytes.load();
    int* volatile array_ptr = new int[10];

    // ensure we saw the new
    if (GetThreadLocalMallocViolationsPrivate().num_violations != 6) {
      if (!silent) {
        RtSafeLog(
            "malloc() handler not installed correctly: call to array new did "
            "not increment counter.");
      }
      success = false;
    }
    if (GetThreadLocalMallocViolationsPrivate().allocated_bytes !=
        (sizeof(int) * 10) + bytes_before) {
      if (!silent) {
        RtSafeLog(
            "malloc() handler not installed correctly: call to array new did "
            "not count correct new bytes for an array of int.");
      }
      success = false;
    }
    // free the memory
    delete[] array_ptr;
  }

  if (success && !silent) {
    RtSafeLog("Installed malloc hook for MallocGuard successfully.");
  }
  return success;
}

bool InstallMallocGuardHooks() {
  if constexpr (kMallocGuardDisabledByAllocatorSanitizer) {
    static std::once_flag log_once;
    std::call_once(log_once, []() {
      RtSafeLog(
          "INFO: MallocGuard is disabled because an allocator-replacing "
          "sanitizer (ASan/MSan/TSan) is active.\n");
    });
    return true;
  }

  const bool have_custom_setup = MallocGuardCustomSetup != nullptr;
  const bool have_custom_teardown = MallocGuardCustomTeardown != nullptr;
  if (have_custom_setup != have_custom_teardown) {
    RtSafeLog(
        "There is a definition for only one of `MallocGuardCustomSetup()` and "
        "`MallocGuardCustomTeardown()`. You must provide both or neither!");
    std::abort();
  }

  // Run one-time stack-trace and `dlsym()` initialization BEFORE acquiring
  // `malloc_guard_install_counter_mutex` so
  // `malloc_guard_install_counter_mutex` is never held across glibc's
  // `dl_load_lock`.
  static std::once_flag init_once;
  std::call_once(init_once, []() {
    intrinsic::icon::InitRtStackTrace();
    PreResolveRealFunctions();
    intrinsic::icon::InitDynamicGotHookHelpers();
  });

  // Fast path when hooks are already installed: increment the reference count
  // while holding only `malloc_guard_install_counter_mutex` (without acquiring
  // `dl_operation_mutex`). Avoiding `dl_operation_mutex` here makes nested
  // `InstallMallocGuardHooks()` calls safe even from a library's `DT_INIT` or
  // `DT_FINI` while glibc holds `dl_load_lock`.
  std::unique_lock<std::mutex> dl_operation_lock;
  std::unique_lock<std::mutex> install_counter_lock(
      malloc_guard_install_counter_mutex);
  if (malloc_guard_install_counter.load(std::memory_order_acquire) > 0) {
    malloc_guard_install_counter.fetch_add(1, std::memory_order_acq_rel);
    return true;
  }

  // `0 -> 1` installation: when not already inside an intercepted
  // `dlopen()`/`dlmopen()`/`dlclose()` call on this thread, acquire
  // `dl_operation_mutex` before `malloc_guard_install_counter_mutex` (following
  // the global lock order). This prevents `InstallDynamicGotHooks()` from
  // overlapping an in-flight intercepted `dlopen()` across a concurrent
  // uninstall and reinstall.
  if (dl_intercept_depth == 0) {
    install_counter_lock.unlock();
    dl_operation_lock = std::unique_lock<std::mutex>(dl_operation_mutex);
    install_counter_lock.lock();
    if (malloc_guard_install_counter.load(std::memory_order_acquire) > 0) {
      malloc_guard_install_counter++;
      return true;
    }
  }

  if (MallocGuardCustomSetup != nullptr && !MallocGuardCustomSetup()) {
    RtSafeLog("Failed to set up static allocator hook.");
    return false;
  }
  if (!intrinsic::icon::InstallDynamicGotHooks(kTargets)) {
    // Uninstall any hooks that we managed to install.
    intrinsic::icon::UninstallDynamicGotHooks();
    if (MallocGuardCustomTeardown != nullptr && !MallocGuardCustomTeardown()) {
      RtSafeLog(
          "Failed to tear down static allocator hook after an error in "
          "InstallMallocGuardHooks().");
    }

    return false;
  }

  malloc_guard_install_counter.fetch_add(1, std::memory_order_acq_rel);
  if (auto s = CheckMallocHandlerInstalled(false); !s) {
    RtSafeLog("Dynamic GOT hooks failed to intercept malloc.");
    malloc_guard_install_counter.fetch_sub(1, std::memory_order_acq_rel);
    intrinsic::icon::UninstallDynamicGotHooks();
    if (MallocGuardCustomTeardown != nullptr && !MallocGuardCustomTeardown()) {
      RtSafeLog(
          "Failed to tear down static allocator hook after an error after "
          "CheckMallocHandlerInstalled().");
    }
    return s;
  }

  return true;
}

bool UninstallMallocGuardHooks() {
  if constexpr (kMallocGuardDisabledByAllocatorSanitizer) {
    return true;
  }
  std::lock_guard<std::mutex> install_counter_lock(
      malloc_guard_install_counter_mutex);
  int new_value =
      malloc_guard_install_counter.fetch_sub(1, std::memory_order_acq_rel) - 1;
  if (new_value == 0) {
    RtSafeLog("Removing malloc_guard hook.");
    intrinsic::icon::UninstallDynamicGotHooks();
    if (MallocGuardCustomTeardown != nullptr && !MallocGuardCustomTeardown()) {
      RtSafeLog(
          "Failed to tear down static allocator hook in "
          "UninstallMallocGuardHooks().");
      return false;
    }
  }

  if (new_value < 0) {
    // Restore the counter to a valid state and then report the error. This also
    // works when this function is called in a parallel thread that decreases
    // the value below zero.
    malloc_guard_install_counter.store(0, std::memory_order_release);
    return false;
  }

  return true;
}

namespace {

[[gnu::noinline]] INTRINSIC_SUPPRESS_REALTIME_CHECK void
AssertHooksAndInitializeLog() {
  if (!AreMallocGuardHooksInstalled()) {
    RtSafeLog(
        "Malloc hook is not enabled. Call InstallMallocGuardHooks() or use "
        "ScopedMallocGuardHook.");
    std::abort();
  }

  thread_local bool log_initialized = false;
  if (!log_initialized) {
    // Trigger any one-time log allocations before entering guarded code
    intrinsic::RtLogInitForThisThread();
    log_initialized = true;
  }
}

}  // namespace

MallocGuard::MallocGuard(bool ignore)
    : ignore_(ignore || kMallocGuardDisabledByAllocatorSanitizer) {
  if (!ignore_) {
    AssertHooksAndInitializeLog();

    if (local_malloc_guard_counter.load(std::memory_order_acquire) == 0) {
      RtSanRealtimeEnter();
    }
    local_malloc_guard_counter.fetch_add(1, std::memory_order_acq_rel);
  }
}

MallocGuard::~MallocGuard() {
  if (!ignore_) {
    auto old_count =
        local_malloc_guard_counter.fetch_sub(1, std::memory_order_acq_rel);
    if (old_count == 1) {
      RtSanRealtimeExit();
    }
    if (old_count < 1) {
      RtSafeLog(
          "~MallocGuard() was called more often than MallocGuard(). This is a "
          "bug!");
      std::abort();
    }
  }
}

bool MallocGuard::IsMallocGuarded() {
  return local_malloc_guard_counter.load(std::memory_order_acquire) > 0 &&
         local_ignore_counter.load(std::memory_order_acquire) == 0;
}

ScopedMallocGuardIgnore::ScopedMallocGuardIgnore() {
  if constexpr (kMallocGuardDisabledByAllocatorSanitizer) {
    return;
  }
  // Toggle RTSan bypass unconditionally on `0 <-> 1` transitions regardless of
  // `local_malloc_guard_counter` so both `MallocGuard -> Ignore` and
  // `Ignore -> MallocGuard` nesting orders stay suppressed and balanced.
  if (local_ignore_counter.fetch_add(1, std::memory_order_acq_rel) == 0) {
    RtSanDisable();
  }
}

ScopedMallocGuardIgnore::~ScopedMallocGuardIgnore() {
  if constexpr (kMallocGuardDisabledByAllocatorSanitizer) {
    return;
  }
  const std::int64_t new_count =
      local_ignore_counter.fetch_sub(1, std::memory_order_acq_rel) - 1;
  if (new_count == 0) {
    RtSanEnable();
  }
  if (new_count < 0) {
    RtSafeLog(
        "~ScopedMallocGuardIgnore() called more often than "
        "ScopedMallocGuardIgnore()!");
    std::abort();
  }
}

void SetGlobalMallocGuardReaction(MallocGuardReaction reaction) {
  global_malloc_guard_reaction.store(reaction, std::memory_order_release);
}

void SetThreadLocalMallocGuardReaction(
    std::optional<MallocGuardReaction> reaction) {
  thread_local_malloc_guard_reaction = reaction;
}

std::optional<MallocGuardReaction> GetThreadLocalMallocGuardReaction() {
  return thread_local_malloc_guard_reaction;
}

void SetGlobalMallocGuardCallback(MallocGuardCallback callback) {
  std::lock_guard<std::mutex> lock(global_malloc_guard_callback_mutex);
  global_malloc_guard_callback = callback;
}

void SetThreadLocalMallocGuardCallback(MallocGuardCallback callback) {
  thread_local_malloc_guard_callback = callback;
}

MallocGuardReaction GetCurrentMallocGuardReaction() {
  return GetThreadLocalMallocGuardReaction().value_or(
      global_malloc_guard_reaction.load(std::memory_order_acquire));
}

const MallocGuardViolations& GetThreadLocalMallocViolations() {
  return GetThreadLocalMallocViolationsPrivate();
}

void ResetThreadLocalMallocViolations() {
  GetThreadLocalMallocViolationsPrivate().num_violations = 0;
  GetThreadLocalMallocViolationsPrivate().allocated_bytes = 0;
  GetThreadLocalMallocViolationsPrivate().latest_violation_stack_trace.reset();
  GetThreadLocalMallocViolationsPrivate().stack_creation_duration.reset();
}

bool AreMallocGuardHooksInstalled() {
  return malloc_guard_install_counter.load(std::memory_order_acquire) > 0;
}

ScopedThreadLocalReaction::ScopedThreadLocalReaction(
    MallocGuardReaction reaction)
    : previous_reaction_(GetThreadLocalMallocGuardReaction()) {
  previous_violations_ = GetThreadLocalMallocViolations();
  ResetThreadLocalMallocViolations();
  SetThreadLocalMallocGuardReaction(reaction);
}

ScopedThreadLocalReaction::~ScopedThreadLocalReaction() {
  GetThreadLocalMallocViolationsPrivate() = previous_violations_;
  SetThreadLocalMallocGuardReaction(previous_reaction_);
}

}  // namespace intrinsic::icon
