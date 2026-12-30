#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${DKP_IMAGE:-docker.io/devkitpro/devkitarm:latest}"

# 0. Run host-native Project_CTR / bannertool directly when present in tools/bin/
case "${1:-}" in
  bannertool|makerom|ctrtool)
    if [ -x "${REPO_ROOT}/tools/bin/$1" ]; then
      exec "${REPO_ROOT}/tools/bin/$1" "${@:2}"
    fi
    ;;
esac

# 1. Native devkitPro if explicitly requested or already installed on PATH / $DEVKITPRO
if [ "${DKP_NATIVE:-0}" = "1" ] || command -v arm-none-eabi-g++ >/dev/null 2>&1 || { [ -n "${DEVKITPRO:-}" ] && [ -x "${DEVKITPRO}/devkitARM/bin/arm-none-eabi-g++" ]; }; then
  EXTRA_PATH="${REPO_ROOT}/tools/bin"
  if [ -n "${DEVKITPRO:-}" ]; then
    EXTRA_PATH="${EXTRA_PATH}:${DEVKITPRO}/tools/bin:${DEVKITPRO}/devkitARM/bin"
  fi
  PATH="${EXTRA_PATH}:${PATH}" exec "$@"
fi

# 2. Container runtime (Podman or Docker)
RT="${DKP_RUNTIME:-}"
if [ -z "${RT}" ]; then
  if command -v podman >/dev/null 2>&1; then
    RT="podman"
  elif command -v docker >/dev/null 2>&1; then
    RT="docker"
  else
    echo "Error: Neither native devkitARM nor podman/docker was found." >&2
    echo "Install devkitPro (3ds-dev), podman, or docker to build Pseudoregalia3DS." >&2
    exit 1
  fi
fi

exec "${RT}" run --rm -i \
  -v "${REPO_ROOT}:/work" \
  -w /work \
  -e PATH="/work/tools/bin:/opt/devkitpro/tools/bin:/opt/devkitpro/devkitARM/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin" \
  "${IMAGE}" \
  "$@"
