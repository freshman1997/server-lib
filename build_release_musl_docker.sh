#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
IMAGE="${MUSL_DOCKER_IMAGE:-alpine:3.21}"
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"

if ! command -v docker >/dev/null 2>&1; then
    echo "error: docker is required for the musl Docker build" >&2
    exit 1
fi

docker run --rm \
    -e JOBS="${JOBS}" \
    -v "${ROOT_DIR}:/src" \
    -w /src \
    "${IMAGE}" \
    sh -euxc '
        apk add --no-cache \
            bash \
            build-base \
            cmake \
            file \
            git \
            perl \
            linux-headers \
            python3
        MUSL_CC=gcc MUSL_CXX=g++ JOBS="${JOBS}" bash ./build_release_musl.sh
    '
