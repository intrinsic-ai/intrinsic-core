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

// Copyright 2026 Intrinsic Innovation LLC. All rights reserved.

#ifndef INTRINSIC_SCENE_TOOLS_SOTK_SOTK_CLI_H_
#define INTRINSIC_SCENE_TOOLS_SOTK_SOTK_CLI_H_

#include "absl/types/span.h"

namespace intrinsic::scene_object {

// Parses command-line arguments in `args` (with the program name at `args[0]`),
// executes the selected `sotk` subcommand, writes command output or `--help`
// text to `std::cout` and parse or runtime errors to `std::cerr`, and returns
// `0` on success or non-zero on failure.
int RunSotkCli(absl::Span<const char* const> args);

}  // namespace intrinsic::scene_object

#endif  // INTRINSIC_SCENE_TOOLS_SOTK_SOTK_CLI_H_
