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

# Reclaims container image content pinned by finished ingests. Run as root.
#
# Asset installs, solution deploys and the Intrinsic Core deployer ingest image
# blobs into the k3s containerd store under leases that expire after hours.
# Repeated installs pin tens of GB that `crictl rmi --prune` cannot free, which
# drives a single-disk workstation into kubelet disk-pressure eviction.
# Removing the expiring leases lets containerd's garbage collector reclaim the
# content at once.
#
# Only run this after the pods that use a freshly installed image are running:
# the lease is what keeps that image alive until the kubelet has pulled it.

set -u
export HOME="${HOME:-/root}"
readonly CTR="/usr/local/bin/k3s ctr -n k8s.io"

removed=0
for id in $(${CTR} leases ls | awk 'NR>1 && /gc.expire/{print $1}'); do
  if ${CTR} leases rm "${id}" >/dev/null 2>&1; then
    removed=$((removed + 1))
  fi
done
echo "leases removed: ${removed}, left: $(${CTR} leases ls -q | wc -l)"
# Any content-store mutation schedules a garbage collection.
${CTR} content prune references >/dev/null 2>&1
sleep 20
df -h /var/lib/rancher | awk 'END{print "free on /var/lib/rancher: " $4}'
