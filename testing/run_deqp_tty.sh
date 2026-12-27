#!/usr/bin/env bash
# Run a single dEQP-VK test (or pattern) from a dedicated VT with the desktop
# torn down so a GPU hang does not wedge Qtile, logging results and resuming
# Qtile automatically if no GPU hang occurred.
#
# Usage:
#   ./run_deqp_tty.sh
#   ./run_deqp_tty.sh -n 'dEQP-VK.draw.renderpass.indirect_draw.indexed_data_from_compute.indirect_draw_instanced.first_instance.triangle_list'
#   ./run_deqp_tty.sh --icd /path/to/nouveau_devenv_icd.x86_64.json -n '...'
set -euo pipefail

VT_NUM=3
IN_DETACHED=0
PATTERN="dEQP-VK.draw.renderpass.indirect_draw.indexed_data_from_compute.indirect_draw_instanced.first_instance.triangle_list"
ICD_PATH=""
LOG_FILE="/var/tmp/deqp_tty.log"
QPA_FILE="/var/tmp/deqp_tty.qpa"
TEST_TIMEOUT=25

while [[ $# -gt 0 ]]; do
  case "$1" in
    -n|--pattern)   PATTERN="${2:?--pattern requires a test pattern}"; shift 2 ;;
    --icd)          ICD_PATH="${2:?--icd requires a path}"; shift 2 ;;
    --vt)           VT_NUM="${2:?--vt requires a number}"; shift 2 ;;
    --log)          LOG_FILE="${2:?--log requires a path}"; shift 2 ;;
    --timeout)      TEST_TIMEOUT="${2:?--timeout requires seconds}"; shift 2 ;;
    --_detached)    IN_DETACHED=1; shift ;;
    -h|--help)      sed -n '2,10p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *)              echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

CURRENT_TTY="$(tty 2>/dev/null || echo "")"
if [[ "$IN_DETACHED" -eq 0 ]] && [[ ! "$CURRENT_TTY" =~ ^/dev/tty[0-9]+$ || -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]]; then
  echo "[*] Detaching dEQP-VK TTY run to /dev/tty${VT_NUM} via systemd-run..."
  echo "[*] Pattern: ${PATTERN}"
  echo "[*] Log:     ${LOG_FILE}"
  sudo -v || exit 1
  ARGS=("$(realpath "${BASH_SOURCE[0]}")" --_detached --vt "$VT_NUM" --pattern "$PATTERN" --log "$LOG_FILE" --timeout "$TEST_TIMEOUT")
  [[ -n "$ICD_PATH" ]] && ARGS+=(--icd "$ICD_PATH")
  exec sudo systemd-run --unit="deqp-tty-$(date +%s)" --wait \
    -p "StandardInput=tty" -p "StandardOutput=tty" -p "StandardError=tty" \
    -p "TTYPath=/dev/tty${VT_NUM}" -p "TTYReset=yes" -p "TTYVHangup=yes" \
    -- "${ARGS[@]}"
fi

chvt "$VT_NUM" 2>/dev/null || true

exec > >(tee "$LOG_FILE") 2>&1
echo "=== dEQP-VK TTY Run ($(date -Is)) ==="
echo "Pattern: $PATTERN"
echo "ICD:     ${ICD_PATH:-<system>}"

DM_SERVICE=""
for svc in display-manager.service lightdm.service sddm.service gdm.service greetd.service ly.service; do
  if systemctl is-active --quiet "$svc" 2>/dev/null; then
    DM_SERVICE="$svc"
    break
  fi
done

GETTY_TTY1_ACTIVE=0
if [[ -z "$DM_SERVICE" ]] && systemctl is-active --quiet getty@tty1.service 2>/dev/null; then
  GETTY_TTY1_ACTIVE=1
fi

if [[ -n "$DM_SERVICE" ]]; then
  echo "[*] Stopping ${DM_SERVICE}..."
  systemctl stop "$DM_SERVICE" || true
  chvt "$VT_NUM" 2>/dev/null || true
elif [[ "$GETTY_TTY1_ACTIVE" -eq 1 ]]; then
  echo "[*] Stopping getty@tty1.service..."
  systemctl stop getty@tty1.service || true
  chvt "$VT_NUM" 2>/dev/null || true
fi

kill_dri_holders() {
  local sig="$1"
  python3 - "$sig" <<'PYEOF'
import os, sys
sig = int(sys.argv[1])
me = os.getpid()
for entry in os.listdir("/proc"):
    if not entry.isdigit():
        continue
    pid = int(entry)
    if pid in (1, me):
        continue
    try:
        comm = open(f"/proc/{pid}/comm").read().strip()
        if comm in ("systemd", "systemd-logind"):
            continue
        for fd in os.listdir(f"/proc/{pid}/fd"):
            target = os.readlink(f"/proc/{pid}/fd/{fd}")
            if target.startswith("/dev/dri/card") or target.startswith("/dev/dri/renderD"):
                os.kill(pid, sig)
                break
    except OSError:
        continue
PYEOF
}

kill_dri_holders 15
sleep 1.5
kill_dri_holders 9
sleep 0.5

T_START="$(date '+%Y-%m-%d %H:%M:%S')"
rm -f "$QPA_FILE"

DEQP_CMD=(env -u DISPLAY -u WAYLAND_DISPLAY)
[[ -n "$ICD_PATH" ]] && DEQP_CMD+=(VK_DRIVER_FILES="$ICD_PATH")
DEQP_CMD+=(timeout "${TEST_TIMEOUT}s" /usr/lib/vulkancts/deqp-vk
  --deqp-archive-dir=/usr/lib/vulkancts
  --deqp-log-filename="$QPA_FILE"
  -n "$PATTERN")

echo "[*] Running: ${DEQP_CMD[*]}"
set +e
runuser -u twilight -- "${DEQP_CMD[@]}"
DEQP_RC=$?
set -e
echo "[*] deqp-vk exit code: ${DEQP_RC}"

echo "[*] Checking kernel logs since ${T_START}..."
HANG_LOGS="$(journalctl --since "$T_START" --no-pager | grep -iE 'job timeout|SCHED_ERROR|preempt_wait|TRAP|fault|fence wait timed out' || true)"
if [[ -n "$HANG_LOGS" ]]; then
  echo "=== KERNEL GPU ERRORS DETECTED ==="
  echo "$HANG_LOGS"
fi

if [[ -z "$HANG_LOGS" && "$DEQP_RC" -ne 124 ]]; then
  echo "[*] No GPU hang detected. Returning to desktop..."
  if [[ -n "$DM_SERVICE" ]]; then
    systemctl start "$DM_SERVICE" || true
  elif [[ "$GETTY_TTY1_ACTIVE" -eq 1 ]]; then
    chvt 1 2>/dev/null || true
    systemctl start getty@tty1.service || true
  fi
else
  echo "[!] GPU hang/timeout detected (rc=${DEQP_RC}). Leaving desktop stopped so you can inspect ${LOG_FILE} / ${QPA_FILE} or reboot."
fi

exit "$DEQP_RC"
