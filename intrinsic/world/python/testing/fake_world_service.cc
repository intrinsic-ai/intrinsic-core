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

#include <pybind11/pybind11.h>

#include <optional>
#include <string>
#include <utility>

#include "absl/status/status.h"
#include "absl/strings/string_view.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/service/test/world_service_fake.h"
#include "intrinsic/world/util/world_from_gzf.h"
#include "intrinsic/world/world.h"
#include "pybind11_abseil/status_casters.h"
#include "pybind11_protobuf/native_proto_caster.h"

namespace intrinsic {
namespace {

absl::Status AddWorld(FakeWorldService& world_service,
                      const std::string& world_id, const World& world) {
  return world_service.AddWorld(world_id, world.Clone());
}

absl::Status AddWorldFromSceneObjectFile(FakeWorldService& world_service,
                                         const std::string& world_id,
                                         const std::string& filename,
                                         const std::string& object_name) {
  std::optional<absl::string_view> name_opt =
      object_name.empty() ? std::nullopt
                          : std::optional<absl::string_view>(object_name);
  INTR_ASSIGN_OR_RETURN(
      World world,
      testing::GetWorldForTestWithResolvedPath(
          filename, testing::ExpectedWorldType::SceneObject, name_opt));
  return world_service.AddWorld(world_id, std::move(world));
}

}  // namespace

PYBIND11_MODULE(fake_world_service, m) {
  pybind11::google::ImportStatusModule();
  pybind11_protobuf::ImportNativeProtoCasters();

  // If you use FakeWorldService in a test you also need to setup object store:
  //
  //
  //
  //   class MyTest(googletest.TestCase):
  //     @classmethod
  //     def setUpClass(cls):
  //       super().setUpClass()
  //
  pybind11::class_<FakeWorldService>(m, "FakeWorldService")
      .def_static(
          "create",
          [](std::string data_store_address) {
            return FakeWorldService::Create({}, {.enable_local_tcp = true});
          },
          pybind11::arg("data_store_address") = "")
      // We cannot carry a C++ gRPC in-process-channel across the boundary to
      // Python such that is usable by a Python gRPC stub. We can only provide a
      // local address on which the service is listening from which one can
      // create a Python gRPC channel.
      .def("get_address", &FakeWorldService::GetAddress)
      .def("add_world", &AddWorld)
      .def("add_world_from_file", &FakeWorldService::AddWorldFromFile)
      .def("add_world_from_scene_object_file", &AddWorldFromSceneObjectFile,
           pybind11::arg("world_id"), pybind11::arg("filename"),
           pybind11::arg("object_name") = "")
      .def("create_sphere_geometry", &FakeWorldService::CreateSphereGeometry)
      // This returns a raw pointer. Here be dragons, but as long as the world
      // service outlives any users, we're fine.
      .def("get_geometry_library", &FakeWorldService::GetGeometryLibrary);
}

}  // namespace intrinsic
