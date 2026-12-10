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

#ifndef INTRINSIC_ICON_UTILS_MALLOC_GUARD_PLTHOOK_ELF_H_
#define INTRINSIC_ICON_UTILS_MALLOC_GUARD_PLTHOOK_ELF_H_

#include <span>

namespace intrinsic::icon {

struct HookTarget {
  const char* name;
  void* hook_func;
};

// Performs one-time dynamic-linker helper lookup (e.g., `_dl_find_object` on
// glibc >= 2.35) via `dlsym()`. Must be called outside `dl_iterate_phdr()` and
// without holding any lock that could be acquired inside a dynamic-linker call
// or a `dl_iterate_phdr()` callback.
void InitDynamicGotHookHelpers();

// Returns a non-null function pointer from the main executable's GOT for
// `symbol_name`, or nullptr if no eligible slot exists. Set `excluded_target`
// to skip slots containing that pointer. During initialization this skips the
// canonical PLT stub in `R_*_GLOB_DAT` to find the implementation in
// `R_*_JUMP_SLOT`.
void* FindMainExecutableGotTarget(const char* symbol_name,
                                  void* excluded_target = nullptr);

// Installs dynamic GOT/PLT hooks for all currently loaded shared libraries and
// the main executable. Returns true on success.
bool InstallDynamicGotHooks(std::span<const HookTarget> targets);

// Removes tracking metadata for any hooked libraries that are no longer mapped
// in the process (e.g., after `dlclose()` drops their reference count to zero,
// including transitively unloaded dependencies) so later reloads are re-hooked.
// Libraries that remain resident (e.g., `refcount > 0` or `RTLD_NODELETE`) stay
// hooked.
void PruneUnloadedDynamicGotHooks();

// Uninstalls dynamic GOT/PLT hooks that were previously installed, restoring
// each loaded library's hooked GOT/PLT slots back to their original pre-hook
// functions. Aborts if opening or restoring a hooked library's GOT/PLT fails,
// to avoid leaving stale hooks behind.
void UninstallDynamicGotHooks();

// Returns true if the current thread is in the process of installing, pruning,
// or uninstalling hooks. The dlopen/dlmopen/dlclose interceptors check this to
// avoid intercepting any internal calls made by plthook.
bool IsInPlthookOperation();

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_UTILS_MALLOC_GUARD_PLTHOOK_ELF_H_
