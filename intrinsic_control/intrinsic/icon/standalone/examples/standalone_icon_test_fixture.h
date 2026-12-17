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

#ifndef INTRINSIC_ICON_STANDALONE_EXAMPLES_STANDALONE_ICON_TEST_FIXTURE_H_
#define INTRINSIC_ICON_STANDALONE_EXAMPLES_STANDALONE_ICON_TEST_FIXTURE_H_

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/icon/cc_client/client.h"
#include "intrinsic/util/grpc/channel.h"
#include "intrinsic/util/subprocess.h"
#include "ortools/base/temp_path.h"

namespace intrinsic::icon {

// RAII wrapper for a running background subprocess that terminates the child on
// destruction.
//
// Sets `PR_SET_PDEATHSIG` to `SIGTERM` so the child does not outlive a crashed
// test runner, and sends `SIGTERM` followed by `Wait()` on destruction.
class ScopedSubprocess {
 public:
  // Starts `program` with CLI arguments `args`. Returns a non-OK status if
  // launching fails or the child exits immediately after `Start()`.
  static absl::StatusOr<std::unique_ptr<ScopedSubprocess>> Start(
      absl::string_view program, absl::Span<const std::string> args);

  ScopedSubprocess(const ScopedSubprocess&) = delete;
  ScopedSubprocess& operator=(const ScopedSubprocess&) = delete;
  ScopedSubprocess(ScopedSubprocess&&) = delete;
  ScopedSubprocess& operator=(ScopedSubprocess&&) = delete;

  ~ScopedSubprocess();

 private:
  ScopedSubprocess() = default;

  Subprocess process_;
};

// Robot model and server configuration for `StandaloneIconTestFixture`.
struct StandaloneIconTestConfig {
  // Required runfiles path passed via `--world_gzf_file` to
  // `scene_object_world_adapter_main` (for example, from `scene_object_world`).
  // Robot instance names inside the world must match `hardware_resource_name`
  // or `kinematics_model_name` in `IconMainConfig`.
  std::string world_gzf_runfiles_path;
  // Required runfiles path to a plain `IconMainConfig` textproto (not wrapped
  // in `google.protobuf.Any`). Each test (`TEST_F`, via `SetUp()`) overrides
  // the `ObjectWorldService` gRPC address with its ephemeral world adapter
  // port in a per-test temporary copy.
  std::string icon_config_runfiles_path;
  // World ID passed via `--world_id`; must match
  // `services.world_service_from_grpc.world_id` in `IconMainConfig`. Left
  // unpatched in tests so they also verify the checked-in config matches
  // non-test launches.
  std::string world_id = "world";
  // Resource identifier passed via `--resource_id` to
  // `generic_icon_machine_server`.
  std::string resource_id = "robot";
};

// Robot-agnostic GTest base fixture for standalone ICON integration tests.
//
// Isolates each test (`TEST_F`) with ephemeral ports, a
// `UniqueMemoryNamespace()`, and a per-test `TempPath`. `SetUp()` starts
// processes in dependency order:
//   1. `scene_object_world_adapter_main`
//   2. Hardware modules (and helper simulators): each test subclasses
//      `StandaloneIconTestFixture` and implements `StartHardwareModules()` to
//      start them via `StartSubprocess()`
//   3. `generic_icon_machine_server`
//   4. gRPC `Channel`, `Client`, and `Client::Enable()`
//
// `SetUp()` and `TearDown()` fail fast via `CHECK_OK` (which aborts the test
// process and skips the destructor; `PR_SET_PDEATHSIG` still sends `SIGTERM`
// to running children). `TearDown()` disables ICON, and the destructor stops
// processes in reverse LIFO order (`icon_server_` -> `subprocesses_`
// newest-first -> `world_adapter_`). Subclasses must include their robot model
// and HWM binary files in their `cc_test` `data` attribute.
class StandaloneIconTestFixture : public ::testing::Test {
 public:
  ~StandaloneIconTestFixture() override;

 protected:
  void SetUp() override;
  void TearDown() override;

  // Returns robot model and `IconMainConfig` paths for the standalone launch.
  virtual StandaloneIconTestConfig TestConfig() const = 0;

  // Starts hardware module or simulator subprocesses needed before ICON starts,
  // launching each via `StartSubprocess()`.
  //
  // Pass `shm_namespace` to `--shared_memory_namespace_testonly` on each HWM
  // binary, and write any dynamically patched HWM config files under
  // `temp_dir`. Returning a non-OK status fails `SetUp()` via `CHECK_OK`.
  virtual absl::Status StartHardwareModules(absl::string_view shm_namespace,
                                            absl::string_view temp_dir) = 0;

  // Starts a background subprocess owned by the fixture, returning a non-OK
  // status if launch fails or the child exits immediately. Start processes in
  // dependency order (for example, a simulator before the HWM that connects to
  // it) so LIFO teardown in the destructor stops dependents first.
  absl::Status StartSubprocess(absl::string_view program,
                               absl::Span<const std::string> args);

  // Starts an exclusive `Session` on `part_name`, commands a zero-final-
  // velocity `PointToPointMove` to `goal_position` (joint positions in radians,
  // matching the part's DOF), and blocks until `IsDone()` fires (last setpoint
  // commanded, not necessarily settled) or `timeout` elapses
  // (`absl::DeadlineExceededError`).
  absl::Status MovePartAndWait(absl::string_view part_name,
                               absl::Span<const double> goal_position,
                               absl::Duration timeout) const;

  // Returns a connected ICON `Client`, or `FailedPreconditionError` if
  // `SetUp()` has not established a channel.
  absl::StatusOr<Client> GetIconClient() const;

 private:
  // Declared before subprocesses so temporary `.pbtxt` files stay on disk until
  // every child exits, even if `SetUp()` aborts early.
  TempPath temp_dir_{::testing::TempDir()};
  std::string shm_namespace_;
  uint32_t world_port_ = 0;
  uint32_t icon_port_ = 0;
  std::unique_ptr<ScopedSubprocess> world_adapter_;
  std::vector<std::unique_ptr<ScopedSubprocess>> subprocesses_;
  std::unique_ptr<ScopedSubprocess> icon_server_;
  std::shared_ptr<Channel> icon_channel_;
  std::unique_ptr<Client> icon_client_;
};

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_STANDALONE_EXAMPLES_STANDALONE_ICON_TEST_FIXTURE_H_
