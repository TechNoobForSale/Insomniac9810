#!/system/bin/sh
# Insomniac 9810 lab 4: how little voltage do the faster RAM and the crossbar need? And 3DMark with the result.
#   sh n9_lab4.sh           runs the test. After a freeze run it again: it goes on without the setting that froze
#   sh n9_lab4.sh 3dmark    switches the best result on for a benchmark, until "stock" or a restart. Any other setting
#                           works too: sh n9_lab4.sh 3dmark ram 2002 862 timing 1 road 1166 850
#   sh n9_lab4.sh stock     ends that (or a running test)
#   sh n9_lab4.sh new       forgets all results and starts again
# Needs lab kernel 1, 2, 3 or 4 and, next to this file, its insomniac_n9step-lab<1|2|3|4>.ko, and n9bw.
# Nothing is written to a partition. Every setting is noted before it is tried, and a restart brings the phone
# back to stock. A frozen phone restarts by itself after about 20 seconds.
D=$(cd "$(dirname "$0")" && pwd)
R=$N9_ROOT
ME=$D/$(basename "$0")
CTL=$R/proc/insomniac_n9step
LOG=$D/n9lab4.txt
PID=$D/n9lab4.pid
MARGIN=$R/sys/power/percent_margin
K=$(grep -o "Insomniac-lab[0-9]*" "$R/proc/version")
KO=insomniac_n9step-${K#Insomniac-}.ko

running() { [ -e "$PID" ] && grep -q n9_lab4 "/proc/$(cat "$PID")/cmdline" 2>/dev/null; }

if [ "$1" != inside ]; then
	[ "$(id -u)" = 0 ] || [ -n "$R" ] || { echo "This needs root (su)."; exit 1; }
	[ -n "$K" ] || { echo "This needs one of the lab kernels."; exit 1; }
	for f in $KO n9bw; do
		[ -e "$D/$f" ] || { echo "$f is missing, it belongs next to this script."; exit 1; }
	done
	grep -q "stress|flip" "$D/n9bw" || { echo "This n9bw is an older one. Push the one from the lab4 folder."; exit 1; }
	chmod 755 "$D/n9bw"
	touch "$LOG"
	n=$(wc -l < "$LOG")
	if running; then
		[ "$1" = stock ] && kill "$(cat "$PID")"
		[ "$1" = 3dmark ] && { echo "Something is still running, end it first: sh $ME stock"; exit 1; }
		[ "$1" = stock ] || { echo "It is already running, this is its log:"; n=0; }
	elif [ "$1" = stock ]; then
		echo "Nothing is running, the phone is at stock."
		exit 0
	else
		[ "$1" = new ] && rm -f "$LOG" && touch "$LOG" && n=0
		# on its own, so a lost adb connection doesn't stop it
		if command -v setsid > /dev/null; then
			setsid sh "$ME" inside "$@" < /dev/null > /dev/null 2>&1 &
		else
			nohup sh "$ME" inside "$@" < /dev/null > /dev/null 2>&1 &
		fi
		sleep 1
	fi
	while :; do
		running; alive=$?
		m=$(wc -l < "$LOG")
		if [ "$m" -gt "$n" ]; then
			sed -n "$((n + 1)),${m}p" "$LOG"
			[ "$1" = 3dmark ] && sed -n "$((n + 1)),${m}p" "$LOG" | grep -q "^HOLD" && break
			n=$m
		fi
		[ $alive = 0 ] || break
		sleep 1
	done
	exit 0
fi

echo $$ > "$PID"
results() { grep -E "^(TRY|OK|BAD|SKIP|HOLD|RESTARTED|END)" "$1" 2>/dev/null | tail -n 1; }
last=$(results "$LOG")
exec >> "$LOG" 2>&1
WD=
JOB=

note() { echo "$@"; sync; }
end() {
	trap '' TERM
	[ -n "$JOB" ] && kill $JOB 2> /dev/null && wait $JOB
	[ -e "$CTL" ] && echo stock > "$CTL"
	[ -n "$WD" ] && kill $WD 2> /dev/null && wait $WD
	[ -n "$R" ] || rmmod insomniac_n9step
	for m in mif int; do
		[ -s "$D/n9lab4.$m" ] && cat "$D/n9lab4.$m" > "$MARGIN/${m}_margin_percent" && rm -f "$D/n9lab4.$m"
	done
	echo n9lab > "$R/sys/power/wake_unlock"
	note "END: $*"
	rm -f "$PID"
	exit 0
}
crash() {
	cat "$R/proc/reset_reason" 2>/dev/null
	# the kernel's own lines only, the restart's come after them
	tr -d '\000' < "$R/proc/last_kmsg" 2>/dev/null | grep -v -e "^\[[0-9]: " -e "^ *$" | tail -n 400 > "$D/n9lab4.kmsg"
	grep -i -e n9step -e "Internal error" -e panic -e "PC is at" -e watchdog "$D/n9lab4.kmsg" | tail -n 8 | cut -c1-200
	tail -n 12 "$D/n9lab4.kmsg" | cut -c1-200
	rm -f "$D/n9lab4.kmsg"
}
# a program that "stock" can interrupt
run() {
	"$@" &
	JOB=$!
	wait $JOB
	rc=$?
	JOB=
	return $rc
}
# try <stress|flip> <seconds> <setting>: true if it passes now, or did in an earlier run
try() {
	mode=$1 ; sec=$2
	shift 2
	key=$*
	[ "$sec" -lt 20 ] || key="$sec s $*"
	[ "$mode" = stress ] || key="$mode $key"
	grep -qx "OK $key" "$LOG" && return 0
	grep -qx -e "BAD $key" -e "SKIP $key" "$LOG" && return 1
	for again in 1 2 3; do
		note "TRY $key"
		run "$D/n9bw" "$mode" "$sec" "$*"
		rc=$?
		[ $rc = 1 ] || break
		sleep 3
	done
	if [ $rc = 1 ]; then
		dmesg | grep n9step: | tail -n 2
		[ "$*" = stock ] && end "the test program can't work here, see above"
		note "SKIP $key"
		return 1
	fi
	[ $rc = 0 ] && note "OK $key" && return 0
	echo stock > "$CTL"
	# files that Android holds in the RAM come from the storage again
	echo 1 > "$R/proc/sys/vm/drop_caches"
	note "BAD $key"
	return 1
}
# lowest <MHz> <mV that passed> <mV> ...: goes down until something fails. The last one that passed: $low
lowest() {
	mhz=$1 ; low=$2
	shift 2
	for v in "$@"; do
		try stress 8 "ram $mhz $v timing 1" || return
		low=$v
	done
}
# more <mV> <limit>: 25 mV on top
more() { v=$(($1 + 25)); [ $v -gt "$2" ] && v=$2; echo $v; }

up=$(cut -d. -f1 "$R/proc/uptime" 2>/dev/null)
echo "=== $(date), $(cut -d' ' -f3 "$R/proc/version"), up ${up:=999} s"
case "$last" in
TRY*)
	note "BAD ${last#TRY }"
	echo "  The phone froze or restarted there. Its last words:"
	crash
	;;
HOLD*)
	# no proof of anything: you may have restarted it yourself, or a GPU step crashed
	note "RESTARTED ${last#HOLD }"
	echo "  The phone restarted while that was on. Fine if it was you."
	;;
esac
[ "$up" -lt 120 ] && { echo "Waiting until Android has finished starting"; sleep $((120 - up)); }
trap 'end "stopped"' TERM
echo n9lab > "$R/sys/power/wake_lock"

# the undervolts of the app would sit on top of the tested voltages
for m in mif int; do
	f=$MARGIN/${m}_margin_percent
	[ -e "$f" ] || continue
	v=$(cat "$f")
	[ "$v" = 0 ] || { echo "$v" > "$D/n9lab4.$m"; echo 0 > "$f"; echo "undervolt of $m: $v %, off during the test"; }
done
if ! [ -e "$CTL" ]; then
	insmod "$D/$KO" || { dmesg | grep n9step | tail -n 3; end "the module doesn't load"; }
fi
head -n 3 "$CTL"
grep -q "^timing formulas ok, up to 950000 uV" "$CTL" || end "this $KO isn't the one of lab 4, or its formulas don't fit this phone"
"$D/n9bw" watchdog &
WD=$!
sleep 1

if [ "$2" = 3dmark ]; then
	shift 2
	s=$*
	[ -n "$s" ] || { s=$(grep "^BEST " "$LOG" | tail -n 1); s=${s#BEST }; }
	[ -n "$s" ] || end "no result to use yet, run the test without \"3dmark\" first"
	echo "$s" > "$CTL" || end "the module refused it: $s"
	grep -q "row ok" "$CTL" || end "the module didn't set it: $s"
	note "HOLD $s"
	echo "It is on. Run the benchmark now, then: sh $ME stock"
	while :; do
		t=
		for z in BIG G3D; do
			for f in "$R"/sys/class/thermal/thermal_zone*; do
				[ "$(cat "$f/type")" = $z ] && t="$t $z $(($(cat "$f/temp") / 1000)) C"
			done
		done
		c=$(cat "$CTL")
		c=${c#*| }
		echo "  $(date +%T) ${c%%|*}| GPU $(cat "$R/sys/kernel/gpu/gpu_clock") kHz, big cores $(cat "$R/sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq") kHz,$t"
		run sleep 10
	done
fi

note "=== 1. stock, to check the test itself"
try stress 5 stock || end "errors at stock speed, nothing was changed"

note "=== 2. how little voltage do the speeds need? Each goes down until something fails"
lowest 2106 925 912 900 887 875 ; r2106=$low
lowest 2054 893 881 868 856 843 831 818 ; r2054=$low
lowest 2002 862 850 837 825 812 800 787 775 ; r2002=$low

note "=== 3. the crossbar at 1166 MHz with less voltage"
road=850
for v in 831 812 793; do
	try stress 8 "ram 2002 862 timing 1 road 1166 $v" || break
	road=$v
done
road="road 1166 $(more $road 900)"

note "=== 4. with 25 mV more than the lowest, both together, 30 s each"
best=
for s in "2106 $(more $r2106 950)" "2054 $(more $r2054 950)" "2002 $(more $r2002 950)"; do
	try stress 30 "ram $s timing 1 $road" && best="${best:-ram $s timing 1 $road}"
done

if [ -n "$best" ]; then
	note "=== 5. the RAM changing its speed all the time, as in daily use"
	if try flip 10 stock; then
		try flip 20 "$best" || best=
	else
		echo "  This doesn't work at stock speed either, so the faster RAM isn't tried with it"
	fi
fi

# the first "compare big" meant to do this, but the app's minimum kept the big cores at 1794 MHz
note "=== 6. why do the four big cores read slower with the faster crossbar? The same with a slower CPU"
key="compare big 2"
if ! grep -qx -e "OK $key" -e "BAD $key" "$LOG"; then
	note "TRY $key"
	if run "$D/n9bw" big "${ROUNDS:-5}" stock "$road" "cpu1469 road 932" "cpu1469 stock" "cpu1469 $road" "cpu1170 stock"; then note "OK $key"; else note "BAD $key"; fi
fi
grep -E "^(OK|BAD|SKIP)" "$LOG" | sort -u | tr '\n' ';'
echo
[ -n "$best" ] || end "finished, but no setting passed everything. Now pull $LOG and send it"
note "BEST $best"
end "finished. Now pull $LOG and send it. For a benchmark with this setting: sh $ME 3dmark"
