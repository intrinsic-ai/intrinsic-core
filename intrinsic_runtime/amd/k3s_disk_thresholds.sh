#!/bin/bash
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

# Lowers the kubelet disk-eviction and image-GC thresholds of k3s. Run as root.
#
# The kubelet default evicts every pod when the filesystem behind
# /var/lib/kubelet drops below 10 % free. On a workstation where that
# filesystem also holds Bazel outputs and model files, 10 % of a large disk is
# tens of GB of unusable space. This sets the thresholds to 5 % and restarts
# k3s.

set -eu
readonly CONFIG=/etc/rancher/k3s/config.yaml
mkdir -p "$(dirname "${CONFIG}")"
if [[ -f "${CONFIG}" ]] && grep -q "eviction-hard" "${CONFIG}"; then
  echo "already configured"
  exit 0
fi
cat >> "${CONFIG}" <<'YAML'
kubelet-arg:
  - "eviction-hard=imagefs.available<5%,nodefs.available<5%,memory.available<500Mi"
  - "eviction-minimum-reclaim=imagefs.available=2Gi,nodefs.available=2Gi"
  - "image-gc-high-threshold=95"
  - "image-gc-low-threshold=90"
YAML
systemctl restart k3s
sleep 5
systemctl is-active k3s
