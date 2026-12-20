#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${BUILD_DIR:-${ROOT_DIR}/build-musl-release}"
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
MUSL_CC="${MUSL_CC:-x86_64-linux-musl-gcc}"
MUSL_CXX="${MUSL_CXX:-x86_64-linux-musl-g++}"
OPENSSL_BUILD_DIR="${OPENSSL_BUILD_DIR:-${BUILD_DIR}/openssl}"
STRIP_RELEASE="${STRIP_RELEASE:-1}"

export MUSL_CC MUSL_CXX OPENSSL_BUILD_DIR JOBS

if ! command -v "${MUSL_CC}" >/dev/null 2>&1 || ! command -v "${MUSL_CXX}" >/dev/null 2>&1; then
    if [[ "${AUTO_DOWNLOAD_MUSL:-1}" != "1" ]]; then
        echo "error: musl compiler not found and AUTO_DOWNLOAD_MUSL is disabled" >&2
        exit 1
    fi
    TOOLCHAIN_ROOT="$("${ROOT_DIR}/download_musl_toolchain.sh")"
    MUSL_CC="${TOOLCHAIN_ROOT}/bin/x86_64-linux-musl-gcc"
    MUSL_CXX="${TOOLCHAIN_ROOT}/bin/x86_64-linux-musl-g++"
fi
export MUSL_CC MUSL_CXX

"${ROOT_DIR}/build_openssl_musl.sh"

OPENSSL_ROOT="${OPENSSL_BUILD_DIR}/install"
TOOLCHAIN="${ROOT_DIR}/cmake/toolchains/linux-musl-static.cmake"

cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="${TOOLCHAIN}" \
    -DMUSL_CC="${MUSL_CC}" \
    -DMUSL_CXX="${MUSL_CXX}" \
    -DYUAN_OPENSSL_ROOT="${OPENSSL_ROOT}" \
    -DYUAN_GLOBAL_STATIC_LINK=ON \
    -DYUAN_BUILD_SHARED_LIBS=OFF \
    -DYUAN_BUILD_TESTS=OFF \
    -DYUAN_BUILD_PLUGINS=OFF \
    -DYUAN_BUILD_LIBS=OFF \
    -DYUAN_BUILD_SERVERS=OFF \
    -DYUAN_BUILD_EXAMPLE=OFF \
    -DYUAN_BUILD_RELEASE=ON \
    -DYUAN_ENABLE_MYSQL=OFF \
    -DYUAN_ENABLE_SSH=ON \
    -DYUAN_ENABLE_SSH_SFTP=ON \
    -DYUAN_SSH_PACKAGE_FLAVOR=musl-static

cmake --build "${BUILD_DIR}" \
    --target release_ssh_server release_ssh_cli \
    -j"${JOBS}"

SERVER="${BUILD_DIR}/release/ssh/release_ssh_server"
CLI="${BUILD_DIR}/release/ssh/release_ssh_cli"
if [[ "${STRIP_RELEASE}" == "1" ]]; then
    "${MUSL_CC%gcc}strip" --strip-unneeded "${SERVER}" "${CLI}"
fi

cmake --build "${BUILD_DIR}" --target release_ssh_package -j"${JOBS}"

for binary in "${SERVER}" "${CLI}"; do
    if ! file "${binary}" | grep -q 'statically linked'; then
        echo "error: expected a statically linked binary: ${binary}" >&2
        file "${binary}" >&2
        exit 1
    fi
    LDD_OUTPUT="$(ldd "${binary}" 2>&1 || true)"
    if ! grep -q 'not a dynamic executable' <<<"${LDD_OUTPUT}"; then
        echo "error: dynamic dependencies remain in ${binary}" >&2
        printf '%s\n' "${LDD_OUTPUT}" >&2
        exit 1
    fi
done

echo "musl static SSH release is ready: ${BUILD_DIR}/release/ssh"
file "${SERVER}" "${CLI}"
