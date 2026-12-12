# AMD GPU workstation helpers

Scripts for running Intrinsic Core and the OMTS demo on a single AMD GPU
workstation (developed on a Ryzen AI Max+ PRO 395 with ROCm 10.2). See
`intrinsic_amd_port_report.md` at the repository root for a summary of the
port itself.

| Script | Runs as | Purpose |
|---|---|---|
| `k3s_disk_thresholds.sh` | root, once | Lowers the kubelet eviction and image-GC thresholds to 5 % |
| `containerd_lease_gc.sh` | root, after installs | Reclaims image content pinned by finished ingests |
| `recover_and_install.sh` | user | Core, the OMTS solution in simulation built for the AMD GPU, model assets, pose estimator instance, workpiece estimator registration |
| `tests/run_regression.sh` | user | Regression suite: GPU kernels, per-model GPU-against-CPU parity, cluster checks (see `tests/README.md`) |

Why they exist: on one disk shared by k3s, Bazel and model files, repeated
asset installs pin tens of GB in containerd under expiring leases, the kubelet
hits disk pressure, evicts every pod and garbage-collects every image.
`recover_and_install.sh` is the way back and cleans up after each step.
