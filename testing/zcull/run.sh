#!/usr/bin/env bash
# ZCULL test runner.  Every part prints one summary block; nothing is written
# outside ${OUT:-$(dirname "$0")/results}.
#
#   bash run.sh correctness [seeds "1 2 3 4"]   stencil x depth x ZCULL
#   bash run.sh wide [widths]                   very wide depth images
#   bash run.sh repeat [count]                  one case, ZCULL on, repeated
#   bash run.sh perf [rounds]                   frame rates
#
# Environment:
#   ICD          ICD json of the library under test (default: installed)
#   CONTROL_ICD  ICD json of a library expected to fail the transfer scripts;
#                with it set, correctness first shows the failure it detects
#   BENCH_ICD    second library for perf (the installed one is the first)
#   BENCH_DIR    directory of the vk-stress64, vk-dense, vk-loop and
#                vk-gr-stress64 harnesses (nouveau-dkms scratch); without it
#                perf only measures vk_zwide
set -u
cd "$(dirname "$0")"
SYS=/usr/share/vulkan/icd.d/nouveau_icd.json
ICD=${ICD:-$SYS}
OFF=$PWD/no_zcull.so
OUT=${OUT:-$PWD/results}
N=${N:-80}
mkdir -p "$OUT"
export NVK_PERF_LOG=0 VK_DRIVER_FILES=$ICD

probe() { # label icd fmt xfer preload args...
	local l=$1 i=$2 f=$3 x=$4 p=$5; shift 5
	ZC_DEPTH_FORMAT=$f VK_ICD_FILENAMES=$i VK_DRIVER_FILES=$i ZC_XFER=$x LD_PRELOAD=$p \
		timeout 900 ./vk_stencil_zcull "$@" 2>&1 | grep -v 'ZCULL ioctl' > "$OUT/$l.txt"
}
rows() { grep '^case=' "$OUT/$1.txt"; }
count() { grep -c "$1" "$OUT/$2.txt"; }
hd() { diff <(rows "$1" | sed 's/ MODEL.*//; s/ skipped//') <(rows "$2" | sed 's/ MODEL.*//; s/ skipped//') | grep -c '^>'; }
case4() { VK_ICD_FILENAMES=$1 LD_PRELOAD=$2 timeout 300 ./vk_stencil_zcull 80 4 2>&1 | grep '^case=4 '; }

case "${1:-}" in
correctness)
	SEEDS=${2:-"1 2 3 4"}
	if [ -n "${CONTROL_ICD:-}" ]; then
		echo "== control: $CONTROL_ICD, transfer writes, D32, seed 4, ZCULL on vs off"
		probe ctrl-on  "$CONTROL_ICD" D32 1 ""    -c $N 4
		probe ctrl-off "$CONTROL_ICD" D32 1 "$OFF" -c $N 4
		printf 'on-vs-off=%s model_ok=%s mismatch=%s\n' "$(hd ctrl-on ctrl-off)" "$(count 'model ok' ctrl-on)" "$(count 'MODEL MISMATCH' ctrl-on)"
	fi
	echo "== $ICD: transfer writes into depth, ZCULL on vs off ($N cases per seed)"
	for s in $SEEDS; do
		probe D32on-$s  "$ICD" D32 1 ""    -c $N $s
		probe D32off-$s "$ICD" D32 1 "$OFF" -c $N $s
		probe D24on-$s  "$ICD" D24 1 ""    -c $N $s
		probe D24off-$s "$ICD" D24 1 "$OFF" -c $N $s
		printf 'seed %s: D32 rows=%s model_ok=%s mismatch=%s on-vs-off=%s | D24 rows=%s model_ok=%s mismatch=%s on-vs-off=%s\n' $s \
			"$(rows D32on-$s | wc -l)" "$(count 'model ok' D32on-$s)" "$(count 'MODEL MISMATCH' D32on-$s)" "$(hd D32on-$s D32off-$s)" \
			"$(rows D24on-$s | wc -l)" "$(count 'model ok' D24on-$s)" "$(count 'MODEL MISMATCH' D24on-$s)" "$(hd D24on-$s D24off-$s)"
	done
	echo "== $ICD: no transfer writes, ZCULL on vs off"
	for s in $SEEDS; do
		probe pD32on-$s  "$ICD" D32 0 ""    -c $N $s
		probe pD32off-$s "$ICD" D32 0 "$OFF" -c $N $s
		probe pD24on-$s  "$ICD" D24 0 ""    -c $N $s
		probe pD24off-$s "$ICD" D24 0 "$OFF" -c $N $s
		printf 'seed %s: D32 model_ok=%s mismatch=%s on-vs-off=%s | D24 model_ok=%s mismatch=%s on-vs-off=%s\n' $s \
			"$(count 'model ok' pD32on-$s)" "$(count 'MODEL MISMATCH' pD32on-$s)" "$(hd pD32on-$s pD32off-$s)" \
			"$(count 'model ok' pD24on-$s)" "$(count 'MODEL MISMATCH' pD24on-$s)" "$(hd pD24on-$s pD24off-$s)"
	done
	;;
wide)
	kerr() { journalctl -k -b --no-pager -o cat 2>/dev/null | grep -i -c 'nouveau\|nvk\|SET_ZCULL\|fifo'; }
	echo "== wide depth images, ZCULL on: result line and new kernel error lines per width"
	widths=${2:-"16320 16368 16369 16384"}
	for w in $widths; do
		before=$(kerr)
		r=$(VK_ICD_FILENAMES=$ICD LD_PRELOAD= timeout 120 ./vk_zwide $w 64 2>&1 | tail -1)
		after=$(kerr)
		o=$(VK_ICD_FILENAMES=$ICD LD_PRELOAD=$OFF timeout 120 ./vk_zwide $w 64 2>&1 | tail -1)
		printf '%s  | ZCULL off: %s | new kernel lines: %s\n' "$r" "$o" "$((after - before))"
	done
	;;
repeat)
	echo "== D24 seed 4 case 4, ZCULL on, ${2:-8} repeats (hash: count)"
	for i in $(seq "${2:-8}"); do case4 "$ICD" ""; done | sed 's/.*stencil=//' | sort | uniq -c
	;;
perf)
	R=${2:-3}
	fps() { # icd preload harness args...
		local i=$1 p=$2; shift 2
		VK_ICD_FILENAMES=$i VK_DRIVER_FILES=$i LD_PRELOAD=$p "$@" >/dev/null 2>&1
		VK_ICD_FILENAMES=$i VK_DRIVER_FILES=$i LD_PRELOAD=$p "$@" 2>&1 | awk '/fps=/ { sub(/.*fps=/, ""); print; exit }'
	}
	median() { sort -n | awk '{a[NR]=$1} END { if (NR) print a[int((NR+1)/2)]; else print "-" }'; }
	pair() { # label icd-a preload-a icd-b preload-b args...
		local l=$1 ia=$2 pa=$3 ib=$4 pb=$5; shift 5
		local A=() B=()
		for r in $(seq "$R"); do
			if (( r % 2 )); then A+=("$(fps "$ia" "$pa" "$@")"); B+=("$(fps "$ib" "$pb" "$@")")
			else B+=("$(fps "$ib" "$pb" "$@")"); A+=("$(fps "$ia" "$pa" "$@")"); fi
		done
		printf '%-34s A %s (%s)   B %s (%s)\n' "$l" "$(printf '%s\n' "${A[@]}" | median)" "${A[*]}" "$(printf '%s\n' "${B[@]}" | median)" "${B[*]}"
	}
	B=${BENCH_DIR:-}
	S=vk-stress64
	# w h frames layers depth discard write prepass ubo push
	W=(1600 900 60 16 1 1 1 1 0 0)
	echo "== perf, $R interleaved rounds, one uncounted warm-up each; A = installed, B = ICD/$ICD"
	for res in 1280x720 1920x1080 2560x1440 3840x2160; do
		w=${res%x*}; h=${res#*x}
		pair "$res prepass: ZCULL on vs off" "$ICD" "" "$ICD" "$OFF" $B/$S $w $h 60 16 1 1 1 1 0 0
	done
	if [ -n "${BENCH_ICD:-}" ]; then
		echo "== A = installed, B = BENCH_ICD"
		for pp in 1 0; do pair "1600x900 prepass=$pp" "$SYS" "" "$BENCH_ICD" "" $B/$S "${W[@]/${W[7]}/$pp}"; done
		pair "vk-dense" "$SYS" "" "$BENCH_ICD" "" $B/vk-dense 1600 900 60
		pair "vk-loop" "$SYS" "" "$BENCH_ICD" "" $B/vk-loop 1600 900 60
		for m in texture_bc1 vertex dynamic; do pair "gr-stress64 $m" "$SYS" "" "$BENCH_ICD" "" $B/vk-gr-stress64 $m 1600 900 60; done
	fi
	;;
*)
	sed -n '2,17p' "$0"; exit 1
	;;
esac
