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

# Brings the OMTS demo cluster up on an AMD GPU workstation, or back up after
# an eviction: Intrinsic Core, the OMTS solution in simulation, the pose
# estimator model assets, the AMD pose estimator and simulator assets, and the
# pose estimator's service instance. Run as the user who owns the checkouts.
#
# Environment (defaults match the development machine):
#   CORE_DIR        intrinsic-core checkout on the AMD branch
#   CORE_PIN_DIR    intrinsic-core worktree at the commit OMTS pins, LFS pulled
#   CORE_AMD_PIN_DIR  the AMD port on that same commit (the pose estimator must
#                   match the release of the train service that registers
#                   estimators, or their text prompt is not read)
#   OMTS_DIR        intrinsic-omts checkout
#   CORE_DEPLOYER   unpacked `intrinsic-base` release binary
#   SAM3_MODELS_DIR directory with the exported SAM 3 ONNX files
#   ROOT_RUN        command prefix that runs a script as root
#   LOG_DIR         where the step logs go

set -u
readonly SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
readonly CORE_DIR="${CORE_DIR:-${HOME}/GitHub/intrinsic-core}"
readonly CORE_PIN_DIR="${CORE_PIN_DIR:-/mnt/models/opt/src/intrinsic-core-20261022}"
readonly CORE_AMD_PIN_DIR="${CORE_AMD_PIN_DIR:-/mnt/models/opt/src/intrinsic-core-amd-20261022}"
readonly OMTS_DIR="${OMTS_DIR:-${HOME}/GitHub/intrinsic-omts}"
readonly CORE_DEPLOYER="${CORE_DEPLOYER:-/mnt/models/opt/intrinsic-base-20261022/intrinsic-base}"
readonly SAM3_MODELS_DIR="${SAM3_MODELS_DIR:-/mnt/models/opt/sam3_models}"
readonly ROOT_RUN="${ROOT_RUN:-sudo systemd-run --wait --pipe --collect --quiet --}"
readonly LOG_DIR="${LOG_DIR:-/mnt/models/opt}"
readonly ADDRESS="${ADDRESS:-localhost:17080}"
readonly PE=intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator
readonly PE_POD=rs-nvidia-pose-estimator-service-0
readonly LOG="${LOG_DIR}/recover.log"
export PATH="${HOME}/.local/bin:${PATH}" KUBECONFIG="${KUBECONFIG:-${HOME}/.kube/config}"

: > "${LOG}"
say() { echo "[$(date +%H:%M:%S)] $*" | tee -a "${LOG}"; }
lease_gc() {
  ${ROOT_RUN} /bin/bash "${SCRIPT_DIR}/containerd_lease_gc.sh" >> "${LOG}" 2>&1
}

say "wait for disk pressure to clear"
until kubectl describe node 2>/dev/null | grep -q "DiskPressure     False"; do
  sleep 10
done
kubectl delete pods -A --field-selector=status.phase=Failed >/dev/null 2>&1
kubectl delete pods -A --field-selector=status.phase=Succeeded >/dev/null 2>&1

# After a kubelet stall (eviction, out-of-memory) the node can keep advertising
# zero GPUs although the device plugin is running; restarting it re-registers.
if [[ "$(kubectl get node -o jsonpath='{.items[0].status.allocatable.amd\.com/gpu}')" == "0" ]]; then
  say "amd.com/gpu is 0: restarting the device plugin"
  kubectl get pods -n kube-system --no-headers | awk '/device-plugin/{print $1}' \
    | xargs -r kubectl delete pod -n kube-system --wait=false >/dev/null 2>&1
  until [[ "$(kubectl get node -o jsonpath='{.items[0].status.allocatable.amd\.com/gpu}')" != "0" ]]; do
    sleep 5
  done
fi

say "1/5 Intrinsic Core"
(cd "$(dirname "${CORE_DEPLOYER}")" && sg containerd -c "${CORE_DEPLOYER}") \
  > "${LOG_DIR}/recover-core.log" 2>&1
say "core exit $?"
lease_gc

say "2/5 OMTS solution (sim)"
(cd "${OMTS_DIR}" && sg containerd -c "bazel run //:omts_solution -c opt \
  --override_module=intrinsic-core=${CORE_PIN_DIR} \
  --@intrinsic-core//${PE}:build_full_image=False \
  --@intrinsic-core//${PE}:download_weights=False \
  -- --address=${ADDRESS} --operation_mode=sim") > "${LOG_DIR}/recover-omts.log" 2>&1
say "omts exit $?"
lease_gc

say "3/5 model data assets"
cd "${CORE_DIR}"
bazel build "--//${PE}:download_weights=True" \
  "--repo_env=NVIDIA_POSE_ESTIMATOR_MODELS_DIR=${SAM3_MODELS_DIR}" \
  "//${PE}:foundationpose_model_data_asset" \
  "//${PE}:foundationstereo_model_data_asset" \
  "//${PE}:sam3_model_data_asset" > "${LOG_DIR}/recover-models.log" 2>&1
say "models build exit $?"
for asset in foundationpose foundationstereo sam3; do
  inctl asset install "--address=${ADDRESS}" \
    "bazel-bin/${PE}/${asset}_model_data_asset.bundle.tar" 2>&1 \
    | grep -E "Finished|rror" | tail -1 | cut -c1-160 | tee -a "${LOG}"
done
rm -f "bazel-bin/${PE}/sam3_model_data_asset.bundle.tar"

say "4/5 AMD pose estimator and simulator assets"
# Packaging holds the image three times (layer, tarball, bundle: 15 GB); with
# less headroom the kubelet's disk-pressure eviction wipes the cluster.
readonly FREE_GB="$(df --output=avail -BG "${OMTS_DIR}/bazel-bin/" | tail -1 | tr -dc 0-9)"
if (( FREE_GB < 45 )); then
  say "only ${FREE_GB} GB free on the Bazel output disk, need 45: stopping"
  exit 1
fi
readonly PE_BIN="${OMTS_DIR}/bazel-bin/external/intrinsic-core+/${PE}"
(cd "${OMTS_DIR}" && bazel build -c opt \
  "--override_module=intrinsic-core=${CORE_AMD_PIN_DIR}" \
  --@intrinsic-core//bazel:gpu_backend=hip \
  "@intrinsic-core//${PE}:nvidia_pose_estimator_service_amd_asset") \
  > "${LOG_DIR}/recover-pe.log" 2>&1
say "pose estimator build exit $?"
# The tarball and the wheel layer are not needed once the bundle exists.
rm -f "${PE_BIN:?}/_nvidia_pose_estimator_amd_image_tarball/tarball.tar" \
  "${OMTS_DIR:?}/bazel-bin/external/intrinsic-core+/bazel/rocm/rocm_site_packages_layer_py311.tar"
inctl asset install "--address=${ADDRESS}" \
  "${PE_BIN}/nvidia_pose_estimator_service_amd_asset.bundle.tar" 2>&1 \
  | grep -E "Finished|rror|Report" | tail -2 | cut -c1-200 | tee -a "${LOG}"
rm -f "${PE_BIN:?}/nvidia_pose_estimator_service_amd_asset.bundle.tar"

# The solution deploy of step 2 installs the stock simulator, whose Mesa does
# not know the Ryzen AI iGPUs and whose GPU request a local cluster drops.
# Replace it with the AMD build: Mesa 25 and a required amd.com/gpu.
readonly GZ=intrinsic/simulation/gazebo/asset
(cd "${OMTS_DIR}" && bazel build -c opt \
  "--override_module=intrinsic-core=${CORE_AMD_PIN_DIR}" \
  --@intrinsic-core//bazel:gpu_backend=hip \
  "@intrinsic-core//${GZ}:gazebo_simulator_type") \
  > "${LOG_DIR}/recover-gz.log" 2>&1
say "simulator build exit $?"
inctl asset install "--address=${ADDRESS}" \
  "${OMTS_DIR}/bazel-bin/external/intrinsic-core+/${GZ}/gazebo_simulator_type.bundle.tar" 2>&1 \
  | grep -E "Finished|rror" | tail -1 | cut -c1-200 | tee -a "${LOG}"
# An idle Bazel server holds several GB that the model compilation needs.
bazel shutdown >/dev/null 2>&1
(cd "${OMTS_DIR}" && bazel shutdown >/dev/null 2>&1)

say "5/5 recreate the service instance from the AMD asset"
inctl service delete "--address=${ADDRESS}" nvidia_pose_estimator_service 2>&1 \
  | tail -1 | cut -c1-120 | tee -a "${LOG}"
inctl service add "--address=${ADDRESS}" ai.intrinsic.nvidia_pose_estimator_service \
  --name=nvidia_pose_estimator_service 2>&1 | tail -1 | cut -c1-160 | tee -a "${LOG}"
# A pod stuck in ImagePullBackOff blocks the statefulset's rolling update.
kubectl delete pod -n app-resources "${PE_POD}" --wait=false >/dev/null 2>&1
until kubectl get pod -n app-resources "${PE_POD}" \
  -o jsonpath='{.status.containerStatuses[0].state}' 2>/dev/null | grep -q running; do
  sleep 5
done
lease_gc

say "pods: $(kubectl get pods -A --no-headers | awk '{print $4}' | sort | uniq -c | tr '\n' ' ')"
say "DONE; the pose estimator now compiles its models (see: kubectl logs -n app-resources ${PE_POD})"
