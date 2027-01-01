#!/system/bin/sh
# Insomniac 9810: does the GPU really run at the speed it shows?
#   sh n9_gpu.sh                     goes through all steps, about 1.5 seconds, then puts your limits back
#   sh n9_gpu.sh watch               once a second what the GPU really does, for example during 3DMark. Ctrl+C ends it
#   sh n9_gpu.sh max <MHz>           highest speed the GPU may use, the same as in the app. Gone after a restart
#   sh n9_gpu.sh fix <MHz>           always this speed while the GPU works, for benchmarks. "max" ends it
#   sh n9_gpu.sh time                how long it was busy at each speed since "max" or "fix"
#   sh n9_gpu.sh volt <MHz> <mV>     voltage of one step. Gone after a restart
#   sh n9_gpu.sh speed [MHz ...]     what the GPU gets done at these steps (572 598 650 682 if none are given): about a minute
#   sh n9_gpu.sh count               the GPU's own event counters once a second during 3DMark or a game, with a summary
# "counted" are the GPU's own clock cycles in 20 ms, so a clock that only exists on paper shows up there.
# This is no stability test, the GPU has nothing to draw while the steps are checked.
R=$N9_ROOT
G=$R/sys/kernel/gpu
T=$R/sys/devices/platform/17500000.mali/volt_table
S=$R/sys/devices/platform/17500000.mali/time_in_state

[ -e "$G/gpu_real_clock" ] || { echo "This kernel has no GPU steps, it needs lab kernel 4."; exit 1; }
[ -w "$T" ] || { echo "This needs root (su)."; exit 1; }

HZ=250

# <MHz as the user types it>: the step's kHz
step() {
	while read -r khz uv; do
		[ "$((khz / 1000))" = "${1%%.*}" ] && echo "$khz" && return
	done < "$T"
}
list() {
	echo "Step      Voltage"
	while read -r khz uv; do
		[ "$khz" -gt 0 ] || continue
		echo "$((khz / 1000)) MHz   $((uv / 1000)) mV"
	done < "$T"
	low=$(cat "$G/gpu_min_clock") ; high=$(cat "$G/gpu_max_clock")
	if [ "$low" = "$high" ]; then
		echo "The GPU always works at $((high / 1000)) MHz."
	else
		echo "The GPU may use $((low / 1000)) to $((high / 1000)) MHz."
	fi
}
heat() {
	for f in "$R"/sys/class/thermal/thermal_zone*; do
		[ "$(cat "$f/type")" = G3D ] && echo $(($(cat "$f/temp") / 1000))
	done
}
# the real state: $set $pll $real in kHz, $volt in uV
look() {
	set=0 ; pll=0 ; real=0
	read -r set pll real < "$G/gpu_real_clock" || return 1
	volt=$(cat "$G/gpu_volt")
}

case "$1" in
max|fix|volt)
	khz=$(step "$2")
	[ -n "$khz" ] || { echo "There is no step with $2 MHz."; list; exit 1; }
	if [ "$1" != volt ]; then
		# the minimum first goes, so that the maximum can't end up below it
		echo 0 > "$G/gpu_min_clock"
		echo "$khz" > "$G/gpu_max_clock" || echo "The kernel refused it."
		[ "$1" = max ] || echo "$khz" > "$G/gpu_min_clock" || echo "The kernel refused it."
		# the kernel adds the time since the last look, so look before the reset
		cat "$S" > /dev/null
		echo 0 > "$S"
	else
		mv=$3
		[ -n "$mv" ] && [ "$((${mv%%.*} + 0))" -gt 0 ] || { echo "The voltage is missing: sh n9_gpu.sh volt <MHz> <mV>"; exit 1; }
		# the supply knows steps of 6.25 mV, the next one up
		uv=$(((${mv%%.*} * 1000 + 6249) / 6250 * 6250))
		echo "$khz $uv" > "$T" || echo "The kernel refused it: a step can go 200 mV below its first value, and up to 1050 mV."
	fi
	list
	exit 0
	;;
time)
	sum=0
	while read -r khz ticks busy; do sum=$((sum + busy)); done < "$S"
	[ $sum -gt 0 ] || { echo "The GPU had nothing to do yet."; exit 0; }
	echo "Speed     share of the GPU's work"
	while read -r khz ticks busy; do
		[ "$busy" -gt 0 ] && echo "$((khz / 1000)) MHz   $((busy * 100 / sum)) %   ($((busy / HZ)) s)"
	done < "$S"
	exit 0
	;;
speed|count)
	B=$(cd "$(dirname "$0")" && pwd)/n9gpu
	[ -e "$B" ] || { echo "n9gpu is missing, it belongs next to this script."; exit 1; }
	chmod 755 "$B"
	[ "$1" = count ] && exec "$B" count
	shift
	[ $# -gt 0 ] || set -- 572 598 650 682
	exec "$B" speed 3 "$@"
	;;
watch)
	echo "time      asked  PLL  counted  voltage  heat"
	while :; do
		if look; then
			echo "$(date +%T)  $((set / 1000))    $((pll / 1000))  $((real / 1000))      $((volt / 1000)) mV   $(heat) C"
		else
			echo "$(date +%T)  no answer"
		fi
		sleep 1
	done
	;;
esac

max=$(cat "$G/gpu_max_clock")
min=$(cat "$G/gpu_min_clock")
back() {
	echo 0 > "$G/gpu_min_clock"
	echo "$max" > "$G/gpu_max_clock"
	echo "$min" > "$G/gpu_min_clock"
}
trap 'back; exit 1' INT TERM HUP
echo "$(cut -d' ' -f3 "$R/proc/version"), your limits: $((min / 1000)) to $((max / 1000)) MHz, GPU $(heat) C"
echo "asked  PLL    counted  voltage"
steps=
while read -r khz uv; do
	[ "$khz" -gt 0 ] && steps="$khz $steps"
done < "$T"
bad=0 ; n=0
for khz in $steps; do
	n=$((n + 1))
	printf "%s   " "$((khz / 1000))"
	# the minimum first goes, so that the maximum can't end up below it
	echo 0 > "$G/gpu_min_clock"
	echo "$khz" > "$G/gpu_max_clock"
	echo "$khz" > "$G/gpu_min_clock"
	# the first look wakes the GPU up and lets it reach the speed, the second one counts
	look
	if ! look; then
		echo "no answer"
		bad=$((bad + 1))
		continue
	fi
	d=$((real - khz))
	[ $d -lt 0 ] && d=$((-d))
	t=ok
	if [ "$set" != "$khz" ]; then
		t="held at $((set / 1000)) by another limit, heat for example"
	elif [ $((d * 100)) -gt "$khz" ]; then
		t="NOT REAL"
		bad=$((bad + 1))
	fi
	echo "$((pll / 1000))    $((real / 1000))      $((volt / 1000)) mV   $t"
done
back
if [ $bad = 0 ]; then
	echo "All $n steps are real. Limits are back at $(($(cat "$G/gpu_min_clock") / 1000)) to $(($(cat "$G/gpu_max_clock") / 1000)) MHz."
else
	echo "$bad of $n steps are NOT what they say. Limits are back at $(($(cat "$G/gpu_min_clock") / 1000)) to $(($(cat "$G/gpu_max_clock") / 1000)) MHz."
fi
