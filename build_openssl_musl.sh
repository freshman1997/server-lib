#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OPENSSL_SOURCE="${ROOT_DIR}/third_party/openssl-3.5.6"
BUILD_DIR="${OPENSSL_BUILD_DIR:-${ROOT_DIR}/build-musl-release/openssl}"
SOURCE_COPY="${BUILD_DIR}/source"
PREFIX="${BUILD_DIR}/install"
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
MUSL_CC="${MUSL_CC:-x86_64-linux-musl-gcc}"
MUSL_CXX="${MUSL_CXX:-x86_64-linux-musl-g++}"

if ! command -v "${MUSL_CC}" >/dev/null 2>&1 || ! command -v "${MUSL_CXX}" >/dev/null 2>&1; then
    echo "error: build_release_musl.sh must prepare MUSL_CC and MUSL_CXX before invoking this script" >&2
    exit 1
fi
if [[ ! -d "${OPENSSL_SOURCE}" ]]; then
    echo "error: OpenSSL source directory not found: ${OPENSSL_SOURCE}" >&2
    exit 1
fi

if [[ -f "${PREFIX}/lib/libssl.a" && -f "${PREFIX}/lib/libcrypto.a" &&
      -f "${PREFIX}/include/openssl/evp.h" ]]; then
    echo "musl OpenSSL static libraries already exist: ${PREFIX}"
    exit 0
fi

rm -rf "${SOURCE_COPY}"
mkdir -p "${BUILD_DIR}"
cp -a "${OPENSSL_SOURCE}/." "${SOURCE_COPY}/"

pushd "${SOURCE_COPY}" >/dev/null
make clean >/dev/null 2>&1 || true
CC="${MUSL_CC}" CXX="${MUSL_CXX}" AR="${MUSL_CC%gcc}ar" RANLIB="${MUSL_CC%gcc}ranlib" \
    ./Configure linux-x86_64 no-shared no-tests \
    --prefix="${PREFIX}" --openssldir="${PREFIX}/ssl" --libdir=lib
make -j"${JOBS}"
make install_sw
popd >/dev/null

test -f "${PREFIX}/lib/libssl.a"
test -f "${PREFIX}/lib/libcrypto.a"
echo "built musl OpenSSL static libraries: ${PREFIX}"
