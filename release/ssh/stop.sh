#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PID_FILE="${PID_FILE:-${SCRIPT_DIR}/release_ssh_server.pid}"

if [[ ! -f "${PID_FILE}" ]]; then
  echo "release_ssh_server pid file not found: ${PID_FILE}"
  exit 0
fi

pid="$(cat "${PID_FILE}")"
if [[ -z "${pid}" ]]; then
  rm -f "${PID_FILE}"
  exit 0
fi

if kill -0 "${pid}" 2>/dev/null &&
   [[ -r "/proc/${pid}/cmdline" ]] &&
   tr '\0' ' ' <"/proc/${pid}/cmdline" | grep -F -- "release_ssh_server" >/dev/null; then
  kill "${pid}"
  for _ in {1..50}; do
    if ! kill -0 "${pid}" 2>/dev/null; then
      break
    fi
    sleep 0.1
  done
  if kill -0 "${pid}" 2>/dev/null; then
    kill -KILL "${pid}" 2>/dev/null || true
  fi
fi

rm -f "${PID_FILE}"
echo "release_ssh_server stopped: ${pid}"
