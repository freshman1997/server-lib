#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN="${SERVER_BIN:-${SCRIPT_DIR}/release_ssh_server}"
CONFIG="${YUAN_SSH_CONFIG:-${SCRIPT_DIR}/config.json}"
PID_FILE="${PID_FILE:-${SCRIPT_DIR}/release_ssh_server.pid}"
LOG_FILE="${LOG_FILE:-${SCRIPT_DIR}/release_ssh_server.log}"

if [[ ! -x "${BIN}" ]]; then
  echo "server binary not found or not executable: ${BIN}" >&2
  exit 1
fi

if [[ -f "${PID_FILE}" ]]; then
  pid="$(cat "${PID_FILE}")"
  if [[ -n "${pid}" ]] && kill -0 "${pid}" 2>/dev/null &&
     [[ -r "/proc/${pid}/cmdline" ]] &&
     tr '\0' ' ' <"/proc/${pid}/cmdline" | grep -F -- "${BIN}" >/dev/null; then
    echo "release_ssh_server is already running: ${pid}"
    exit 0
  fi
  rm -f "${PID_FILE}"
fi

mkdir -p "$(dirname "${LOG_FILE}")"
nohup "${BIN}" --config "${CONFIG}" "$@" >"${LOG_FILE}" 2>&1 &
pid="$!"
echo "${pid}" >"${PID_FILE}"
for _ in {1..50}; do
  if ! kill -0 "${pid}" 2>/dev/null; then
    echo "release_ssh_server exited during startup" >&2
    rm -f "${PID_FILE}"
    tail -n 50 "${LOG_FILE}" >&2 || true
    exit 1
  fi
  if grep -q "release_ssh_server listening on" "${LOG_FILE}"; then
    break
  fi
  sleep 0.1
done
if ! grep -q "release_ssh_server listening on" "${LOG_FILE}"; then
  echo "release_ssh_server did not become ready" >&2
  tail -n 50 "${LOG_FILE}" >&2 || true
  exit 1
fi
echo "release_ssh_server started: $(cat "${PID_FILE}")"
echo "log: ${LOG_FILE}"
