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

#include "intrinsic/util/grpc/auth.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "nlohmann/json.hpp"

namespace intrinsic {
namespace auth {

using json = nlohmann::json;

// LINT.IfChange
constexpr std::string_view kStoreDirectory = "intrinsic/projects";
constexpr std::string_view kEnvStoreDirectory = "intrinsic/environments";
constexpr std::string_view kProjectEnvIndexFile = "projects.json";
constexpr std::string_view kAuthConfigExtension = ".user-token";
constexpr std::string_view kAliasDefaultToken = "default";
// LINT.ThenChange(//intrinsic_sdk/intrinsic/tools/inctl/auth/auth.go,
// //intrinsic_sdk/intrinsic/util/grpc/auth.py)

namespace {

constexpr std::string_view kEnvProd = "prod";
constexpr std::string_view kEnvStaging = "staging";
constexpr std::string_view kEnvDev = "dev";

bool IsValidEnv(std::string_view env) {
  return env == kEnvProd || env == kEnvStaging || env == kEnvDev;
}

std::optional<std::string> LookupProjectEnv(
    const std::filesystem::path& config_dir, std::string_view project_name) {
  const std::filesystem::path index_path =
      config_dir / kEnvStoreDirectory / kProjectEnvIndexFile;
  std::ifstream f(index_path.string());
  if (!f.is_open()) {
    return std::nullopt;
  }
  json data = json::parse(f, /*cb=*/nullptr, /*allow_exceptions=*/false);
  if (!data.is_object()) {
    return std::nullopt;
  }
  const std::string key(project_name);
  if (data.contains(key) && data[key].is_string()) {
    const std::string env = data[key].get<std::string>();
    if (IsValidEnv(env)) {
      return env;
    }
  }
  return std::nullopt;
}

}  // namespace

// Retrieves the API key for project `project_name`.
// When `project_name` is present in the local project-to-environment index,
// it prefers that environment's API key and falls back to the per-project key.
// When unindexed, it prefers an existing per-project key before falling back
// to the "prod" environment API key so non-prod projects do not silently load
// prod credentials.
absl::StatusOr<std::string> GetApiKey(std::string_view project_name) {
  const char* home_dir = std::getenv("HOME");
  if (home_dir == nullptr) {
    return absl::NotFoundError("$HOME environment variable not set.");
  }

  const std::filesystem::path config_dir =
      std::filesystem::path(home_dir) / ".config";
  const std::filesystem::path project_file =
      config_dir / kStoreDirectory /
      absl::StrCat(project_name, kAuthConfigExtension);
  const std::optional<std::string> indexed_env =
      LookupProjectEnv(config_dir, project_name);
  const std::filesystem::path env_file =
      config_dir / kEnvStoreDirectory /
      absl::StrCat(indexed_env.value_or(std::string(kEnvProd)),
                   kAuthConfigExtension);

  // Indexed projects prefer the known env token; unindexed projects prefer an
  // existing per-project token over guessing "prod".
  // TODO: (b/530456416) remove fallback to project
  const std::array<std::filesystem::path, 2> candidates =
      indexed_env.has_value() ? std::array{env_file, project_file}
                              : std::array{project_file, env_file};
  std::string file_name;
  std::ifstream f;
  for (const auto& candidate : candidates) {
    f.open(candidate);
    if (f.is_open()) {
      file_name = candidate.string();
      break;
    }
  }

  if (!f.is_open()) {
    return absl::NotFoundError(
        absl::StrCat("Could not open project token for ", project_name));
  }

  json data = json::parse(f, /*cb=*/nullptr, /*allow_exceptions=*/false);
  if (data.is_discarded()) {
    return absl::FailedPreconditionError(
        absl::StrCat("Could not parse ", file_name));
  }

  if (!data.contains("tokens") ||
      !data["tokens"].contains(kAliasDefaultToken) ||
      !data["tokens"][kAliasDefaultToken].contains("apiKey")) {
    return absl::FailedPreconditionError(
        absl::StrCat("Could not find default token in ", file_name,
                     ". Please run 'inctl auth login'"));
  }

  if (!data["tokens"][kAliasDefaultToken]["apiKey"].is_string()) {
    return absl::FailedPreconditionError(
        absl::StrCat("apiKey in default token is not a string in ", file_name));
  }

  return data["tokens"][kAliasDefaultToken]["apiKey"].get<std::string>();
}

absl::StatusOr<std::multimap<std::string, std::string>> GetRequestMetadata(
    std::string_view project_name) {
  absl::StatusOr<std::string> api_key = GetApiKey(project_name);
  if (!api_key.ok()) return api_key.status();

  std::multimap<std::string, std::string> metadata;
  metadata.insert({"authorization", absl::StrCat("Bearer ", *api_key)});
  return metadata;
}

}  // namespace auth
}  // namespace intrinsic
