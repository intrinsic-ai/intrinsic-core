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

# Regression suite for Intrinsic Core on an AMD GPU workstation.
#
#   run_regression.sh [kernels] [models] [cluster]     (default: all three)
#
# kernels  The HIP build of the perception GPU kernels against their CPU
#          references (bazel test, needs the GPU and PARITY_PYTHON, whose
#          rocm-sdk-core package is the ROCm 10.2 runtime the tests load).
# models   Each ONNX model on the MIGraphX provider against the CPU provider
#          (model_parity.py, needs the GPU and PARITY_PYTHON).
# cluster  The deployed OMTS demo: pod health and GPU requests, one pose
#          estimation against the expected pose, the inference service end to
#          end, one vision-guided cycle. Needs the cluster brought up by
#          ../recover_and_install.sh.
#
# Prints one PASS/FAIL/SKIP line per check and exits non-zero on any FAIL.
#
# Environment (defaults match the development machine):
#   CORE_DIR, OMTS_DIR, ADDRESS, LOG_DIR
#                     as in ../recover_and_install.sh
#   PARITY_PYTHON     Python with bazel/rocm/requirements_rocm_10_2_py311.txt
#                     and tritonclient[grpc] installed
#   FP_MODELS_DIR     directory with refiner_net.onnx and score_net.onnx
#   SAM3_MODELS_DIR   exported SAM 3 ONNX files; only used with WITH_SAM3=1
#                     (their compilation needs about 21 GB of memory)
#   EXPECTED_POSE     "x y z" of the workpiece in the camera frame after a
#                     scene reset, in metres
#   POSE_TOLERANCE_M  allowed distance from EXPECTED_POSE (default 0.005)

set -u
readonly SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
readonly CORE_DIR="${CORE_DIR:-${HOME}/GitHub/intrinsic-core}"
readonly OMTS_DIR="${OMTS_DIR:-${HOME}/GitHub/intrinsic-omts}"
readonly ADDRESS="${ADDRESS:-localhost:17080}"
readonly LOG_DIR="${LOG_DIR:-/mnt/models/opt/tests/regression}"
readonly PARITY_PYTHON="${PARITY_PYTHON:-/mnt/models/venvs/amd-ort/bin/python}"
readonly FP_MODELS_DIR="${FP_MODELS_DIR:-/mnt/models/opt/tests/inference/models}"
readonly SAM3_MODELS_DIR="${SAM3_MODELS_DIR:-/mnt/models/opt/sam3_models}"
readonly EXPECTED_POSE="${EXPECTED_POSE:--0.0833 0.0129 0.5625}"
readonly POSE_TOLERANCE_M="${POSE_TOLERANCE_M:-0.005}"
readonly GPU="amd.com/gpu"
readonly TESTDATA=intrinsic_inference/assets/inference_service/testdata/amd
readonly PE=intrinsic_perception/intrinsic/perception/service
readonly ESTIMATOR=ai.intrinsic.raw_stock_2x3x5_estimator_text
export PATH="${HOME}/.local/bin:${PATH}" KUBECONFIG="${KUBECONFIG:-${HOME}/.kube/config}"
mkdir -p "${LOG_DIR}"

failures=0
report() {  # report PASS|FAIL|SKIP <check> [detail]
  printf '%-4s %-28s %s\n' "$1" "$2" "${3:-}"
  [[ "$1" == FAIL ]] && failures=$((failures + 1))
  return 0
}

omts_bazel() {  # bazel in the OMTS workspace against this checkout
  (cd "${OMTS_DIR}" && bazel "$1" -c opt \
    "--override_module=intrinsic-core=${CORE_DIR}" \
    "--override_module=intrinsic_apis=${CORE_DIR}/intrinsic_apis" "${@:2}")
}

tier_kernels() {
  local target name rocm_lib
  # The tests load the ROCm 10.2 runtime of the Python environment, the
  # package the images carry (//bazel/rocm:rocm_core_layer), not whichever
  # ROCm release the host's loader configuration names.
  if ! rocm_lib="$("${PARITY_PYTHON}" -c 'import os, _rocm_sdk_core
print(os.path.join(os.path.dirname(_rocm_sdk_core.__file__), "lib"))' \
      2> "${LOG_DIR}/kernels-rocm-runtime.log")"; then
    report FAIL kernels "no ROCm 10.2 runtime in PARITY_PYTHON, see ${LOG_DIR}/kernels-rocm-runtime.log"
    return
  fi
  for target in \
    //intrinsic_perception/intrinsic/perception/gpu/cuda_hdr:hdr_mertens_test \
    //intrinsic_perception/intrinsic/perception/gpu/cuda_image_proc:image_proc_test; do
    name="${target##*:}"
    if (cd "${CORE_DIR}" && bazel test --//bazel:gpu_backend=hip --test_output=errors \
        "--test_env=LD_LIBRARY_PATH=${rocm_lib}" \
        "${target}") > "${LOG_DIR}/kernels-${name}.log" 2>&1; then
      report PASS "kernels/${name}"
    else
      report FAIL "kernels/${name}" "see ${LOG_DIR}/kernels-${name}.log"
    fi
  done
}

tier_models() {
  if [[ ! -x "${PARITY_PYTHON}" ]]; then
    report SKIP models "PARITY_PYTHON not found: ${PARITY_PYTHON}"
    return
  fi
  local specs=("smallnet=${CORE_DIR}/${TESTDATA}/smallnet.onnx@1e-2") line
  if [[ -f "${FP_MODELS_DIR}/refiner_net.onnx" ]]; then
    specs+=("fp_refiner=${FP_MODELS_DIR}/refiner_net.onnx:batch_size=42")
  else
    report SKIP models/fp_refiner "no ${FP_MODELS_DIR}/refiner_net.onnx"
  fi
  if [[ -f "${FP_MODELS_DIR}/score_net.onnx" ]]; then
    specs+=("fp_scorer=${FP_MODELS_DIR}/score_net.onnx:batch_size=42")
  else
    report SKIP models/fp_scorer "no ${FP_MODELS_DIR}/score_net.onnx"
  fi
  if [[ "${WITH_SAM3:-0}" == 1 ]]; then
    specs+=("sam3_vision=${SAM3_MODELS_DIR}/sam3_vision_encoder.onnx"
            "sam3_text=${SAM3_MODELS_DIR}/sam3_text_encoder.onnx")
  fi
  "${PARITY_PYTHON}" "${SCRIPT_DIR}/model_parity.py" "${specs[@]}" \
    2> "${LOG_DIR}/models.log" | while read -r line; do
    report "${line%% *}" "models/$(cut -d' ' -f2 <<<"${line}" | tr -d :)" \
      "$(cut -d' ' -f3- <<<"${line}")"
    [[ "${line%% *}" == FAIL ]] && echo fail >> "${LOG_DIR}/.models_failed"
  done
  if [[ -f "${LOG_DIR}/.models_failed" ]]; then
    failures=$((failures + $(wc -l < "${LOG_DIR}/.models_failed")))
    rm -f "${LOG_DIR}/.models_failed"
  fi
}

check_pods() {
  local bad
  bad="$(kubectl get pods -A --no-headers 2>/dev/null | grep -vcE 'Running|Completed')"
  if [[ "${bad}" == 0 ]]; then
    report PASS cluster/pods "all running"
  else
    report FAIL cluster/pods "${bad} pod(s) not running"
  fi
}

check_gpu_requests() {
  local limits nvidia pod
  limits="$(kubectl get pods -A -o \
    jsonpath='{range .items[*]}{.metadata.name}{" "}{.spec.containers[*].resources.limits}{"\n"}{end}')"
  nvidia="$(grep -c 'nvidia.com/gpu' <<<"${limits}")"
  if [[ "${nvidia}" != 0 ]]; then
    report FAIL cluster/gpu-requests "${nvidia} pod(s) request nvidia.com/gpu"
    return
  fi
  for pod in rs-gazebo-simulator-0 rs-nvidia-pose-estimator-service-0; do
    if ! grep -q "^${pod} .*${GPU}" <<<"${limits}"; then
      report FAIL cluster/gpu-requests "${pod} has no ${GPU} limit"
      return
    fi
  done
  report PASS cluster/gpu-requests "simulator and pose estimator on ${GPU}, none on nvidia.com/gpu"
}

check_pose() {
  local log="${LOG_DIR}/cluster-pose.log" score pose
  omts_bazel run //tools/world:apply_scene_updates -- "--address=${ADDRESS}" \
    --setup omts --reset_sim > "${LOG_DIR}/cluster-reset.log" 2>&1
  omts_bazel run "@intrinsic-core//${PE}/tools:run_pose_estimation" -- \
    "--address=${ADDRESS}" --service_name=nvidia_pose_estimator_service \
    --cameras=orbbec_camera:1,4 "--pose_estimator_id=${ESTIMATOR}" > "${log}" 2>&1
  score="$(grep -A2 'Detection #1' "${log}" | awk '/Score:/{print $2}')"
  pose="$(grep -A4 'Detection #1' "${log}" | grep -A1 'Translation' | tail -1 | tr -d '[],')"
  if [[ -z "${score}" ]]; then
    report FAIL cluster/pose-estimation "no detection, see ${log}"
    return
  fi
  local detail
  if detail="$(python3 - "${score}" "${POSE_TOLERANCE_M}" ${pose} ${EXPECTED_POSE} <<'PY'
import math, sys
score, tol, *v = map(float, sys.argv[1:])
dist = math.dist(v[:3], v[3:])
print(f"score {score:.3f}, {dist * 1000:.1f} mm from the expected pose")
sys.exit(0 if score >= 0.9 and dist <= tol else 1)
PY
  )"; then
    report PASS cluster/pose-estimation "${detail}"
  else
    report FAIL cluster/pose-estimation "${detail:-see ${log}}"
  fi
}

check_inference_service() {
  local log="${LOG_DIR}/cluster-inference.log" bin model ok=1 i
  : > "${log}"
  if ! inctl asset list --address "${ADDRESS}" 2>/dev/null | grep -q inference_service_amd; then
    report SKIP cluster/inference-service "asset ai.intrinsic.inference_service_amd not installed"
    return
  fi
  (cd "${OMTS_DIR}" && bazel build -c opt \
    "--override_module=intrinsic-core=${CORE_DIR}" \
    "--override_module=intrinsic_apis=${CORE_DIR}/intrinsic_apis" \
    "@intrinsic-core//${TESTDATA}:smallnet_gpu" "@intrinsic-core//${TESTDATA}:smallnet_cpu" \
    "@intrinsic-core//${TESTDATA}:refiner_gpu" "@intrinsic-core//${TESTDATA}:refiner_cpu") \
    >> "${log}" 2>&1 || ok=0
  bin="${OMTS_DIR}/bazel-bin/external/intrinsic-core+/${TESTDATA}"
  # Models first, then the service: its first reconciliation then sees the
  # final set, which avoids upstream's load/unload race (intrinsic-core #14).
  for model in smallnet_gpu smallnet_cpu refiner_gpu refiner_cpu; do
    inctl asset install "--address=${ADDRESS}" "${bin}/${model}.bundle.tar" >> "${log}" 2>&1 || ok=0
  done
  inctl service add "--address=${ADDRESS}" ai.intrinsic.inference_service_amd \
    --name=inference_service >> "${log}" 2>&1
  # The first load compiles the GPU models; poll until all four answer.
  for i in $(seq 1 40); do
    "${PARITY_PYTHON}" "${CORE_DIR}/${TESTDATA}/oip_client.py" "${ADDRESS}" 1 \
      ai.intrinsic.amd_test_ inference_service > /dev/null 2>&1 && break
    sleep 10
  done
  if [[ "${ok}" == 1 ]] && "${PARITY_PYTHON}" "${CORE_DIR}/${TESTDATA}/oip_client.py" \
      "${ADDRESS}" 20 ai.intrinsic.amd_test_ inference_service >> "${log}" 2>&1; then
    report PASS cluster/inference-service "$(grep '^refiner:' "${log}" | tail -1)"
  else
    report FAIL cluster/inference-service "see ${log}"
  fi
  kubectl -n app-resources logs rs-inference-service-0 --all-containers \
    > "${LOG_DIR}/cluster-inference-service.log" 2>&1
  inctl service delete "--address=${ADDRESS}" inference_service >> "${log}" 2>&1
  for model in smallnet_gpu smallnet_cpu refiner_gpu refiner_cpu; do
    inctl asset uninstall --address "${ADDRESS}" "ai.intrinsic.amd_test_${model}" >> "${log}" 2>&1
  done
}

check_cycle() {
  local log="${LOG_DIR}/cluster-cycle.log"
  "${OMTS_DIR}/tools/benchmark/capture_run.sh" 1 configs/omts/app_config.yaml > "${log}" 2>&1
  if grep -q 'result: success' "${log}"; then
    report PASS cluster/vision-cycle "$(grep 'wall time' "${log}" | sed 's/^- //')"
  else
    report FAIL cluster/vision-cycle "see ${log}"
  fi
}

tier_cluster() {
  if ! kubectl get nodes > /dev/null 2>&1; then
    report SKIP cluster "no cluster reachable"
    return
  fi
  check_pods
  check_gpu_requests
  check_pose
  check_inference_service
  check_cycle
}

tiers=("$@")
[[ ${#tiers[@]} -eq 0 ]] && tiers=(kernels models cluster)
for tier in "${tiers[@]}"; do
  case "${tier}" in
    kernels) tier_kernels ;;
    models) tier_models ;;
    cluster) tier_cluster ;;
    *) echo "unknown tier: ${tier}" >&2; exit 2 ;;
  esac
done
echo "---"
if [[ "${failures}" == 0 ]]; then echo "RESULT: PASS"; else echo "RESULT: FAIL (${failures})"; fi
exit $((failures > 0))
