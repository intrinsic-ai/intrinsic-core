# Copyright 2026 Intrinsic Innovation LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

#!/usr/bin/env python3

# Copyright 2026 Intrinsic Innovation LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Linter to verify PodSpecs specify matching serviceAccount and serviceAccountName.

When a manifest sets only serviceAccountName, kube-apiserver's
SetDefaults_PodSpec mirrors it onto the deprecated serviceAccount field without
recording serviceAccount in kubectl.kubernetes.io/last-applied-configuration.
On a subsequent revert via client-side three-way strategic merge patch, only
serviceAccountName is nulled out, so SetDefaults_PodSpec silently restores it
from the stale serviceAccount field while the ServiceAccount resource is pruned
(https://github.com/kubernetes/kubernetes/issues/133385, b/590004657).
Specifying both fields ensures both are tracked and cleared together.
"""

import sys
from typing import Any

import yaml

# Matches podSpecPath in googlecloudrobotics/core (src/go/pkg/synk/synk.go).
_POD_SPEC_PATHS: dict[tuple[str, str], tuple[str, ...]] = {
    ("", "Pod"): ("spec",),
    ("", "PodTemplate"): ("template", "spec"),
    ("", "ReplicationController"): ("spec", "template", "spec"),
    ("apps", "DaemonSet"): ("spec", "template", "spec"),
    ("apps", "Deployment"): ("spec", "template", "spec"),
    ("apps", "ReplicaSet"): ("spec", "template", "spec"),
    ("apps", "StatefulSet"): ("spec", "template", "spec"),
    ("extensions", "DaemonSet"): ("spec", "template", "spec"),
    ("extensions", "Deployment"): ("spec", "template", "spec"),
    ("extensions", "ReplicaSet"): ("spec", "template", "spec"),
    ("batch", "Job"): ("spec", "template", "spec"),
    ("batch", "CronJob"): ("spec", "jobTemplate", "spec", "template", "spec"),
}


def _get_nested_dict(obj: Any, *keys: str) -> dict[str, Any] | None:
  """Returns the nested dict at keys, or None if any segment is missing or not a dict."""
  cur = obj
  for key in keys:
    if not isinstance(cur, dict):
      return None
    cur = cur.get(key)
  return cur if isinstance(cur, dict) else None


def _api_group(api_version: Any) -> str:
  """Extracts the API group from a Kubernetes apiVersion string."""
  if not isinstance(api_version, str):
    return ""
  return api_version.split("/", 1)[0] if "/" in api_version else ""


def _extract_pod_spec(doc: Any) -> dict[str, Any] | None:
  """Returns the PodSpec dict for built-in Kubernetes workload kinds."""
  if not isinstance(doc, dict):
    return None
  kind = doc.get("kind")
  if not isinstance(kind, str):
    return None
  path = _POD_SPEC_PATHS.get((_api_group(doc.get("apiVersion")), kind))
  if path is None:
    return None
  return _get_nested_dict(doc, *path)


def check_service_accounts(yaml_file_path: str) -> bool:
  """Verifies every PodSpec has matching serviceAccount and serviceAccountName."""
  with open(yaml_file_path, "r", encoding="utf-8") as f:
    try:
      docs = list(yaml.safe_load_all(f))
    except yaml.YAMLError as e:
      print(
          f"ERROR: Failed to parse YAML file {yaml_file_path}: {e}",
          file=sys.stderr,
      )
      return False

  mismatches: list[tuple[str, str, Any, Any]] = []

  for doc in docs:
    pod_spec = _extract_pod_spec(doc)
    if pod_spec is None:
      continue

    service_account = pod_spec.get("serviceAccount") or ""
    service_account_name = pod_spec.get("serviceAccountName") or ""

    if service_account != service_account_name:
      kind = str(doc.get("kind") or "Unknown")
      metadata = _get_nested_dict(doc, "metadata") or {}
      name = str(metadata.get("name") or "<unnamed>")
      mismatches.append((kind, name, service_account, service_account_name))

  if mismatches:
    print(
        "\nERROR: Found Kubernetes workload(s) with mismatched"
        " serviceAccount and serviceAccountName in"
        f" {yaml_file_path} (both must be set to the same value for safe"
        " reverts; see b/590004657):",
        file=sys.stderr,
    )
    for kind, name, sa, sa_name in mismatches:
      print(
          f"  - {kind} '{name}': serviceAccount={sa!r},"
          f" serviceAccountName={sa_name!r}",
          file=sys.stderr,
      )
    return False

  return True


def main() -> None:
  """Main entry point for checking service account fields across input YAML files."""
  if len(sys.argv) < 2:
    print(f"Usage: {sys.argv[0]} <yaml_file>", file=sys.stderr)
    sys.exit(1)

  success = True
  for yaml_file in sys.argv[1:]:
    if not check_service_accounts(yaml_file):
      success = False

  if not success:
    sys.exit(1)


if __name__ == "__main__":
  main()
