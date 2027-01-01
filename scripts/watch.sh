#!/bin/bash
# Runs a command, and shows where it is stuck if it does not end in time.
# Usage: scripts/watch.sh SECONDS COMMAND...
# The status is that of the command, or 124 if it was stopped. On macOS, `sample`
# shows what every thread is doing. A job that the CI system stops leaves no log,
# so this has to come first.
# Copyright (c) 2027 Vern AllWorks LLC (vernallworks.com). MIT License.
set -u
limit=$1
shift

family() { # a process and everything below it
    echo "$1"
    for child in $(ps -axo pid=,ppid= | awk -v p="$1" '$2 == p { print $1 }'); do family "$child"; done
}

"$@" &
command=$!
while kill -0 $command 2> /dev/null; do
    if [ $SECONDS -ge "$limit" ]; then
        printf '\nSTUCK: not done after %s seconds: %s\n' "$limit" "$*"
        all=$(family $command)
        ps -axo pid,ppid,stat,etime,command | awk -v ids="$all" 'BEGIN { split(ids, a, "\n"); for (i in a) want[a[i]] = 1 } NR == 1 || want[$1]' | cut -c1-300
        for p in $all; do
            name=$(ps -o comm= -p "$p")
            case $name in '' | *make | *sh) continue ;; esac
            printf '\n--- %s %s: open files, then threads\n' "$p" "$name"
            if command -v lsof > /dev/null; then lsof -p "$p" 2> /dev/null | awk '$4 ~ /^[0-9]/' | cut -c1-160 | head -20; fi
            if command -v sample > /dev/null; then sample "$p" 1 -mayDie 2>&1 | sed '/^Binary Images/,$d' | head -200; fi
        done
        # tests/run.sh keeps the output of its parts here until all are done
        tail -n 20 "${TMPDIR:-/tmp}"/tmp.*/{language,effects,tools,native} 2> /dev/null
        # shellcheck disable=SC2086 # one word for each process
        kill -9 $all 2> /dev/null
        exit 124
    fi
    sleep 1
done
wait $command
