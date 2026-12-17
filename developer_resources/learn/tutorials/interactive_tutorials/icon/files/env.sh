#!/usr/bin/env bash
# Session-local wrapper for invoking inctl from the @intrinsic-core Bzlmod dependency.
# Usage: source ./env.sh

inctl() {
  bazel run @intrinsic-core//intrinsic_sdk/intrinsic/tools/inctl:inctl -- "$@"
}
export -f inctl
