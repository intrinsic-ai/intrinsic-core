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
# an eviction: Intrinsic Core, the OMTS solution in simulation built for the
# AMD GPU, the pose estimator model assets, and the pose estimator's service
# instance. Run as the user who owns the checkouts.
#
# Environment (defaults match the development machine):
#   CORE_DIR        intrinsic-core checkout on the AMD_acceleration branch, LFS
#                   pulled. The branch is based on the release OMTS pins: the
#                   pose estimator must match the train service that registers
#                   estimators, or their text prompt is not read
#   OMTS_DIR        intrinsic-omts checkout
#   CORE_DEPLOYER   unpacked `intrinsic-base` release binary
#   SAM3_MODELS_DIR directory with the exported SAM 3 ONNX files
#   ROOT_RUN        command prefix that runs a script as root
#   LOG_DIR         where the step logs go
#   ESTIMATOR_PROMPT, ESTIMATOR_CONFIDENCE  registration of the workpiece estimator
#   WITH_INFERENCE_SERVICE=1  also build and install the AMD inference service
#   WITH_FOUNDATIONSTEREO_PYTORCH=1  pose estimator image with PyTorch ROCm (3 GB
#                   more) and FoundationStereo from NVIDIA's PyTorch checkpoint

set -u
readonly SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
readonly CORE_DIR="${CORE_DIR:-${HOME}/GitHub/intrinsic-core}"
readonly OMTS_DIR="${OMTS_DIR:-${HOME}/GitHub/intrinsic-omts}"
readonly CORE_DEPLOYER="${CORE_DEPLOYER:-/mnt/models/opt/intrinsic-base-20261022/intrinsic-base}"
readonly SAM3_MODELS_DIR="${SAM3_MODELS_DIR:-/mnt/models/opt/sam3_models}"
readonly ROOT_RUN="${ROOT_RUN:-sudo systemd-run --wait --pipe --collect --quiet --}"
readonly LOG_DIR="${LOG_DIR:-/mnt/models/opt}"
readonly ADDRESS="${ADDRESS:-localhost:17080}"
readonly ESTIMATOR_PROMPT="${ESTIMATOR_PROMPT:-block}"
readonly ESTIMATOR_CONFIDENCE="${ESTIMATOR_CONFIDENCE:-0.5}"
readonly PE=intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator
readonly PE_POD=rs-nvidia-pose-estimator-service-0
readonly LOG="${LOG_DIR}/recover.log"
STEREO_FLAG=""
STEREO_ASSET=foundationstereo
if [[ "${WITH_FOUNDATIONSTEREO_PYTORCH:-0}" == 1 ]]; then
  STEREO_FLAG="--@intrinsic-core//${PE}:foundationstereo_pytorch=True"
  STEREO_ASSET=foundationstereo_pytorch
fi
readonly STEREO_FLAG STEREO_ASSET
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

say "1/4 Intrinsic Core"
(cd "$(dirname "${CORE_DEPLOYER}")" && sg containerd -c "${CORE_DEPLOYER}") \
  > "${LOG_DIR}/recover-core.log" 2>&1
say "core exit $?"
lease_gc

say "2/4 OMTS solution (sim) from the AMD build"
# With the AMD backend the solution's own targets yield the AMD pose estimator
# (MIGraphX) and simulator (Mesa 25), both requesting amd.com/gpu. The first
# build holds the pose estimator image three times (15 GB).
readonly FREE_GB="$(df --output=avail -BG "${OMTS_DIR}/bazel-bin/" | tail -1 | tr -dc 0-9)"
if (( FREE_GB < 45 )); then
  say "only ${FREE_GB} GB free on the Bazel output disk, need 45: stopping"
  exit 1
fi
(cd "${OMTS_DIR}" && sg containerd -c "bazel run //:omts_solution -c opt \
  --override_module=intrinsic-core=${CORE_DIR} \
  --override_module=intrinsic_apis=${CORE_DIR}/intrinsic_apis \
  --@intrinsic-core//bazel:gpu_backend=hip ${STEREO_FLAG} \
  -- --address=${ADDRESS} --operation_mode=sim") > "${LOG_DIR}/recover-omts.log" 2>&1
say "omts exit $?"
# Redeploying on a running cluster resets the belief world without restarting
# Gazebo; reset both worlds so the workpiece returns to the infeed tray.
inctl world reset "--address=${ADDRESS}" 2>&1 | tail -1 | cut -c1-160 | tee -a "${LOG}"
# The deployed image is in the cluster registry; its two packaging copies
# (7 GB each with PyTorch) are only rebuilt when the image changes.
readonly PE_BIN="${OMTS_DIR}/bazel-bin/external/intrinsic-core+/${PE}"
rm -f "${PE_BIN:?}/nvidia_pose_estimator_service_asset.bundle.tar" \
  "${PE_BIN:?}/_nvidia_pose_estimator_amd_image_tarball/tarball.tar"
lease_gc

say "3/4 model data assets"
cd "${CORE_DIR}"
bazel build "--//${PE}:download_weights=True" \
  "--repo_env=NVIDIA_POSE_ESTIMATOR_MODELS_DIR=${SAM3_MODELS_DIR}" \
  "//${PE}:foundationpose_model_data_asset" \
  "//${PE}:${STEREO_ASSET}_model_data_asset" \
  "//${PE}:sam3_model_data_asset" > "${LOG_DIR}/recover-models.log" 2>&1
say "models build exit $?"
for asset in foundationpose "${STEREO_ASSET}" sam3; do
  inctl asset install "--address=${ADDRESS}" \
    "bazel-bin/${PE}/${asset}_model_data_asset.bundle.tar" 2>&1 \
    | grep -E "Finished|rror" | tail -1 | cut -c1-160 | tee -a "${LOG}"
done
rm -f "bazel-bin/${PE}/sam3_model_data_asset.bundle.tar"

# An idle Bazel server holds several GB that the model compilation needs.
bazel shutdown >/dev/null 2>&1
(cd "${OMTS_DIR}" && bazel shutdown >/dev/null 2>&1)

say "4/4 wait for the pose estimator"
# The service resolves its model assets when its instance is created; they
# were installed after the solution, so recreate the instance.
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

# Optional: the inference service (Triton with the ROCm 10.2 layer). The demo
# does not use it; the regression suite tests it when it is installed. The
# image is 10 GB and held three times while packaging.
if [[ "${WITH_INFERENCE_SERVICE:-0}" == 1 ]]; then
  # With new model assets the pose estimator compiles its models now and
  # needs the host memory a Bazel build would take.
  say "wait for the pose estimator warmup"
  until kubectl logs -n app-resources "${PE_POD}" --tail=200 2>/dev/null \
    | grep -q "Warmup Resident"; do
    sleep 20
  done
  say "inference service asset"
  readonly IS=intrinsic_inference/assets/inference_service
  readonly IS_BIN="${OMTS_DIR}/bazel-bin/external/intrinsic-core+"
  (cd "${OMTS_DIR}" && bazel build -c opt "--override_module=intrinsic-core=${CORE_DIR}" \
    "--override_module=intrinsic_apis=${CORE_DIR}/intrinsic_apis" \
    --@intrinsic-core//bazel:gpu_backend=hip \
    "@intrinsic-core//${IS}:inference_service_amd_asset") > "${LOG_DIR}/recover-inference.log" 2>&1
  say "inference service build exit $?"
  rm -f "${IS_BIN:?}/bazel/rocm/rocm_site_packages_layer.tar" \
    "${IS_BIN:?}/${IS:?}/_triton_inference_server_amd_image_tarball/tarball.tar"
  sg containerd -c "inctl asset install --address=${ADDRESS} \
    ${IS_BIN}/${IS}/inference_service_amd_asset.bundle.tar" 2>&1 \
    | grep -E "Finished|rror" | tail -1 | cut -c1-160 | tee -a "${LOG}"
  rm -f "${IS_BIN:?}/${IS:?}/inference_service_amd_asset.bundle.tar"
  lease_gc
fi

# A solution deploy removes registered pose estimators. The upstream prompt
# "cuboid" with threshold 0.15 does not detect the workpiece in the simulated
# camera image ("Known limits" in amd_port_report.md), hence these defaults.
say "register the workpiece pose estimator"
(cd "${OMTS_DIR}" && bazel run -c opt "--override_module=intrinsic-core=${CORE_DIR}" \
  "--override_module=intrinsic_apis=${CORE_DIR}/intrinsic_apis" \
  "@intrinsic-core//intrinsic_perception/intrinsic/perception/service/tools:register_using_ioc_train_service" -- \
  "--address=${ADDRESS}" --scene_object_id=ai.intrinsic.raw_stock_2x3x5 \
  --pose_estimator_id=ai.intrinsic.raw_stock_2x3x5_estimator_text \
  "--confidence_threshold=${ESTIMATOR_CONFIDENCE}" \
  --visibility_threshold=0.15 "--text_prompt=${ESTIMATOR_PROMPT}") \
  > "${LOG_DIR}/recover-register.log" 2>&1
rc=$?
say "register exit ${rc}"
if (( rc != 0 )); then
  say "register failed: see ${LOG_DIR}/recover-register.log"
  exit 1
fi

say "pods: $(kubectl get pods -A --no-headers | awk '{print $4}' | sort | uniq -c | tr '\n' ' ')"
say "DONE; the pose estimator now compiles its models (see: kubectl logs -n app-resources ${PE_POD})"
