#!/bin/sh

packet_steering="$(uci -q get network.@globals[0].packet_steering)"
num_cpus="$(grep -c "^processor.*:" /proc/cpuinfo)"
flow_offloading="$(uci -q get firewall.@defaults[0].flow_offloading)"
flow_offloading_hw="$(uci -q get firewall.@defaults[0].flow_offloading_hw)"
rps_eth0=0
rps_br_lan=0

[ "$packet_steering" = 1 ] && {
	if [ ${flow_offloading_hw:-0} -gt 0 ]; then
		# HW offloading
		# Not implemented
		:
	elif [ ${flow_offloading:-0} -gt 0 ]; then
		# SW offloading. Forwarding is cheap here, so spreading it over CPUs 1-3
		# wins even where it meets a WiFi poll CPU; everything on CPU 0 (the old
		# choice, "always reaches ~940 Mb/s" on 1G links) loses under load. AX6000,
		# full load from WAN, median of 3: CPUs 1-3 1534, 1+2 1490, CPU 0 1313
		# Mbit/s (2026-09-26, task #112).
		case "$num_cpus" in
			2) rps_eth0=2;;
			4) rps_eth0=e;;
		esac
	else
		# Default
		case "$num_cpus" in
			2) rps_eth0=2; rps_br_lan=2;;
			4) rps_eth0=e; rps_br_lan=e; avoid_poll_cpu=1;;
		esac
	fi
}

# BCM43684 radios on the BCA path drain their completions from a work item
# pinned to one CPU per radio (brcmfmac patch 732, .../poll_cpu; since patch 757
# an MSI wakes it), and their own interfaces steer received frames away from it
# (the loop at the end).
# Frames the bridge hands up to the router go through RPS a second time, on
# br-lan; with "e" that put 1 flow in 3 back on the 5 GHz poll CPU, where one
# core then did both and a single TCP stream from a WiFi client fell from
# 1.3-1.4 to 0.6-0.9 Gbit/s (AX200, 2026-09-26). With br-lan at 0 the upper
# layers stay on the CPU the first hop chose: 1.22-1.35 Gbit/s in 8 of 8 runs.
for poll in /sys/bus/pci/drivers/brcmfmac/*/poll_cpu; do
	[ -r "$poll" ] && [ "$(cat "$poll")" -ge 0 ] 2>/dev/null && rps_br_lan=0
done

# The same conflict on eth0 without offloading: "e" spreads what the Ethernet
# receives over CPUs 1-3, so WAN -> router -> WiFi work also lands on the 5 GHz
# poll CPU. Keep eth0 off CPU 0 (Ethernet interrupt and NAPI) and off the poll
# CPU of every 5 GHz radio; the 2.4 GHz poll CPU stays in, as one core alone
# cannot carry the forwarding. AX6000, 4x TCP per client, median of 3 (e | CPU 1
# | 1+2): full load from WAN 1524 | 1112 | 1561, to WAN 1264 | 1308 | 1359,
# WiFi -> WAN 1306 | 1162 | 1355 Mbit/s; the worst full-load run 1254 with e,
# 1432 with 1+2 (2026-09-26, task #112).
[ "$avoid_poll_cpu" = 1 ] && {
	mask=$(( (1 << num_cpus) - 2 ))
	for poll in /sys/bus/pci/drivers/brcmfmac/*/poll_cpu; do
		[ -r "$poll" ] || continue
		cpu="$(cat "$poll")"
		[ "$cpu" -ge 1 ] 2>/dev/null && [ "$cpu" -lt "$num_cpus" ] || continue
		for phy in "${poll%/poll_cpu}"/ieee80211/phy*; do
			iw phy "${phy##*/}" info 2>/dev/null | grep -q '\* 5[0-9]\{3\}' &&
				mask=$(( mask & ~(1 << cpu) ))
		done
	done
	[ "$mask" -gt 0 ] && rps_eth0="$(printf '%x' "$mask")"
}

echo $rps_eth0 > /sys/class/net/eth0/queues/rx-0/rps_cpus
[ -d /sys/class/net/br-lan ] && echo $rps_br_lan > /sys/class/net/br-lan/queues/rx-0/rps_cpus

# The BCM43684 AP interfaces themselves (task #88): steer what they receive to
# every CPU but the one that polls their radio. When RPS put a flow on the poll
# CPU, that core did both jobs and a single TCP stream into the router halved -
# 0.63 instead of 1.3-1.4 Gbit/s, one core at 95% (AX200 client, 2026-09-26).
# Done whatever packet_steering says, as it was when this lived in a hotplug
# script: the radio's own work is what these masks keep off the poll CPU.
# The radios come up 35-60 s into boot, after the first run of this script, and
# the AP interfaces are renamed once more (wlanN -> phyN-apM), so
# /etc/hotplug.d/net/31-brcmfmac-rps runs it again for each of them - which is
# also when eth0 above first finds a poll_cpu.
for dev in /sys/class/net/*; do
	[ -r "$dev/device/poll_cpu" ] || continue
	case "$(readlink -f "$dev/device/driver" 2>/dev/null)" in
	*/brcmfmac) ;;
	*) continue ;;
	esac
	mask=$(( (1 << num_cpus) - 1 ))
	cpu="$(cat "$dev/device/poll_cpu")"
	[ "$cpu" -ge 0 ] 2>/dev/null && [ "$cpu" -lt "$num_cpus" ] && mask=$(( mask & ~(1 << cpu) ))
	for q in "$dev"/queues/rx-*/rps_cpus; do
		[ -w "$q" ] && printf '%x\n' "$mask" > "$q"
	done
done
