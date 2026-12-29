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

#include "intrinsic/geometry/tools/geotk/geotk_cli.h"

#include <CLI/CLI.hpp>
#include <cstdlib>

#include "absl/types/span.h"
#include "intrinsic/geometry/tools/geotk/inspect_commands.h"
#include "intrinsic/geometry/tools/geotk/process_commands.h"

namespace intrinsic::geo {

int RunGeotkCli(absl::Span<const char* const> args) {
  CLI::App app{"geotk: Offline geometry inspection and processing toolkit"};
  app.require_subcommand(1);

  SetupInspectCommands(app);
  SetupProcessCommands(app);

  try {
    app.parse(static_cast<int>(args.size()), args.data());
  } catch (const CLI::ParseError& parse_error) {
    return app.exit(parse_error);
  }
  return EXIT_SUCCESS;
}

}  // namespace intrinsic::geo
