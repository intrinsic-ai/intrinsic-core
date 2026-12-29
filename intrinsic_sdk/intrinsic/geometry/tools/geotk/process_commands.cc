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

#include "intrinsic/geometry/tools/geotk/process_commands.h"

#include <CLI/CLI.hpp>

#include "intrinsic/geometry/tools/geotk/coacd_command.h"
#include "intrinsic/geometry/tools/geotk/remesh_command.h"
#include "intrinsic/geometry/tools/geotk/simplify_command.h"
#include "intrinsic/geometry/tools/geotk/simplify_visual_command.h"

namespace intrinsic::geo {

void SetupProcessCommands(CLI::App& app) {
  CLI::App* const process_cmd = app.add_subcommand(
      "process", "Run geometry processing operations on a stored geometry");
  process_cmd->require_subcommand(1);

  SetupCoacdCommand(*process_cmd);
  SetupRemeshCommand(*process_cmd);
  SetupSimplifyCommand(*process_cmd);
  SetupSimplifyVisualCommand(*process_cmd);
}

}  // namespace intrinsic::geo
