<!--
Copyright 2026 Intrinsic Innovation LLC

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    https://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
-->
# FANUC Hardware Module

> [!NOTE]
> Developed and maintained by Intrinsic. Not an official product of FANUC.

## Overview

This directory contains the ICON Hardware Module (HWM) implementation for FANUC robots communicating via the Stream Motion (J519) real-time UDP interface, using OPC-UA (R553) and FTP for non-real-time controller operations, setup, and verification.

## Supported Robot Models & Device Targets

| Robot Model | `intrinsic_hardware_device` Bazel Target | Asset ID |
| :--- | :--- | :--- |
| **CRX-10iA (R-30iB+)** | `:crx_10ia_hardware_module_type` | `ai.intrinsic.fanuc_crx_10ia_hardware_module` |
| **CRX-10iA/L (R-30iB+)** | `:crx_10ia_l_hardware_module_type` | `ai.intrinsic.fanuc_crx_10ia_l_hardware_module` |
| **CRX-20iA/L (R-30iB+)** | `:crx_20ia_l_hardware_module_type` | `ai.intrinsic.fanuc_crx_20ia_l_hardware_module` |
| **CRX/20-14A (R-50iA)** | `:crx_20ia_l_r50ia_hardware_module_type` | `ai.intrinsic.fanuc_crx_20ia_l_r50ia_hardware_module` |
| **CRX-30iA (R-30iB+)** | `:crx_30ia_hardware_module_type` | `ai.intrinsic.fanuc_crx_30ia_hardware_module` |
| **CRX/30-18A (R-50iA)** | `:crx_30ia_r50ia_hardware_module_type` | `ai.intrinsic.fanuc_crx_30ia_r50ia_hardware_module` |
| **LR-10iA/10 (R-30iB+)** | `:lr_10ia_10_hardware_module_type` | `ai.intrinsic.fanuc_lr_10ia_10_hardware_module` |
| **LR Mate/10-11A (R-50iA)** | `:lr_10ia_10_r50ia_hardware_module_type` | `ai.intrinsic.fanuc_lr_10ia_10_r50ia_hardware_module` |
| **LR Mate 200iD (R-30iB+)** | `:lr_mate_200id_hardware_module_type` | `ai.intrinsic.fanuc_lr_mate_200id_hardware_module` |
| **LR Mate 200iD/4S (R-30iB+)** | `:lr_mate_200id_4s_hardware_module_type` | `ai.intrinsic.fanuc_lr_mate_200id_4s_hardware_module` |
| **LR Mate 200iD/7L (R-30iB+)** | `:lr_mate_200id_7l_hardware_module_type` | `ai.intrinsic.fanuc_lr_mate_200id_7l_hardware_module` |
| **M-10iD/12 (R-30iB+)** | `:m_10id_12_hardware_module_type` | `ai.intrinsic.fanuc_m_10id_12_hardware_module` |
| **M-20iD/25 (R-30iB+)** | `:m_20id_25_hardware_module_type` | `ai.intrinsic.fanuc_m_20id_25_hardware_module` |
| **M-20iD/35 (R-30iB+)** | `:m_20id_35_hardware_module_type` | `ai.intrinsic.fanuc_m_20id_35_hardware_module` |
| **M-710iD/50M (R-30iB+)** | `:m_710id_50m_hardware_module_type` | `ai.intrinsic.fanuc_m_710id_50m_hardware_module` |
| **R-2000iC/210L (R-30iB+)** | `:r_2000ic_210l_hardware_module_type` | `ai.intrinsic.fanuc_r_2000ic_210l_hardware_module` |

You can easily add support for other models with the R-50iA controller by creating a new configuration file based on an existing `*_r50ia_module_config.textproto` and adjusting the control frequency (`control_frequency_hz`) and payload (`max_payload`) fields. With this change, they generally work out of the box. The only reason they are not listed above is that they are currently untested.

## Documentation

For documentation on setting up FANUC Stream Motion with Intrinsic Flowstate, see the [FANUC Stream Motion Setup Guide](https://flowstate.intrinsic.ai/docs/guides/commission_solution/set_up_robot/fanuc_stream_motion_setup).
