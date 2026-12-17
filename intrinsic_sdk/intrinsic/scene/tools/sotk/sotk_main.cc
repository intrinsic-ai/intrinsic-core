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

#include "absl/types/span.h"
#include "intrinsic/icon/release/portable/init_intrinsic.h"
#include "intrinsic/scene/tools/sotk/sotk_cli.h"

using ::intrinsic::scene_object::RunSotkCli;

int main(int argc, char* argv[]) {
  InitIntrinsic(argv[0], /*argc=*/1, argv);
  return RunSotkCli(absl::MakeConstSpan(argv, argc));
}
