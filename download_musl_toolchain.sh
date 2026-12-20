#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOOLCHAIN_NAME="x86_64-linux-musl-cross"
TOOLCHAIN_PREFIX="${TOOLCHAIN_NAME%-cross}"
TOOLCHAIN_ROOT="${MUSL_TOOLCHAIN_ROOT:-${ROOT_DIR}/.cache/${TOOLCHAIN_NAME}}"
ARCHIVE="${MUSL_TOOLCHAIN_ARCHIVE:-${ROOT_DIR}/.cache/${TOOLCHAIN_NAME}.tgz}"
URL="${MUSL_TOOLCHAIN_URL:-https://musl.cc/${TOOLCHAIN_NAME}.tgz}"
FALLBACK_URL="${MUSL_TOOLCHAIN_FALLBACK_URL:-https://github.com/musl-cc/musl.cc/releases/download/v0.0.1/${TOOLCHAIN_NAME}.tgz}"
SHA256="${MUSL_TOOLCHAIN_SHA256:-c5d410d9f82a4f24c549fe5d24f988f85b2679b452413a9f7e5f7b956f2fe7ea}"

if [[ -x "${TOOLCHAIN_ROOT}/bin/${TOOLCHAIN_PREFIX}-gcc" &&
      -x "${TOOLCHAIN_ROOT}/bin/${TOOLCHAIN_PREFIX}-g++" ]]; then
    echo "using cached musl toolchain: ${TOOLCHAIN_ROOT}" >&2
    echo "${TOOLCHAIN_ROOT}"
    exit 0
fi

mkdir -p "$(dirname "${ARCHIVE}")"
if [[ ! -f "${ARCHIVE}" ]]; then
    if ! command -v curl >/dev/null 2>&1 && ! command -v wget >/dev/null 2>&1; then
        echo "error: curl or wget is required to download the musl toolchain" >&2
        exit 1
    fi
    downloaded=0
    for candidate in "${URL}" "${FALLBACK_URL}"; do
        [[ -z "${candidate}" ]] && continue
        echo "downloading musl toolchain: ${candidate}" >&2
        rm -f "${ARCHIVE}.part"
        if command -v curl >/dev/null 2>&1; then
            if curl --fail --location --retry 3 --retry-delay 2 --connect-timeout 15 \
                --output "${ARCHIVE}.part" "${candidate}"; then
                downloaded=1
                break
            fi
        elif wget --tries=3 --timeout=15 --output-document="${ARCHIVE}.part" "${candidate}"; then
            downloaded=1
            break
        fi
    done
    if [[ "${downloaded}" != "1" ]]; then
        echo "error: unable to download the musl toolchain from configured sources" >&2
        exit 1
    fi
    mv "${ARCHIVE}.part" "${ARCHIVE}"
fi

if command -v sha256sum >/dev/null 2>&1; then
    ACTUAL_SHA256="$(sha256sum "${ARCHIVE}" | awk '{print $1}')"
elif command -v shasum >/dev/null 2>&1; then
    ACTUAL_SHA256="$(shasum -a 256 "${ARCHIVE}" | awk '{print $1}')"
else
    echo "error: sha256sum or shasum is required to verify the musl toolchain" >&2
    exit 1
fi
if [[ "${ACTUAL_SHA256}" != "${SHA256}" ]]; then
    echo "error: musl toolchain SHA-256 mismatch" >&2
    echo "expected: ${SHA256}" >&2
    echo "actual:   ${ACTUAL_SHA256}" >&2
    rm -f "${ARCHIVE}"
    exit 1
fi

TEMP_ROOT="${TOOLCHAIN_ROOT}.tmp.$$"
rm -rf "${TEMP_ROOT}"
mkdir -p "${TEMP_ROOT}"
tar -xzf "${ARCHIVE}" -C "${TEMP_ROOT}"
ARCHIVE_ROOT="${TEMP_ROOT}/${TOOLCHAIN_NAME}"
if [[ ! -x "${ARCHIVE_ROOT}/bin/${TOOLCHAIN_PREFIX}-gcc" ||
      ! -x "${ARCHIVE_ROOT}/bin/${TOOLCHAIN_PREFIX}-g++" ]]; then
    echo "error: downloaded archive does not contain the expected musl compiler" >&2
    rm -rf "${TEMP_ROOT}"
    exit 1
fi
rm -rf "${TOOLCHAIN_ROOT}"
mv "${ARCHIVE_ROOT}" "${TOOLCHAIN_ROOT}"
rm -rf "${TEMP_ROOT}"
echo "downloaded musl toolchain: ${TOOLCHAIN_ROOT}" >&2
echo "${TOOLCHAIN_ROOT}"
