#!/usr/bin/env bash
# The MQTT path, from the bench: what the board publishes, and commands to it.
#
#   mqtt-eq3.sh watch [seconds]         capture everything the broker sees (default 60 s)
#   mqtt-eq3.sh publish <topic> <val>   send one command, e.g. .../homekit/set_target_state 1
#   mqtt-eq3.sh topics                  the board's own topic names (they are prefixed with its id)
#   mqtt-eq3.sh configure <host> [port] point the board at a broker; the board reboots
#   mqtt-eq3.sh off                     clear the broker address; the board reboots
#
# The board only ever starts MQTT when a broker host is configured, so `configure`
# is the switch and `off` is the way back. Everything is logged to
# /tmp/eqiva/eq3_mqtt.log, because the interesting part - what was retained, what
# arrived after a reconnect - is only provable afterwards from a transcript.
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/_eq3.sh"
eq3_need curl
eq3_need jq

MQTT_LOG=$EQ3_LOG_DIR/eq3_mqtt.log

usage() { sed -n '2,13p' "$0"; }

# The broker the board is told to reach. Default: this Mac's address, because the
# board has to connect *in* - a localhost broker is unreachable from it, and an
# 0.0.0.0 listener is unreachable from anyone.
broker_here() {
  ipconfig getifaddr en0 2>/dev/null || ipconfig getifaddr en1 2>/dev/null ||
    { echo "no address for this Mac; pass one explicitly" >&2; return 1; }
}

# The board's topic names, straight from its own config. Printed because every
# topic is prefixed with the device id and guessing the id wastes bench time.
get_mqtt_config() {
  local host=$1
  curl -fsS --max-time 5 "http://$host/config?type=mqtt" | jq -c '.data'
}

save_mqtt_config() {
  local host=$1 json=$2 out http
  # The GET masks the password as "********". Sending that back would store the
  # mask as the password, so the key is dropped unless it was deliberately set.
  json=$(jq -c 'del(.mqttPassword)' <<<"$json")
  out=$(curl -sS --max-time 8 -X POST -H 'Content-Type: application/json' \
        --data-binary "$json" -w $'\n%{http_code}' "http://$host/config/save?type=mqtt" 2>&1) || {
    echo "config save failed: $out" >&2
    return 1
  }
  http=${out##*$'\n'}
  out=${out%$'\n'*}
  if [ "${http:0:1}" != 2 ]; then
    echo "HTTP $http from /config/save: $(jq -r '.error // .message // "no message"' <<<"$out" 2>/dev/null || printf '%s' "$out")" >&2
    return 1
  fi
  printf '%s\n' "$out"
}

watch_topics() {
  local seconds=${1:-60}
  eq3_need mosquitto_sub
  mkdir -p "$EQ3_LOG_DIR"
  echo "watching every topic for ${seconds}s (Ctrl-C stops it early)"
  # Job control, not a courtesy: with `set -m` the background pipeline gets its own
  # process group, so `kill -- -pid` reaches mosquitto_sub and tee, not only the
  # subshell holding the pipe. Without it, killing the subshell left mosquitto_sub
  # running and the `wait` blocked on the pipe it still held open - which is how a
  # 60-second watch ended up sitting on the machine for 20 minutes (seen 2026-12-04).
  set -m
  mosquitto_sub -h 127.0.0.1 -p 1883 -t '#' -v 2>&1 |
    while IFS= read -r line; do
      printf '%s %s\n' "$(date '+%H:%M:%S')" "$line"
    done | tee -a "$MQTT_LOG" &
  local pid=$!
  trap 'kill -- -'"$pid"' 2>/dev/null || true' EXIT INT TERM
  sleep "$seconds"
  kill -- -"$pid" 2>/dev/null || true
  wait "$pid" 2>/dev/null || true
  set +m
}

cmd=${1:-watch}
case $cmd in
  watch)
    watch_topics "${2:-60}"
    ;;
  publish)
    eq3_need mosquitto_pub
    [ $# -ge 3 ] || { usage; exit 2; }
    topic=$2
    payload=$3
    eq3_record "mqtt publish topic=$topic payload=$payload"
    mosquitto_pub -h 127.0.0.1 -p 1883 -t "$topic" -m "$payload" -d 2>&1 |
      grep -Ev '^Sent|^Client|^Setting' || true
    printf 'sent %s -> %s\n' "$payload" "$topic"
    ;;
  topics)
    host=$(eq3_host) || exit 1
    conf=$(get_mqtt_config "$host")
    jq -r 'to_entries[] | select(.key|test("opic")) | "\(.key)=\(.value)"' <<<"$conf"
    printf 'broker=%s:%s connected-state: see `status-eq3.sh` metrics\n' \
      "$(jq -r .mqttBroker <<<"$conf")" "$(jq -r .mqttPort <<<"$conf")"
    ;;
  configure)
    [ $# -ge 2 ] || { echo "configure needs a broker host reachable by the board"; usage; exit 2; }
    host=$(eq3_host) || exit 1
    broker=$2
    port=${3:-1883}
    conf=$(get_mqtt_config "$host")
    merged=$(jq -c --arg b "$broker" --argjson p "$port" '. + {mqttBroker:$b, mqttPort:$p}' <<<"$conf")
    eq3_record "mqtt configure host=$host broker=$broker:$port"
    echo "board's mqtt topics:"
    jq -r 'to_entries[] | select(.key|test("opic")) | "  \(.key)=\(.value)"' <<<"$conf"
    save_mqtt_config "$host" "$merged"
    echo "saved; the board reboots to apply it"
    ;;
  off)
    host=$(eq3_host) || exit 1
    conf=$(get_mqtt_config "$host")
    merged=$(jq -c '. + {mqttBroker:""}' <<<"$conf")
    eq3_record "mqtt off host=$host"
    save_mqtt_config "$host" "$merged"
    echo "broker cleared; the board reboots and MQTT stays down"
    ;;
  -h|--help|help)
    usage
    ;;
  *)
    usage
    exit 2
    ;;
esac
