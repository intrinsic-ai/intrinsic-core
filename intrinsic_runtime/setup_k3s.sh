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

# Script to set up a k3s cluster on Ubuntu for the IOC project.
set -euo pipefail

# Global variables
WORK_DIR=""

function write_istio_config() {
    local target_file="$1"
    cat << 'EOF' > "${target_file}"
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

    # Set this to "/dev/stdout" to enable access logging.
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
            type: LoadBalancer
            ports:
            # Expose standard HTTP port 80 for in-cluster services (istio-ingressgateway.app-ingress.svc.cluster.local:80).
            - port: 80
              targetPort: 8080
              name: http2
              protocol: TCP
            # Expose port 17080 for external access outside the cluster (localhost:17080 via ServiceLB).
            # Uses targetPort 17080 so the container has distinct containerPorts (8080 and 17080).
            - port: 17080
              targetPort: 17080
              name: http-external
              protocol: TCP
            # Additional port to allow connecting to the Zenoh router from the LAN.
            - port: 7447
              targetPort: 7447
              name: tcp
              protocol: TCP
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

function configure_kubeconfig() {
    local k3s_yaml="/etc/rancher/k3s/k3s.yaml"
    local kube_dir="${HOME}/.kube"
    local kube_config="${kube_dir}/config"
    local tmp_k3s_yaml="${WORK_DIR}/k3s.yaml"

    sudo sed -i \
        -e 's/name: default/name: k3s/g' \
        -e 's/cluster: default/cluster: k3s/g' \
        -e 's/user: default/user: k3s/g' \
        -e 's/current-context: default/current-context: k3s/g' \
        "${k3s_yaml}"

    sudo chgrp containerd "${k3s_yaml}"
    sudo chmod 640 "${k3s_yaml}"

    # Copy via sudo so the current shell (which does not have the containerd
    # group active yet if it was just added) can read k3s.yaml.
    sudo install -m 600 -o "$(id -u)" -g "$(id -g)" "${k3s_yaml}" "${tmp_k3s_yaml}"

    mkdir -p "${kube_dir}"

    if [ ! -f "${kube_config}" ]; then
        cp "${tmp_k3s_yaml}" "${kube_config}"
        chmod 600 "${kube_config}"
    else
        local backup_config="${kube_config}.bak.$(date +%s)"
        cp "${kube_config}" "${backup_config}"

        KUBECONFIG="${tmp_k3s_yaml}:${kube_config}" kubectl config view --flatten > "${kube_dir}/config.tmp"
        mv "${kube_dir}/config.tmp" "${kube_config}"
        chmod 600 "${kube_config}"
        KUBECONFIG="${kube_config}" kubectl config use-context k3s >/dev/null 2>&1 || true
    fi

    # k3s's kubectl ignores ~/.kube/config when /etc/rancher/k3s/k3s.yaml exists
    # and KUBECONFIG is unset, so export it for the rest of this run.
    export KUBECONFIG="${kube_config}"
}

function configure_containerd() {
    local containerd_dropin_dir="/var/lib/rancher/k3s/agent/etc/containerd/config-v3.toml.d"
    local containerd_config="${containerd_dropin_dir}/00-containerd-sock.toml"

    if ! getent group containerd >/dev/null; then
        sudo groupadd containerd
    fi

    local target_user="${SUDO_USER:-${USER}}"
    if [[ -n "${target_user}" && "${target_user}" != "root" ]]; then
        sudo usermod -aG containerd "${target_user}"
    fi

    local containerd_gid
    containerd_gid=$(getent group containerd | cut -d: -f3)

    sudo mkdir -p "${containerd_dropin_dir}"
    sudo tee "${containerd_config}" > /dev/null << EOF
[grpc]
  address = "/run/k3s/containerd/containerd.sock"
  uid = 0
  gid = ${containerd_gid}
EOF

    # If we're re-running, change the group as k3s won't do it until reboot.
    if [[ -S /run/k3s/containerd/containerd.sock ]]; then
        sudo chgrp containerd /run/k3s/containerd/containerd.sock
    fi
}

function configure_apparmor() {
    # Workaround containerd/containerd#14485.
    # Remove once k3s bundles containerd >= v2.3.8.
    #
    # This replicates the logic from:
    #   https://github.com/containerd/containerd/blob/8969e6a9859218383ac4636645e5344654e5cd38/contrib/apparmor/template.go
    #
    # Writing it to  /etc/apparmor.d/cri-containerd.apparmor.d prevents containerd from
    # overwriting our patched policy.
    if ! sudo test -f /sys/kernel/security/apparmor/profiles \
        || ! command -v apparmor_parser >/dev/null 2>&1; then
        return
    fi

    local profile_dir="/etc/apparmor.d"
    local profile_path="${profile_dir}/cri-containerd.apparmor.d"
    local tmp_profile="${WORK_DIR}/cri-containerd.apparmor.d"
    local rootlesskit_path=""
    rootlesskit_path=$(command -v rootlesskit 2>/dev/null || true)

    {
        if [[ -e "${profile_dir}/abi/3.0" ]]; then
            echo 'abi <abi/3.0>,'
            echo ''
        fi
        if [[ -e "${profile_dir}/tunables/global" ]]; then
            echo '#include <tunables/global>'
        else
            echo '@{PROC}=/proc/'
        fi
        echo ''
        echo 'profile cri-containerd.apparmor.d flags=(attach_disconnected,mediate_deleted) {'
        if [[ -e "${profile_dir}/abstractions/base" ]]; then
            echo '  #include <abstractions/base>'
            echo ''
        fi
        cat << 'EOF'
  network,
  # Disallow AF_ALG (Linux kernel crypto API); see https://copy.fail/
  deny network alg,
  # Disallow AF_VSOCK to prevent host/guest communication.
  deny network vsock,
  capability,
  file,
  umount,
  # Host (privileged) processes may send signals to container processes.
  signal (receive) peer=unconfined,
  # runc may send signals to container processes.
  signal (receive) peer=runc,
  # crun may send signals to container processes.
  signal (receive) peer=crun,
  # Container processes may send signals amongst themselves.
  signal (send,receive) peer=cri-containerd.apparmor.d,
  # With kernel.apparmor_restrict_unprivileged_unconfined=1, an unprivileged
  # profile change is converted to stacking, producing
  # "cri-containerd.apparmor.d//&unconfined". Allow signals to peers with this
  # stacked label as well.
  signal (send,receive) peer=cri-containerd.apparmor.d//&unconfined,
EOF
        if [[ -n "${rootlesskit_path}" ]]; then
            echo "  signal (receive) peer=${rootlesskit_path},"
        fi
        cat << 'EOF'

  deny @{PROC}/* w,   # deny write for all files directly in /proc (not in a subdir)
  # deny write to files not in /proc/<number>/** or /proc/sys/**
  deny @{PROC}/{[^1-9/],[^1-9/][^0-9/],[^1-9s/][^0-9y/][^0-9s/],[^1-9/][^0-9/][^0-9/][^0-9/]*}/** w,
  deny @{PROC}/sys/[^k]** w,  # deny /proc/sys except /proc/sys/k* (effectively /proc/sys/kernel)
  deny @{PROC}/sys/kernel/{?,??,[^s][^h][^m]**} w,  # deny everything except shm* in /proc/sys/kernel/
  deny @{PROC}/sysrq-trigger rwklx,
  deny @{PROC}/kcore rwklx,

  deny mount,

  deny /sys/[^f]*/** wklx,
  deny /sys/f[^s]*/** wklx,
  deny /sys/fs/[^c]*/** wklx,
  deny /sys/fs/c[^g]*/** wklx,
  deny /sys/fs/cg[^r]*/** wklx,
  deny /sys/firmware/** rwklx,
  deny /sys/devices/virtual/powercap/** rwklx,
  deny /sys/kernel/security/** rwklx,

  # allow processes within the container to trace each other,
  # provided all other LSM and yama setting allow it.
  ptrace (trace,tracedby,read,readby) peer=cri-containerd.apparmor.d,
  # Same stacked-label peer as the signal rule above.
  ptrace (trace,tracedby,read,readby) peer=cri-containerd.apparmor.d//&unconfined,
}
EOF
    } > "${tmp_profile}"

    sudo install -m 644 -o root -g root "${tmp_profile}" "${profile_path}"
    run_silent sudo apparmor_parser -Kr "${profile_path}"
}

function configure_sysctl() {
    local sysctl_config="/etc/sysctl.d/90-inotify.conf"

    sudo mkdir -p /etc/sysctl.d
    sudo tee "${sysctl_config}" > /dev/null << 'EOF'
fs.inotify.max_user_watches = 524288
fs.inotify.max_user_instances = 1024
EOF

    run_silent sudo sysctl -p "${sysctl_config}"
}

# Prints a node name to use instead of the hostname, if the hostname can't be
# used as is.
function get_node_name_override() {
    # k3s uses the hostname as the node name, and the kubelet copies it into
    # the kubernetes.io/hostname label, which is limited to 63 characters. If
    # the hostname is longer (eg <instance>.<zone>.c.<project>.internal on
    # GCE), the node can't register and k3s crash-loops.
    local host_name
    host_name=$(hostname)
    if (( ${#host_name} <= 63 )); then
        # Avoid overriding the node name unless necessary, as renaming the node
        # of an existing cluster would orphan the old node and its local
        # volumes.
        return
    fi

    # Linux limits hostnames to 64 characters, so the first label is short
    # enough unless the hostname has no dots.
    local short_name="${host_name%%.*}"
    if (( ${#short_name} > 63 )); then
        echo "Error: Hostname '${host_name}' is longer than the 63 characters supported by Kubernetes." >&2
        echo "       Set a shorter hostname with 'sudo hostnamectl set-hostname <name>' and rerun this script." >&2
        return 1
    fi
    echo "${short_name}"
}

function run_silent() {
    if [[ "${EUID}" -ne 0 ]]; then
        sudo -v
    fi

    local log_file
    log_file=$(mktemp "${WORK_DIR}/cmd_XXXXXX.log")

    trap 'echo ""; echo "Command interrupted: $*"; echo "Logs:"; cat "${log_file}"; exit 130' INT TERM

    if ! "$@" < /dev/null > "${log_file}" 2>&1; then
        trap - INT TERM
        echo "Command failed: $*"
        echo "Logs:"
        cat "${log_file}"
        exit 1
    fi
    trap - INT TERM
}

function check_nvidia_support() {
    # setup_nvidia.sh stores its K3s configuration (a containerd drop-in and
    # the device plugin) in cluster state that k3s-uninstall.sh removes, so
    # recreating the cluster silently loses GPU support. The container toolkit
    # survives, so use it to detect that setup_nvidia.sh had been run.
    if ! command -v nvidia-container-runtime >/dev/null 2>&1; then
        return
    fi

    if ! helm status nvidia-device-plugin -n kube-system >/dev/null 2>&1; then
        echo ""
        echo "WARNING: The NVIDIA container toolkit is installed but K3s GPU support is not configured."
        echo "         Rerun setup_nvidia.sh to restore GPU support in the cluster."
    fi
}

function main() {
    local K3S_VERSION="v1.36.2+k3s1"
    local K3S_INSTALL_SHA256="46177d4c99440b4c0311b67233823a8e8a2fc09693f6c89af1a7161e152fbfad"
    local HELM_VERSION="v4.2.3"
    local HELM_INSTALL_SHA256="b68c5f694cff19f14ee8a5784ffd3de27fa7034ec8f973d703fc6fb85496ced7"
    local K9S_VERSION="v0.51.0"
    local K9S_SHA256="c3752ad51a5a4015a113819c4eeb6e55a4d0e4b8e652494797532f6fc8161dd7"
    local ISTIO_VERSION="1.29.6"
    local ISTIO_SHA256="d260852df36a987d278a0c530a9438e9c410b436e20204c13fcb0042dbc253a9"
    local CHART_ASSIGNMENT_CONTROLLER_VERSION="0.1.0-cf378be"
    local PROMETHEUS_OPERATOR_CRDS_VERSION="30.0.1"

    WORK_DIR=$(mktemp -d)
    trap 'rm -rf "${WORK_DIR}"' EXIT

    local ISTIO_CONFIG_FILE="${WORK_DIR}/istio_config.yaml"
    local GATEWAY_CONFIG_FILE="${WORK_DIR}/gateway_config.yaml"

    configure_sysctl
    configure_apparmor
    configure_containerd

    local k3s_args=("--disable=traefik" "--write-kubeconfig-mode=0640" "--write-kubeconfig-group=containerd")
    local node_name
    node_name=$(get_node_name_override)
    if [[ -n "${node_name}" ]]; then
        k3s_args+=("--node-name=${node_name}")
    fi

    echo "Installing K3s version ${K3S_VERSION}..."
    local k3s_install="${WORK_DIR}/install_k3s.sh"
    curl -fsSL "https://raw.githubusercontent.com/k3s-io/k3s/${K3S_VERSION}/install.sh" -o "${k3s_install}"
    echo "${K3S_INSTALL_SHA256}  ${k3s_install}" | sha256sum -c --quiet
    chmod +x "${k3s_install}"
    run_silent env INSTALL_K3S_VERSION="${K3S_VERSION}" "${k3s_install}" "${k3s_args[@]}"

    configure_kubeconfig

    echo "Installing Helm version ${HELM_VERSION}..."
    local helm_install="${WORK_DIR}/get_helm.sh"
    curl -fsSL "https://raw.githubusercontent.com/helm/helm/${HELM_VERSION}/scripts/get-helm-4" -o "${helm_install}"
    echo "${HELM_INSTALL_SHA256}  ${helm_install}" | sha256sum -c --quiet
    chmod +x "${helm_install}"
    run_silent "${helm_install}" -v "${HELM_VERSION}"

    echo "Installing k9s version ${K9S_VERSION}..."
    local k9s_tarball="${WORK_DIR}/k9s_Linux_amd64.tar.gz"
    curl -fsSL "https://github.com/derailed/k9s/releases/download/${K9S_VERSION}/k9s_Linux_amd64.tar.gz" -o "${k9s_tarball}"
    echo "${K9S_SHA256}  ${k9s_tarball}" | sha256sum -c --quiet
    run_silent sudo tar -C /usr/local/bin -zxf "${k9s_tarball}" k9s

    echo "Installing Istio CLI version ${ISTIO_VERSION}..."
    local istio_tarball="${WORK_DIR}/istioctl-${ISTIO_VERSION}-linux-amd64.tar.gz"
    curl -fsSL "https://storage.googleapis.com/istio-release/releases/${ISTIO_VERSION}/istioctl-${ISTIO_VERSION}-linux-amd64.tar.gz" -o "${istio_tarball}"
    echo "${ISTIO_SHA256}  ${istio_tarball}" | sha256sum -c --quiet
    run_silent sudo tar -C /usr/local/bin -zxf "${istio_tarball}" istioctl

    write_istio_config "${ISTIO_CONFIG_FILE}"
    run_silent /usr/local/bin/istioctl install -f "${ISTIO_CONFIG_FILE}" --skip-confirmation

    write_gateway_config "${GATEWAY_CONFIG_FILE}"
    run_silent kubectl apply -f "${GATEWAY_CONFIG_FILE}"

    echo "Installing prometheus-operator-crds version ${PROMETHEUS_OPERATOR_CRDS_VERSION}..."
    run_silent helm upgrade --install prometheus-operator-crds \
      oci://ghcr.io/prometheus-community/charts/prometheus-operator-crds \
      --version "${PROMETHEUS_OPERATOR_CRDS_VERSION}"

    echo "Installing chart-assignment-controller version ${CHART_ASSIGNMENT_CONTROLLER_VERSION}..."
    run_silent helm upgrade --install chart-assignment-controller \
      oci://us-docker.pkg.dev/cloud-robotics-releases/charts/chart-assignment-controller \
      --version "${CHART_ASSIGNMENT_CONTROLLER_VERSION}" --set webhook.enabled=false

    echo "Setup complete!"

    if [[ "${EUID}" -ne 0 ]] && ! id -nG | tr ' ' '\n' | grep -qx containerd; then
        echo ""
        echo "NOTE: Log out and back in (or run 'newgrp containerd') to use kubectl and containerd without sudo."
    fi

    check_nvidia_support
}

main "$@"
