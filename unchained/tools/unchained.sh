#!/system/bin/sh
# Unchained9810: everything the kernel does, in one place. Needs root.
#   sh unchained.sh                     what runs now: RAM, crossbar, GPU, CPU, heat
#   sh unchained.sh ram 2106 [mV]       RAM step, or "ram stock"
#   sh unchained.sh crossbar 1166 [mV]  crossbar step, or "crossbar stock"
#   sh unchained.sh gpu 650             highest GPU speed
#   sh unchained.sh heat 98             temperature where HeatGuard starts, 60 to 103
#   sh unchained.sh watch               one line a second and a log file. Ctrl+C ends it with a summary
# What you set is gone after a restart. RAM and crossbar then come back by themselves.
R=$N9_ROOT
U=$R/sys/kernel/unchained
G=$R/sys/kernel/gpu
L=$R/data/local/tmp/unchained-watch.txt

[ -d "$U" ] || { echo "This kernel isn't Unchained9810."; exit 1; }
[ -w "$U/ram" ] || { echo "This needs root (su)."; exit 1; }

# <file>: its first number as MHz
mhz() { v=0; read -r v rest < "$1" 2>/dev/null; echo $((${v:-0} / 1000)); }
# temperatures of the big cores and the GPU, and the limits HeatGuard has set (0: none)
heat() {
	tb=0 tg=0 cb=0 cl=0 cg=0 n=0
	while read -r zone a t b c d e f g cap h i j steps; do
		cap=$((${cap:-0} / 1000))
		case "$zone" in
		BIG) tb=$t cb=$cap ;;
		LITTLE) cl=$cap ;;
		G3D) tg=$t cg=$cap ;;
		esac
		n=$((n + ${steps:-0}))
	done < "$U/heat"
}
show() {
	echo "Kernel:    $(cut -d' ' -f3 "$R/proc/version")"
	echo "State:     $(cat "$U/state")"
	read -r ram road < "$U/clocks"
	echo "Measured:  RAM $((ram / 1000)) MHz, crossbar $((road / 1000)) MHz"
	echo "GPU:       up to $(mhz "$G/gpu_max_clock") MHz, now $(mhz "$G/gpu_clock") MHz"
	for p in 0 4; do
		c=$R/sys/devices/system/cpu/cpufreq/policy$p
		[ -d "$c" ] && echo "CPU $p:     $(mhz "$c/scaling_min_freq") to $(mhz "$c/scaling_max_freq") MHz, now $(mhz "$c/scaling_cur_freq") MHz"
	done
	[ -e "$U/heat" ] || return
	echo "HeatGuard: starts at $(cat "$U/heat_limit") C"
	while read -r line; do echo "  $line"; done < "$U/heat"
}
put() {
	if [ "$2" = "" ]; then echo "Which value?"; exit 1; fi
	if ! echo "$2" > "$1" 2>/dev/null; then
		echo "The kernel refused \"$2\"."
		[ -e "$1_steps" ] && echo "These work (MHz, uV):" && cat "$1_steps"
		exit 1
	fi
}
ends() {
	echo
	echo "$rows seconds. Hottest: big cores $hb C, GPU $hg C. HeatGuard took $((n - n0)) steps away."
	echo "The log is in ${L#"$R"}"
	exit 0
}

case "$1" in
"") show ;;
ram|crossbar) put "$U/$1" "$2${3:+ $3}"; show ;;
gpu)
	khz=
	while read -r k uv; do
		[ "$((k / 1000))" = "${2%%.*}" ] && khz=$k
	done < "$R/sys/devices/platform/17500000.mali/volt_table"
	[ "$khz" ] || { echo "There is no GPU step with $2 MHz."; exit 1; }
	put "$G/gpu_max_clock" "$khz"; show ;;
heat) put "$U/heat_limit" "$2"; show ;;
watch)
	echo 0 > "$U/heat"	# forgets the highest temperatures and the steps so far
	heat; n0=$n hb=0 hg=0 rows=0
	trap ends INT TERM
	echo "time little big gpu ram crossbar bigC gpuC capL capB capG" > "$L"
	echo "little   big   GPU |  RAM  cross | big  GPU | HeatGuard's limits (little big GPU, 0 = none)"
	while :; do
		heat
		[ "$tb" -gt "$hb" ] && hb=$tb
		[ "$tg" -gt "$hg" ] && hg=$tg
		read -r ram road < "$U/clocks"
		l=$(mhz "$R/sys/devices/system/cpu/cpufreq/policy0/scaling_cur_freq")
		b=$(mhz "$R/sys/devices/system/cpu/cpufreq/policy4/scaling_cur_freq")
		g=$(mhz "$G/gpu_clock")
		printf '%6s %5s %5s | %4s %6s | %3s  %3s | %s %s %s\n' "$l" "$b" "$g" $((ram / 1000)) $((road / 1000)) "$tb" "$tg" "$cl" "$cb" "$cg"
		read -r up rest < "$R/proc/uptime"
		echo "$up $l $b $g $((ram / 1000)) $((road / 1000)) $tb $tg $cl $cb $cg" >> "$L"
		rows=$((rows + 1))
		sleep 1
	done ;;
*) echo "Unknown: $1"; sed -n '3,9p' "$0" | cut -c3-; exit 1 ;;
esac
