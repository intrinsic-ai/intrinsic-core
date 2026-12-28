#!/usr/bin/env bash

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

# Script to set up a kind (Kubernetes in Docker/Podman) cluster for
# Intrinsic Open Core.
set -euo pipefail

readonly KIND_VERSION="v0.33.0"
readonly KIND_NODE_IMAGE="docker.io/kindest/node:v1.36.4@sha256:099e049362a1526b2db71494e1947aae99bd16290d7c895f2b7ea312e3cbfaed"
readonly SOCAT_IMAGE="docker.io/alpine/socat:1.8.0.1"
readonly HELM_VERSION="v4.2.3"
readonly K9S_VERSION="v0.51.0"
readonly ISTIO_VERSION="1.29.6"
readonly CHART_ASSIGNMENT_CONTROLLER_VERSION="0.1.0-cf378be"
readonly PROMETHEUS_OPERATOR_CRDS_VERSION="30.0.1"
readonly NVIDIA_DEVICE_PLUGIN_VERSION="0.20.1"
readonly ISTIO_HTTP_EXTERNAL_NODEPORT="30080"
readonly ISTIO_ZENOH_NODEPORT="30447"
readonly DEFAULT_CLUSTER_NAME="intrinsic"
readonly MAX_UNIX_SOCKET_PATH_LEN=104

IOC_KIND_CLUSTER_NAME="${IOC_KIND_CLUSTER_NAME:-${DEFAULT_CLUSTER_NAME}}"
IOC_KIND_PROVIDER="${IOC_KIND_PROVIDER:-auto}"
IOC_KIND_GPU="${IOC_KIND_GPU:-false}"
IOC_KIND_LISTEN_ADDRESS="${IOC_KIND_LISTEN_ADDRESS:-0.0.0.0}"
IOC_KIND_NO_HOST_PORTS="${IOC_KIND_NO_HOST_PORTS:-false}"
IOC_BIN_DIR="${IOC_BIN_DIR:-${HOME}/.local/bin}"

WORK_DIR=""
AUTH_DIR=""
REGISTRY_CONFIG=""
HOST_OS=""
HOST_ARCH=""
CONTAINER_CLI=""

function show_help() {
  cat << 'EOF'
Usage: setup_kind.sh [OPTIONS]

Sets up a Docker- or Podman-backed kind cluster and Istio/controller stack for
Intrinsic Open Core.

Options:
  --provider <auto|docker|podman>
                 Container runtime provider (default: auto)
  --gpu          Enable NVIDIA GPU passthrough inside the kind node (Linux +
                 Docker only)
  --listen-address <addr>
                 Host IP address to bind exposed ports (default: 0.0.0.0)
  --no-host-ports
                 Do not bind fixed host ports in kind extraPortMappings
                 (for running parallel clusters; use kubectl port-forward)
  --delete       Delete the kind cluster, proxy container, data directory, and
                 containerd socket
  -h, --help     Show this help message

Environment variables:
  IOC_KIND_CLUSTER_NAME    kind cluster name (default: intrinsic)
  IOC_KIND_PROVIDER        Container runtime provider (default: auto)
  IOC_KIND_GPU             Enable GPU passthrough: true/false (default: false)
  IOC_KIND_LISTEN_ADDRESS  Host IP address for port mappings (default: 0.0.0.0)
  IOC_KIND_NO_HOST_PORTS   Disable host extraPortMappings: true/false (default: false)
  IOC_BIN_DIR              Directory for CLI tools (default: ${HOME}/.local/bin)
EOF
}

function detect_platform() {
  local uname_s uname_m
  uname_s=$(uname -s)
  case "${uname_s}" in
    Linux)
      HOST_OS="linux"
      ;;
    Darwin)
      HOST_OS="darwin"
      ;;
    *)
      echo "Error: Unsupported OS '${uname_s}'. Only Linux and macOS are" \
        "supported." >&2
      exit 1
      ;;
  esac

  uname_m=$(uname -m)
  case "${uname_m}" in
    x86_64|amd64)
      HOST_ARCH="amd64"
      ;;
    aarch64|arm64)
      HOST_ARCH="arm64"
      ;;
    *)
      echo "Error: Unsupported architecture '${uname_m}'." \
        "Only x86_64/amd64 and arm64/aarch64 are supported." >&2
      exit 1
      ;;
  esac
}

function kind_sha256() {
  case "${HOST_OS}-${HOST_ARCH}" in
    linux-amd64)
      echo "aee6151561422756b764a4ae28e7f44cda5af5a9eead3cc9985112b1de8d8e0d"
      ;;
    linux-arm64)
      echo "20022bee6cfcd5086cb7234d218e3454e6090022f2a8f55d1fa7fcf42c3867a2"
      ;;
    darwin-amd64)
      echo "5a99f26f57246dc9319dd294803313197a0f34d33c525b3ea8b655db5916ece0"
      ;;
    darwin-arm64)
      echo "0c8c7dbe5e23594a198b786c4bc13dacc101fa6196b0cb0b23a1ca44e61f4b4f"
      ;;
  esac
}

function helm_sha256() {
  case "${HOST_OS}-${HOST_ARCH}" in
    linux-amd64)
      echo "e9b88b4ee95b18c706839c28d3a0220e5bc470e9cd9262410c90793c45ff8b7c"
      ;;
    linux-arm64)
      echo "21abd9354d39b2cd79a8d76be6912cd137a983cbf997193503fb8a6a6e2f2785"
      ;;
    darwin-amd64)
      echo "ff3ac86755a45f3422473bc1200776aac0fe04c5766abe6ca66699f7b564b23b"
      ;;
    darwin-arm64)
      echo "048ecf5ad3160f83d918f9fe945238d2132b079640f7b106175331c25f242c64"
      ;;
  esac
}

function k9s_sha256() {
  case "${HOST_OS}-${HOST_ARCH}" in
    linux-amd64)
      echo "c3752ad51a5a4015a113819c4eeb6e55a4d0e4b8e652494797532f6fc8161dd7"
      ;;
    linux-arm64)
      echo "3ee05c82e5f9198928a4e86133608ba6a2c10a2244d6a7789e820f78319d640c"
      ;;
    darwin-amd64)
      echo "7e8802c57c45a0cd389e8fc38472243fe4cf48d8ad5957e189ce370e19e5eda0"
      ;;
    darwin-arm64)
      echo "9b8c0e8f461e5d33aeee43a67f5ef4aff646a008a786887b8266cbb153c610cc"
      ;;
  esac
}

function istio_archive_name() {
  case "${HOST_OS}-${HOST_ARCH}" in
    linux-amd64)
      echo "istioctl-${ISTIO_VERSION}-linux-amd64.tar.gz"
      ;;
    linux-arm64)
      echo "istioctl-${ISTIO_VERSION}-linux-arm64.tar.gz"
      ;;
    darwin-amd64)
      echo "istioctl-${ISTIO_VERSION}-osx.tar.gz"
      ;;
    darwin-arm64)
      echo "istioctl-${ISTIO_VERSION}-osx-arm64.tar.gz"
      ;;
  esac
}

function istio_sha256() {
  case "${HOST_OS}-${HOST_ARCH}" in
    linux-amd64)
      echo "d260852df36a987d278a0c530a9438e9c410b436e20204c13fcb0042dbc253a9"
      ;;
    linux-arm64)
      echo "033c21c7565d6966a74de09b6c09a8e358a2332d8d8b31e0a28077f02e8d48c7"
      ;;
    darwin-amd64)
      echo "fca44c29ed4a1007ebf55dd51b959cdfce7e3cda0a25011bc5f362b034d7e1af"
      ;;
    darwin-arm64)
      echo "9397a75fc719bf42ac394abb0bcf76a15f26174166f5944c9c49411ac4cf86dc"
      ;;
  esac
}

function verify_sha256() {
  local expected="$1"
  local file_path="$2"
  local actual=""
  if command -v sha256sum >/dev/null 2>&1; then
    actual=$(sha256sum "${file_path}" | awk '{print $1}')
  elif command -v shasum >/dev/null 2>&1; then
    actual=$(shasum -a 256 "${file_path}" | awk '{print $1}')
  else
    echo "Error: Missing sha256sum or shasum for checksum verification." >&2
    exit 1
  fi
  if [[ "${actual}" != "${expected}" ]]; then
    echo "Error: SHA-256 mismatch for '${file_path}'." >&2
    echo "  Expected: ${expected}" >&2
    echo "  Actual:   ${actual}" >&2
    exit 1
  fi
}

function write_kind_config() {
  local target_file="$1"
  local var_apps_dir="$2"
  {
    cat << EOF
kind: Cluster
apiVersion: kind.x-k8s.io/v1alpha4
nodes:
- role: control-plane
  image: ${KIND_NODE_IMAGE}
  extraMounts:
  - hostPath: ${var_apps_dir}
    containerPath: /var/apps
EOF
    if [[ "${IOC_KIND_GPU}" == "true" ]]; then
      cat << 'EOF'
  - hostPath: /dev/null
    containerPath: /var/run/nvidia-container-devices/all
EOF
    fi
    if [[ "${IOC_KIND_NO_HOST_PORTS}" != "true" ]]; then
      cat << EOF
  extraPortMappings:
  - containerPort: ${ISTIO_HTTP_EXTERNAL_NODEPORT}
    hostPort: 17080
    listenAddress: "${IOC_KIND_LISTEN_ADDRESS}"
    protocol: TCP
  - containerPort: ${ISTIO_ZENOH_NODEPORT}
    hostPort: 7447
    listenAddress: "${IOC_KIND_LISTEN_ADDRESS}"
    protocol: TCP
  - containerPort: ${ISTIO_ZENOH_NODEPORT}
    hostPort: 17447
    listenAddress: "${IOC_KIND_LISTEN_ADDRESS}"
    protocol: TCP
  - containerPort: 17127
    hostPort: 17127
    listenAddress: "${IOC_KIND_LISTEN_ADDRESS}"
    protocol: TCP
  - containerPort: 32123
    hostPort: 32123
    listenAddress: "${IOC_KIND_LISTEN_ADDRESS}"
    protocol: UDP
EOF
    fi
    cat << 'EOF'
  kubeadmConfigPatches:
  - |
    kind: KubeletConfiguration
    evictionHard:
      memory.available: "100Mi"
      nodefs.available: "5Gi"
      imagefs.available: "5Gi"
    imageGCHighThresholdPercent: 99
    imageGCLowThresholdPercent: 98
EOF
  } > "${target_file}"
}

function write_istio_config() {
  local target_file="$1"
  cat << EOF > "${target_file}"
apiVersion: install.istio.io/v1alpha1
kind: IstioOperator
spec:
  # The "default" profile includes the ingress gateway.
  profile: default

  values:
    global:
      logging:
        level: all:warn
      istioNamespace: app-ingress

    gateways:
      istio-ingressgateway:
        autoscaleEnabled: false
    pilot:
      autoscaleEnabled: false
      env:
        # Disable leader election to reduce disk I/O on small clusters without
        # multiple Istio replicas.
        ENABLE_LEADER_ELECTION: "false"

  meshConfig:
    # from default
    defaultConfig:
      proxyMetadata: {}
    enablePrometheusMerge: true

    # Set this field to "/dev/stdout" to enable access logging.
    accessLogFile: ""
    # meshConfig.rootNamespace should match values.global.istioNamespace.
    rootNamespace: app-ingress
    accessLogFormat: |
      {"authority": "%REQ(:AUTHORITY)%", "start_time": "%START_TIME%", "bytes_received": "%BYTES_RECEIVED%", "bytes_sent": "%BYTES_SENT%", "downstream_local_address": "%DOWNSTREAM_LOCAL_ADDRESS%", "downstream_remote_address": "%DOWNSTREAM_REMOTE_ADDRESS%", "duration": "%DURATION%", "istio_policy_status": "%DYNAMIC_METADATA(istio.mixer:status)%", "method": "%REQ(:METHOD)%", "path": "%REQ(X-ENVOY-ORIGINAL-PATH?:PATH)%", "protocol": "%PROTOCOL%", "request_id": "%REQ(X-REQUEST-ID)%", "requested_server_name": "%REQUESTED_SERVER_NAME%", "response_code": "%RESPONSE_CODE%", "response_flags": "%RESPONSE_FLAGS%", "route_name": "%ROUTE_NAME%", "start_time": "%START_TIME%", "upstream_cluster": "%UPSTREAM_CLUSTER%", "upstream_host": "%UPSTREAM_HOST%", "upstream_local_address": "%UPSTREAM_LOCAL_ADDRESS%", "upstream_service_time": "%RESP(X-ENVOY-UPSTREAM-SERVICE-TIME)%", "upstream_transport_failure_reason": "%UPSTREAM_TRANSPORT_FAILURE_REASON%", "user_agent": "%REQ(USER-AGENT)%", "x_forwarded_for": "%REQ(X-FORWARDED-FOR)%", "x_icon_instance_name": "%REQ(x-icon-instance-name)%", "x_resource_instance_name": "%REQ(x-resource-instance-name)%"}

  components:
    base:
      enabled: true
    cni:
      enabled: false
    pilot:
      enabled: true

    ingressGateways:
      - name: istio-ingressgateway
        enabled: true
        k8s:
          service:
            type: NodePort
            ports:
            # Expose port 80 for in-cluster services
            # (istio-ingressgateway.app-ingress.svc.cluster.local:80).
            - port: 80
              targetPort: 8080
              name: http2
              protocol: TCP
            # Expose port 17080 for external access outside the cluster
            # (host port 17080 via kind extraPortMappings -> nodePort).
            # Uses targetPort 17080 so the container has distinct
            # containerPorts (8080 and 17080).
            - port: 17080
              targetPort: 17080
              nodePort: ${ISTIO_HTTP_EXTERNAL_NODEPORT}
              name: http-external
              protocol: TCP
            # Additional port to allow connecting to Zenoh from the host/LAN
            # (host ports 7447 and 17447 via kind extraPortMappings).
            - port: 7447
              targetPort: 7447
              nodePort: ${ISTIO_ZENOH_NODEPORT}
              name: tcp
              protocol: TCP
EOF
}

function write_storage_class_config() {
  local target_file="$1"
  cat << 'EOF' > "${target_file}"
apiVersion: storage.k8s.io/v1
kind: StorageClass
metadata:
  name: local-path
provisioner: rancher.io/local-path
reclaimPolicy: Delete
volumeBindingMode: WaitForFirstConsumer
EOF
}

function write_gateway_config() {
  local target_file="$1"
  cat << 'EOF' > "${target_file}"
apiVersion: networking.istio.io/v1
kind: Gateway
metadata:
  name: gateway
  namespace: app-ingress
spec:
  selector:
    app: istio-ingressgateway
  servers:
  - port:
      name: zenoh
      number: 7447
      protocol: TCP
    hosts:
    - "*"
  # In-cluster HTTP traffic on port 80
  - port:
      name: http
      number: 80
      protocol: HTTP
    hosts:
    - "*"
  # External HTTP traffic on port 17080
  - port:
      name: http-external
      number: 17080
      protocol: HTTP
    hosts:
    - "*"
EOF
}

function write_nvdp_config() {
  local target_file="$1"
  cat << 'EOF' > "${target_file}"
affinity: null
config:
  default: "default"
  map:
    default: |-
      version: v1
      sharing:
        timeSlicing:
          resources:
            - name: nvidia.com/gpu
              replicas: 48
EOF
}

function run_silent() {
  local log_file
  log_file=$(mktemp "${WORK_DIR}/cmd_log.XXXXXX")

  trap 'echo ""; echo "Command interrupted: $*"; echo "Logs:"; \
    cat "${log_file}"; exit 130' INT TERM

  if ! "$@" < /dev/null > "${log_file}" 2>&1; then
    trap - INT TERM
    echo "Command failed: $*"
    echo "Logs:"
    cat "${log_file}"
    exit 1
  fi
  trap - INT TERM
}

function socket_filename() {
  echo "${IOC_KIND_CLUSTER_NAME}.sock"
}

function resolve_socket_dir() {
  local uid
  uid=$(id -u)
  local sock_file
  sock_file=$(socket_filename)
  local candidate_dir candidate_path

  if [[ -n "${XDG_RUNTIME_DIR:-}" && -d "${XDG_RUNTIME_DIR}" \
      && -w "${XDG_RUNTIME_DIR}" ]]; then
    candidate_dir="${XDG_RUNTIME_DIR}/intrinsic-kind"
    candidate_path="${candidate_dir}/${sock_file}"
    if (( ${#candidate_path} <= MAX_UNIX_SOCKET_PATH_LEN )); then
      echo "${candidate_dir}"
      return
    fi
  fi
  if [[ -d "/run/user/${uid}" && -w "/run/user/${uid}" ]]; then
    candidate_dir="/run/user/${uid}/intrinsic-kind"
    candidate_path="${candidate_dir}/${sock_file}"
    if (( ${#candidate_path} <= MAX_UNIX_SOCKET_PATH_LEN )); then
      echo "${candidate_dir}"
      return
    fi
  fi
  echo "/tmp/intrinsic-kind-${uid}"
}

function resolve_var_apps_dir() {
  local data_home="${XDG_DATA_HOME:-${HOME}/.local/share}"
  echo "${data_home}/intrinsic-kind/${IOC_KIND_CLUSTER_NAME}/var-apps"
}

function validate_inputs() {
  if [[ ! "${IOC_KIND_CLUSTER_NAME}" =~ ^[a-z0-9]([a-z0-9-]*[a-z0-9])?$ ]]; then
    echo "Error: IOC_KIND_CLUSTER_NAME '${IOC_KIND_CLUSTER_NAME}' is invalid;" \
      "expected ^[a-z0-9]([a-z0-9-]*[a-z0-9])?$." >&2
    exit 1
  fi
  # kind names the control-plane node "<cluster>-control-plane", and Kubernetes
  # limits hostname labels to 63 characters.
  if (( ${#IOC_KIND_CLUSTER_NAME} + 14 > 63 )); then
    echo "Error: IOC_KIND_CLUSTER_NAME '${IOC_KIND_CLUSTER_NAME}' is too" \
      "long; maximum length is 49 characters." >&2
    exit 1
  fi

  case "${IOC_KIND_PROVIDER}" in
    auto|docker|podman)
      ;;
    *)
      echo "Error: Invalid provider '${IOC_KIND_PROVIDER}';" \
        "expected auto, docker, or podman." >&2
      exit 1
      ;;
  esac

  case "${IOC_KIND_GPU}" in
    true|false)
      ;;
    *)
      echo "Error: IOC_KIND_GPU must be 'true' or 'false'" \
        "(got '${IOC_KIND_GPU}')." >&2
      exit 1
      ;;
  esac

  if [[ -z "${IOC_KIND_LISTEN_ADDRESS}" ]] \
      || [[ "${IOC_KIND_LISTEN_ADDRESS}" =~ [[:space:]\"\'] ]]; then
    echo "Error: Invalid IOC_KIND_LISTEN_ADDRESS" \
      "'${IOC_KIND_LISTEN_ADDRESS}'." >&2
    exit 1
  fi

  case "${IOC_KIND_NO_HOST_PORTS}" in
    true|false)
      ;;
    *)
      echo "Error: IOC_KIND_NO_HOST_PORTS must be 'true' or 'false'" \
        "(got '${IOC_KIND_NO_HOST_PORTS}')." >&2
      exit 1
      ;;
  esac
}

function check_base_prerequisites() {
  local missing=()
  local cmd
  for cmd in curl tar kubectl; do
    if ! command -v "${cmd}" >/dev/null 2>&1; then
      missing+=("${cmd}")
    fi
  done
  if ! command -v sha256sum >/dev/null 2>&1 \
      && ! command -v shasum >/dev/null 2>&1; then
    missing+=("sha256sum|shasum")
  fi
  if (( ${#missing[@]} > 0 )); then
    echo "Error: Missing required command(s): ${missing[*]}." >&2
    exit 1
  fi
}

function find_existing_kind_bin() {
  if [[ -x "${IOC_BIN_DIR}/kind" ]]; then
    echo "${IOC_BIN_DIR}/kind"
  elif command -v kind >/dev/null 2>&1; then
    command -v kind
  fi
}

function cluster_exists_with_provider() {
  local kind_bin="$1"
  local provider="$2"
  if [[ "${provider}" == "podman" ]]; then
    (KIND_EXPERIMENTAL_PROVIDER=podman "${kind_bin}" get clusters 2>/dev/null \
      || true) | grep -qxF "${IOC_KIND_CLUSTER_NAME}"
  else
    (env -u KIND_EXPERIMENTAL_PROVIDER "${kind_bin}" get clusters \
      2>/dev/null || true) | grep -qxF "${IOC_KIND_CLUSTER_NAME}"
  fi
}

function resolve_provider() {
  local for_delete="${1:-false}"
  local docker_ok="false"
  local podman_ok="false"

  if command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1; then
    docker_ok="true"
  fi
  if command -v podman >/dev/null 2>&1 && podman info >/dev/null 2>&1; then
    podman_ok="true"
  fi

  case "${IOC_KIND_PROVIDER}" in
    docker)
      if [[ "${docker_ok}" != "true" ]]; then
        echo "Error: Cannot communicate with Docker daemon." \
          "Ensure Docker is running and accessible." >&2
        exit 1
      fi
      CONTAINER_CLI="docker"
      ;;
    podman)
      if [[ "${for_delete}" != "true" && "${IOC_KIND_GPU}" == "true" ]]; then
        echo "Error: --gpu requires the Docker provider; Podman GPU" \
          "passthrough is not supported." >&2
        exit 1
      fi
      if [[ "${podman_ok}" != "true" ]]; then
        echo "Error: Cannot communicate with Podman." \
          "Ensure Podman is installed and accessible." >&2
        exit 1
      fi
      CONTAINER_CLI="podman"
      ;;
    auto)
      if [[ "${for_delete}" == "true" ]]; then
        local existing_kind
        existing_kind=$(find_existing_kind_bin)
        if [[ -n "${existing_kind}" ]]; then
          if [[ "${docker_ok}" == "true" ]] \
              && cluster_exists_with_provider "${existing_kind}" "docker"; then
            CONTAINER_CLI="docker"
          elif [[ "${podman_ok}" == "true" ]] \
              && cluster_exists_with_provider "${existing_kind}" "podman"; then
            CONTAINER_CLI="podman"
          fi
        fi
        if [[ -z "${CONTAINER_CLI}" ]]; then
          if [[ "${docker_ok}" == "true" ]]; then
            CONTAINER_CLI="docker"
          elif [[ "${podman_ok}" == "true" ]]; then
            CONTAINER_CLI="podman"
          fi
        fi
      elif [[ "${IOC_KIND_GPU}" == "true" ]]; then
        if [[ "${docker_ok}" != "true" ]]; then
          echo "Error: --gpu requires Docker, and Docker is not running" \
            "or accessible." >&2
          exit 1
        fi
        CONTAINER_CLI="docker"
      else
        if [[ "${docker_ok}" == "true" ]]; then
          CONTAINER_CLI="docker"
        elif [[ "${podman_ok}" == "true" ]]; then
          CONTAINER_CLI="podman"
        fi
      fi

      if [[ -z "${CONTAINER_CLI}" ]]; then
        echo "Error: Neither Docker nor Podman is available and" \
          "accessible." >&2
        exit 1
      fi
      ;;
  esac

  if [[ "${CONTAINER_CLI}" == "podman" ]]; then
    export KIND_EXPERIMENTAL_PROVIDER="podman"
  else
    unset KIND_EXPERIMENTAL_PROVIDER
  fi
}

function check_gpu_prerequisites() {
  if [[ "${IOC_KIND_GPU}" != "true" ]]; then
    return
  fi
  if [[ "${HOST_OS}" != "linux" ]]; then
    echo "Error: --gpu is only supported on Linux hosts." >&2
    exit 1
  fi
  if [[ "${CONTAINER_CLI}" != "docker" ]]; then
    echo "Error: --gpu requires the Docker provider." >&2
    exit 1
  fi
  if [[ ! -e /dev/nvidia0 ]] && ! nvidia-smi >/dev/null 2>&1; then
    echo "Error: No NVIDIA GPU detected (/dev/nvidia0 and nvidia-smi are" \
      "unavailable)." >&2
    exit 1
  fi
  local nvidia_cfg="/etc/nvidia-container-runtime/config.toml"
  if [[ -r "${nvidia_cfg}" ]] && ! grep -Eq \
      '^[[:space:]]*accept-nvidia-visible-devices-as-volume-mounts[[:space:]]*=[[:space:]]*true([[:space:]]*(#.*)?)?$' \
      "${nvidia_cfg}"; then
    echo "Error: '${nvidia_cfg}' does not enable" \
      "accept-nvidia-visible-devices-as-volume-mounts." >&2
    echo "Run: sudo nvidia-ctk config" \
      "--set accept-nvidia-visible-devices-as-volume-mounts=true" \
      "--in-place" >&2
    exit 1
  fi
}

function check_or_configure_sysctl() {
  if [[ "${HOST_OS}" != "linux" ]]; then
    return
  fi

  local watches=0
  local instances=0
  if [[ -r /proc/sys/fs/inotify/max_user_watches ]]; then
    watches=$(cat /proc/sys/fs/inotify/max_user_watches)
  fi
  if [[ -r /proc/sys/fs/inotify/max_user_instances ]]; then
    instances=$(cat /proc/sys/fs/inotify/max_user_instances)
  fi

  if (( watches >= 524288 && instances >= 1024 )); then
    return
  fi

  if [[ "${EUID}" -eq 0 ]]; then
    local sysctl_config="/etc/sysctl.d/90-inotify.conf"
    mkdir -p /etc/sysctl.d
    cat << 'EOF' > "${sysctl_config}"
fs.inotify.max_user_watches = 524288
fs.inotify.max_user_instances = 1024
EOF
    run_silent sysctl -p "${sysctl_config}"
  else
    echo "NOTE: inotify limits (watches=${watches}, instances=${instances})" \
      "are below recommended (524288, 1024); skipping root sysctl changes."
  fi
}

function install_kind() {
  local dest="${IOC_BIN_DIR}/kind"
  if [[ -x "${dest}" ]] \
      && ("${dest}" version 2>/dev/null || true) | grep -qF "${KIND_VERSION}"
  then
    return
  fi
  echo "Installing kind version ${KIND_VERSION}..."
  local asset="kind-${HOST_OS}-${HOST_ARCH}"
  local bin_tmp="${WORK_DIR}/${asset}"
  local tmp_dest="${IOC_BIN_DIR}/.kind.tmp.$$"
  local expected_sha
  expected_sha=$(kind_sha256)
  curl -fsSL \
    "https://github.com/kubernetes-sigs/kind/releases/download/${KIND_VERSION}/${asset}" \
    -o "${bin_tmp}"
  verify_sha256 "${expected_sha}" "${bin_tmp}"
  install -m 0755 "${bin_tmp}" "${tmp_dest}"
  mv -f "${tmp_dest}" "${dest}"
}

function install_helm() {
  local dest="${IOC_BIN_DIR}/helm"
  if [[ -x "${dest}" ]] \
      && ("${dest}" version --short 2>/dev/null || true) \
        | grep -qF "${HELM_VERSION}"; then
    return
  fi
  echo "Installing Helm version ${HELM_VERSION}..."
  local archive="helm-${HELM_VERSION}-${HOST_OS}-${HOST_ARCH}.tar.gz"
  local tarball="${WORK_DIR}/${archive}"
  local extract_dir="${WORK_DIR}/helm-extract"
  local tmp_dest="${IOC_BIN_DIR}/.helm.tmp.$$"
  local expected_sha
  expected_sha=$(helm_sha256)
  curl -fsSL \
    "https://get.helm.sh/${archive}" \
    -o "${tarball}"
  verify_sha256 "${expected_sha}" "${tarball}"
  mkdir -p "${extract_dir}"
  tar --strip-components=1 -C "${extract_dir}" -zxf "${tarball}" \
    "${HOST_OS}-${HOST_ARCH}/helm"
  install -m 0755 "${extract_dir}/helm" "${tmp_dest}"
  mv -f "${tmp_dest}" "${dest}"
}

function install_k9s() {
  local dest="${IOC_BIN_DIR}/k9s"
  if [[ -x "${dest}" ]] \
      && ("${dest}" version -s 2>/dev/null || true) \
        | grep -qF "${K9S_VERSION#v}"; then
    return
  fi
  echo "Installing k9s version ${K9S_VERSION}..."
  local k9s_os="Linux"
  if [[ "${HOST_OS}" == "darwin" ]]; then
    k9s_os="Darwin"
  fi
  local archive="k9s_${k9s_os}_${HOST_ARCH}.tar.gz"
  local tarball="${WORK_DIR}/${archive}"
  local extract_dir="${WORK_DIR}/k9s-extract"
  local tmp_dest="${IOC_BIN_DIR}/.k9s.tmp.$$"
  local expected_sha
  expected_sha=$(k9s_sha256)
  curl -fsSL \
    "https://github.com/derailed/k9s/releases/download/${K9S_VERSION}/${archive}" \
    -o "${tarball}"
  verify_sha256 "${expected_sha}" "${tarball}"
  mkdir -p "${extract_dir}"
  tar -C "${extract_dir}" -zxf "${tarball}" k9s
  install -m 0755 "${extract_dir}/k9s" "${tmp_dest}"
  mv -f "${tmp_dest}" "${dest}"
}

function install_istioctl() {
  local dest="${IOC_BIN_DIR}/istioctl"
  if [[ -x "${dest}" ]] \
      && ("${dest}" version --remote=false 2>/dev/null || true) \
        | grep -qF "${ISTIO_VERSION}"; then
    return
  fi
  echo "Installing Istio CLI version ${ISTIO_VERSION}..."
  local archive
  archive=$(istio_archive_name)
  local tarball="${WORK_DIR}/${archive}"
  local extract_dir="${WORK_DIR}/istioctl-extract"
  local tmp_dest="${IOC_BIN_DIR}/.istioctl.tmp.$$"
  local expected_sha
  expected_sha=$(istio_sha256)
  curl -fsSL \
    "https://github.com/istio/istio/releases/download/${ISTIO_VERSION}/${archive}" \
    -o "${tarball}"
  verify_sha256 "${expected_sha}" "${tarball}"
  mkdir -p "${extract_dir}"
  tar -C "${extract_dir}" -zxf "${tarball}" istioctl
  install -m 0755 "${extract_dir}/istioctl" "${tmp_dest}"
  mv -f "${tmp_dest}" "${dest}"
}

function backup_kubeconfig() {
  local target_kubeconfig
  if [[ -n "${KUBECONFIG:-}" ]]; then
    target_kubeconfig="${KUBECONFIG%%:*}"
  else
    target_kubeconfig="${HOME}/.kube/config"
  fi
  mkdir -p "$(dirname "${target_kubeconfig}")"
  if [[ -f "${target_kubeconfig}" ]]; then
    local backup_config="${target_kubeconfig}.bak.$(date +%s)"
    cp "${target_kubeconfig}" "${backup_config}"
    chmod 0600 "${backup_config}"
  fi
}

function cluster_exists() {
  local kind_bin="$1"
  ("${kind_bin}" get clusters 2>/dev/null || true) \
    | grep -qxF "${IOC_KIND_CLUSTER_NAME}"
}

function run_with_isolated_registry_auth() {
  if [[ "${CONTAINER_CLI}" == "podman" ]]; then
    run_silent env REGISTRY_AUTH_FILE="${REGISTRY_CONFIG}" "$@"
  else
    run_silent "$@"
  fi
}

function wait_for_node_containerd() {
  local node_container="$1"
  local node_sock="/run/containerd/containerd.sock"
  local i
  for (( i = 0; i < 60; i++ )); do
    if "${CONTAINER_CLI}" exec "${node_container}" test -S "${node_sock}" \
        >/dev/null 2>&1; then
      return
    fi
    sleep 1
  done
  echo "Error: Timed out waiting for ${node_sock} in '${node_container}'." >&2
  exit 1
}

function ensure_containerd_k3s_symlink() {
  local node_container="$1"
  wait_for_node_containerd "${node_container}"
  # Provide /run/k3s/containerd inside the kind node so pods with hostPath
  # mounts expecting the k3s socket directory (e.g., artifacts-deployment) can
  # reach containerd.
  run_silent "${CONTAINER_CLI}" exec "${node_container}" sh -c \
    'mkdir -p /run/k3s && ln -sfn /run/containerd /run/k3s/containerd'
}

function ensure_cluster() {
  local kind_bin="${IOC_BIN_DIR}/kind"
  local kube_context="kind-${IOC_KIND_CLUSTER_NAME}"
  local node_container="${IOC_KIND_CLUSTER_NAME}-control-plane"
  local var_apps_dir
  var_apps_dir=$(resolve_var_apps_dir)

  backup_kubeconfig

  if cluster_exists "${kind_bin}"; then
    local running
    running=$(
      "${CONTAINER_CLI}" inspect -f '{{.State.Running}}' "${node_container}" \
        2>/dev/null || echo "false"
    )
    if [[ "${running}" != "true" ]]; then
      echo "Starting existing kind cluster '${IOC_KIND_CLUSTER_NAME}'..."
      run_silent "${CONTAINER_CLI}" start "${node_container}"
    else
      echo "Using running kind cluster '${IOC_KIND_CLUSTER_NAME}'..."
    fi
    if [[ "${IOC_KIND_GPU}" == "true" ]] && ! "${CONTAINER_CLI}" exec \
        "${node_container}" test -e /dev/nvidia0 >/dev/null 2>&1; then
      echo "Error: Existing kind cluster '${IOC_KIND_CLUSTER_NAME}' does not" \
        "have NVIDIA GPU device mounts." >&2
      echo "Re-create the cluster by running with --delete first." >&2
      exit 1
    fi
    run_silent "${kind_bin}" export kubeconfig \
      --name "${IOC_KIND_CLUSTER_NAME}"
  else
    mkdir -p "${var_apps_dir}"
    local kind_config_file="${WORK_DIR}/kind_config.yaml"
    write_kind_config "${kind_config_file}" "${var_apps_dir}"
    echo "Creating kind cluster '${IOC_KIND_CLUSTER_NAME}'" \
      "(provider: ${CONTAINER_CLI})..."
    run_with_isolated_registry_auth "${kind_bin}" create cluster \
      --name "${IOC_KIND_CLUSTER_NAME}" \
      --config "${kind_config_file}" \
      --wait 180s
  fi

  run_silent kubectl --context "${kube_context}" wait \
    --for=condition=Ready node --all --timeout=180s
  run_silent kubectl --context "${kube_context}" rollout status \
    deployment/coredns -n kube-system --timeout=180s

  local storage_class_file="${WORK_DIR}/local_path_storage_class.yaml"
  write_storage_class_config "${storage_class_file}"
  run_silent kubectl --context "${kube_context}" apply \
    -f "${storage_class_file}"

  ensure_containerd_k3s_symlink "${node_container}"
}

function configure_node_gpu() {
  if [[ "${IOC_KIND_GPU}" != "true" ]]; then
    return
  fi

  local kube_context="kind-${IOC_KIND_CLUSTER_NAME}"
  local node_container="${IOC_KIND_CLUSTER_NAME}-control-plane"
  local nvdp_values="${WORK_DIR}/nvdp_values.yaml"
  local helm_repo_cfg="${WORK_DIR}/helm-repos.yaml"
  local helm_repo_cache="${WORK_DIR}/helm-cache"
  mkdir -p "${helm_repo_cache}"

  echo "Configuring NVIDIA container runtime inside '${node_container}'..."
  local node_gpu_script='set -euo pipefail
if ! command -v nvidia-ctk >/dev/null 2>&1; then
  export DEBIAN_FRONTEND=noninteractive
  apt-get update
  apt-get install -y --no-install-recommends curl gpg ca-certificates
  mkdir -p /usr/share/keyrings
  curl -fsSL https://nvidia.github.io/libnvidia-container/gpgkey \
    | gpg --dearmor --yes -o /usr/share/keyrings/nvidia-container-toolkit-keyring.gpg
  curl -fsSL https://nvidia.github.io/libnvidia-container/stable/deb/nvidia-container-toolkit.list \
    | sed "s#deb https://#deb [signed-by=/usr/share/keyrings/nvidia-container-toolkit-keyring.gpg] https://#g" \
    > /etc/apt/sources.list.d/nvidia-container-toolkit.list
  apt-get update
  apt-get install -y --no-install-recommends nvidia-container-toolkit
fi
if [[ -f /proc/driver/nvidia/params ]] && grep -q "^ModifyDeviceFiles: 1$" /proc/driver/nvidia/params; then
  umount -R /proc/driver/nvidia 2>/dev/null || true
  cp /proc/driver/nvidia/params /root/gpu-params
  sed -i "s/^ModifyDeviceFiles: 1$/ModifyDeviceFiles: 0/" /root/gpu-params
  mount --bind /root/gpu-params /proc/driver/nvidia/params
fi
nvidia-ctk runtime configure --runtime=containerd --set-as-default --config-source=file
systemctl restart containerd'

  run_silent "${CONTAINER_CLI}" exec "${node_container}" bash -c \
    "${node_gpu_script}"
  ensure_containerd_k3s_symlink "${node_container}"
  run_silent kubectl --context "${kube_context}" wait \
    --for=condition=Ready node --all --timeout=120s

  echo "Installing nvidia-device-plugin version ${NVIDIA_DEVICE_PLUGIN_VERSION}..."
  write_nvdp_config "${nvdp_values}"
  run_silent env \
    DOCKER_CONFIG="${AUTH_DIR}" \
    HELM_REPOSITORY_CONFIG="${helm_repo_cfg}" \
    HELM_REPOSITORY_CACHE="${helm_repo_cache}" \
    "${IOC_BIN_DIR}/helm" repo add nvdp \
    https://nvidia.github.io/k8s-device-plugin --force-update
  run_silent env \
    DOCKER_CONFIG="${AUTH_DIR}" \
    HELM_REPOSITORY_CONFIG="${helm_repo_cfg}" \
    HELM_REPOSITORY_CACHE="${helm_repo_cache}" \
    "${IOC_BIN_DIR}/helm" repo update nvdp
  run_silent env \
    DOCKER_CONFIG="${AUTH_DIR}" \
    HELM_REPOSITORY_CONFIG="${helm_repo_cfg}" \
    HELM_REPOSITORY_CACHE="${helm_repo_cache}" \
    "${IOC_BIN_DIR}/helm" \
    --kube-context "${kube_context}" \
    --registry-config "${REGISTRY_CONFIG}" \
    upgrade --install nvidia-device-plugin nvdp/nvidia-device-plugin \
    --namespace kube-system \
    --version "${NVIDIA_DEVICE_PLUGIN_VERSION}" \
    -f "${nvdp_values}"
  run_silent kubectl --context "${kube_context}" rollout status \
    daemonset/nvidia-device-plugin -n kube-system --timeout=300s
}

function ensure_containerd_proxy() {
  if [[ "${HOST_OS}" == "darwin" ]]; then
    echo "NOTE: Skipping host containerd UNIX socket proxy on macOS" \
      "(container VMs do not forward UNIX domain sockets across host mounts)."
    if [[ "${IOC_KIND_NO_HOST_PORTS}" == "true" ]]; then
      echo "      Containerd is available inside the node at" \
        "/run/k3s/containerd/containerd.sock (host port mappings disabled" \
        "via --no-host-ports)."
    else
      echo "      Containerd is available inside the node at" \
        "/run/k3s/containerd/containerd.sock, and the artifacts registry is" \
        "mapped to ${IOC_KIND_LISTEN_ADDRESS}:17127."
    fi
    return
  fi

  local node_container="${IOC_KIND_CLUSTER_NAME}-control-plane"
  local proxy_container="kind-${IOC_KIND_CLUSTER_NAME}-containerd-proxy"
  local socket_dir
  socket_dir=$(resolve_socket_dir)
  local sock_file
  sock_file=$(socket_filename)
  local socket_path="${socket_dir}/${sock_file}"
  local node_sock="/run/containerd/containerd.sock"

  mkdir -p "${socket_dir}"
  chmod 0700 "${socket_dir}"

  wait_for_node_containerd "${node_container}"

  local sock_uid sock_gid
  if [[ "${CONTAINER_CLI}" == "podman" ]] \
      && [[ $("${CONTAINER_CLI}" info --format '{{.Host.Security.Rootless}}' \
        2>/dev/null || echo "false") == "true" ]]; then
    # Rootless Podman maps container UID/GID 0 to the host user.
    sock_uid=0
    sock_gid=0
  else
    sock_uid=$(id -u)
    sock_gid=$(id -g)
  fi

  echo "Starting containerd socket proxy at '${socket_path}'..."
  "${CONTAINER_CLI}" rm -f "${proxy_container}" >/dev/null 2>&1 || true
  rm -f "${socket_path}"

  local listen_addr="UNIX-LISTEN:/sock/${sock_file},fork,unlink-early"
  listen_addr+=",uid=${sock_uid},gid=${sock_gid},mode=0600"

  local run_args=(
    run -d
    --name "${proxy_container}"
    --restart unless-stopped
    --pid="container:${node_container}"
    --privileged
  )
  if [[ "${CONTAINER_CLI}" == "podman" ]]; then
    run_args+=(--security-opt label=disable)
  fi
  run_args+=(
    -v "${socket_dir}:/sock"
    "${SOCAT_IMAGE}"
    "${listen_addr}"
    "UNIX-CONNECT:/proc/1/root${node_sock}"
  )

  run_with_isolated_registry_auth "${CONTAINER_CLI}" "${run_args[@]}"

  local i
  for (( i = 0; i < 30; i++ )); do
    if [[ -S "${socket_path}" ]] && curl -sS -o /dev/null \
        --http2-prior-knowledge --unix-socket "${socket_path}" \
        http://localhost/ >/dev/null 2>&1; then
      if [[ "${IOC_KIND_CLUSTER_NAME}" == "${DEFAULT_CLUSTER_NAME}" ]]; then
        ln -sfn "${sock_file}" "${socket_dir}/containerd.sock"
      fi
      return
    fi
    sleep 1
  done

  echo "Error: Containerd proxy socket '${socket_path}'" \
    "did not become ready." >&2
  "${CONTAINER_CLI}" logs "${proxy_container}" >&2 || true
  exit 1
}

function delete_cluster() {
  local kind_bin
  kind_bin=$(find_existing_kind_bin)

  local node_container="${IOC_KIND_CLUSTER_NAME}-control-plane"
  local proxy_container="kind-${IOC_KIND_CLUSTER_NAME}-containerd-proxy"
  local var_apps_dir
  var_apps_dir=$(resolve_var_apps_dir)
  local socket_dir
  socket_dir=$(resolve_socket_dir)
  local sock_file
  sock_file=$(socket_filename)

  echo "Deleting kind cluster '${IOC_KIND_CLUSTER_NAME}'..."
  "${CONTAINER_CLI}" rm -f "${proxy_container}" >/dev/null 2>&1 || true

  # Clean root-owned files created by pods inside /var/apps before removing the
  # cluster container so unprivileged host cleanup succeeds.
  "${CONTAINER_CLI}" exec "${node_container}" sh -c \
    'rm -rf /var/apps/* /var/apps/.[!.]* /var/apps/..?*' \
    >/dev/null 2>&1 || true

  if [[ -n "${kind_bin}" ]] && cluster_exists "${kind_bin}"; then
    run_silent "${kind_bin}" delete cluster --name "${IOC_KIND_CLUSTER_NAME}"
  fi

  if [[ -d "${var_apps_dir}" ]]; then
    rm -rf "${var_apps_dir}" 2>/dev/null || true
    rmdir "$(dirname "${var_apps_dir}")" 2>/dev/null || true
    rmdir "$(dirname "$(dirname "${var_apps_dir}")")" 2>/dev/null || true
  fi

  rm -f "${socket_dir}/${sock_file}"
  if [[ -L "${socket_dir}/containerd.sock" ]] \
      && [[ "$(readlink "${socket_dir}/containerd.sock" 2>/dev/null || true)" \
        == "${sock_file}" ]]; then
    rm -f "${socket_dir}/containerd.sock"
  fi
  rmdir "${socket_dir}" 2>/dev/null || true
  echo "Deleted kind cluster '${IOC_KIND_CLUSTER_NAME}'."
}

function main() {
  local do_delete="false"
  while (( $# > 0 )); do
    case "$1" in
      -h|--help)
        show_help
        exit 0
        ;;
      --provider)
        if (( $# < 2 )); then
          echo "Error: --provider requires an argument." >&2
          exit 1
        fi
        IOC_KIND_PROVIDER="$2"
        shift 2
        ;;
      --provider=*)
        IOC_KIND_PROVIDER="${1#--provider=}"
        shift
        ;;
      --gpu)
        IOC_KIND_GPU="true"
        shift
        ;;
      --listen-address)
        if (( $# < 2 )); then
          echo "Error: --listen-address requires an argument." >&2
          exit 1
        fi
        IOC_KIND_LISTEN_ADDRESS="$2"
        shift 2
        ;;
      --listen-address=*)
        IOC_KIND_LISTEN_ADDRESS="${1#--listen-address=}"
        shift
        ;;
      --no-host-ports)
        IOC_KIND_NO_HOST_PORTS="true"
        shift
        ;;
      --delete)
        do_delete="true"
        shift
        ;;
      *)
        echo "Error: Unknown option '$1'." >&2
        show_help >&2
        exit 1
        ;;
    esac
  done

  detect_platform
  validate_inputs

  WORK_DIR=$(mktemp -d)
  trap 'rm -rf "${WORK_DIR}"' EXIT

  AUTH_DIR="${WORK_DIR}/registry-auth"
  REGISTRY_CONFIG="${AUTH_DIR}/config.json"
  mkdir -p "${AUTH_DIR}"
  printf '{"auths":{}}\n' > "${REGISTRY_CONFIG}"

  check_base_prerequisites

  if [[ "${do_delete}" == "true" ]]; then
    resolve_provider "true"
    delete_cluster
    exit 0
  fi

  resolve_provider "false"
  check_gpu_prerequisites

  local path_had_bin_dir="false"
  case ":${PATH}:" in
    *":${IOC_BIN_DIR}:"*)
      path_had_bin_dir="true"
      ;;
  esac

  mkdir -p "${IOC_BIN_DIR}"
  export PATH="${IOC_BIN_DIR}:${PATH}"

  check_or_configure_sysctl

  install_kind
  install_helm
  install_k9s
  install_istioctl

  ensure_cluster
  configure_node_gpu
  ensure_containerd_proxy

  local kube_context="kind-${IOC_KIND_CLUSTER_NAME}"
  local istio_config_file="${WORK_DIR}/istio_config.yaml"
  local gateway_config_file="${WORK_DIR}/gateway_config.yaml"

  echo "Installing Istio version ${ISTIO_VERSION}..."
  write_istio_config "${istio_config_file}"
  run_silent "${IOC_BIN_DIR}/istioctl" --context "${kube_context}" install \
    -f "${istio_config_file}" --skip-confirmation
  run_silent kubectl --context "${kube_context}" rollout status \
    deployment/istiod -n app-ingress --timeout=300s
  run_silent kubectl --context "${kube_context}" rollout status \
    deployment/istio-ingressgateway -n app-ingress --timeout=300s

  write_gateway_config "${gateway_config_file}"
  run_silent kubectl --context "${kube_context}" apply \
    -f "${gateway_config_file}"

  echo "Installing prometheus-operator-crds" \
    "version ${PROMETHEUS_OPERATOR_CRDS_VERSION}..."
  # Isolate Helm from stale user Docker credentials during public OCI pulls.
  run_silent env DOCKER_CONFIG="${AUTH_DIR}" "${IOC_BIN_DIR}/helm" \
    --kube-context "${kube_context}" \
    --registry-config "${REGISTRY_CONFIG}" \
    upgrade --install prometheus-operator-crds \
    oci://ghcr.io/prometheus-community/charts/prometheus-operator-crds \
    --version "${PROMETHEUS_OPERATOR_CRDS_VERSION}"

  echo "Installing chart-assignment-controller" \
    "version ${CHART_ASSIGNMENT_CONTROLLER_VERSION}..."
  run_silent env DOCKER_CONFIG="${AUTH_DIR}" "${IOC_BIN_DIR}/helm" \
    --kube-context "${kube_context}" \
    --registry-config "${REGISTRY_CONFIG}" \
    upgrade --install chart-assignment-controller \
    oci://us-docker.pkg.dev/cloud-robotics-releases/charts/chart-assignment-controller \
    --version "${CHART_ASSIGNMENT_CONTROLLER_VERSION}" \
    --set webhook.enabled=false \
    --wait \
    --timeout 5m

  echo "Setup complete."
  echo "Provider: ${CONTAINER_CLI}"
  echo "Kubectl context: ${kube_context}"
  if [[ "${IOC_KIND_NO_HOST_PORTS}" == "true" ]]; then
    echo "Ports: host port mappings disabled" \
      "(--no-host-ports; use kubectl port-forward)"
  else
    echo "Ports: http=${IOC_KIND_LISTEN_ADDRESS}:17080," \
      "zenoh=${IOC_KIND_LISTEN_ADDRESS}:7447/${IOC_KIND_LISTEN_ADDRESS}:17447," \
      "artifacts=${IOC_KIND_LISTEN_ADDRESS}:17127," \
      "webrtc-udp=${IOC_KIND_LISTEN_ADDRESS}:32123"
  fi
  if [[ "${HOST_OS}" != "darwin" ]]; then
    local socket_path
    socket_path="$(resolve_socket_dir)/$(socket_filename)"
    echo "Containerd socket: ${socket_path}"
    if [[ "${IOC_KIND_CLUSTER_NAME}" != "${DEFAULT_CLUSTER_NAME}" ]]; then
      echo "NOTE: With kube context '${kube_context}', chart tools" \
        "auto-discover '${socket_path}' (or set" \
        "INTRINSIC_CONTAINERD_SOCK='${socket_path}')."
    fi
  fi
  if [[ "${path_had_bin_dir}" != "true" ]]; then
    echo "NOTE: Add '${IOC_BIN_DIR}' to PATH to invoke kind, helm, k9s," \
      "and istioctl directly."
  fi
}

main "$@"
