# Use Factory programs from Bash 3.2 or later. Needs `factory` on the PATH, or
# its path in $FACTORY.
#
#     . factory.sh
#     factory_host_price() { echo 25; }         # a `foreign fn price`; gets JSON in $1
#     factory_start shop.fact
#     factory_run total '{"lines": [{"sku": "bolt", "count": 4}]}' && echo "$FACTORY_RESULT"
#     factory_stop
#
# factory_run returns 0 and sets FACTORY_RESULT, or returns 1 and sets
# FACTORY_KIND and FACTORY_MESSAGE. FACTORY_ANSWER is the whole answer. All are
# JSON, except for FACTORY_KIND. One program can run at a time.
#
# For a single call, `factory call FILE FUNCTION ARGUMENTS OPTIONS` is enough.
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
# shellcheck shell=bash disable=SC2034,SC2154

# Print a text as a JSON string.
factory_text() {
    local s=$1 out='' c i
    s=${s//\\/\\\\}
    s=${s//\"/\\\"}
    s=${s//$'\n'/\\n}
    s=${s//$'\t'/\\t}
    s=${s//$'\r'/\\r}
    if [[ $s == *[$'\001'-$'\037']* ]]; then
        for ((i = 0; i < ${#s}; i++)); do
            c=${s:i:1}
            if [[ $c == [$'\001'-$'\037'] ]]; then printf -v c '\\u%04x' "'$c"; fi
            out+=$c
        done
        s=$out
    fi
    printf '"%s"' "$s"
}

# Take the first field of $_factory_line off it and put it in $_factory_field.
_factory_next() {
    _factory_field=${_factory_line%%$'\t'*}
    if [[ $_factory_line == *$'\t'* ]]; then _factory_line=${_factory_line#*$'\t'}; else _factory_line=''; fi
}

factory_start() {
    local dir
    [[ -z ${_factory_pid:-} ]] || { echo 'factory_start: a program is running; call factory_stop first' >&2; return 1; }
    if ((BASH_VERSINFO[0] >= 4)) && [[ -z ${_factory_fifos:-} ]]; then
        # In eval, because Bash 3 cannot read it.
        eval 'coproc _factory_pipes { exec "${FACTORY:-factory}" serve "$1" 8>&- 9>&-; }' || return 1
        _factory_pid=$!
        eval "exec 8>&${_factory_pipes[1]} 9<&${_factory_pipes[0]} ${_factory_pipes[1]}>&- ${_factory_pipes[0]}<&-"
    else
        dir=$(mktemp -d "${TMPDIR:-/tmp}/factory.XXXXXX") || return 1
        mkfifo "$dir/in" "$dir/out" || return 1
        "${FACTORY:-factory}" serve "$1" < "$dir/in" > "$dir/out" 8>&- 9>&- &
        _factory_pid=$!
        exec 8> "$dir/in" 9< "$dir/out"
        rm -rf "$dir"
    fi
    IFS= read -r _factory_line <&9
    _factory_next
    if [[ $_factory_field == ready ]]; then
        FACTORY_SCHEMA=$_factory_line
        return 0
    fi
    FACTORY_KIND=program_errors FACTORY_MESSAGE=$_factory_line
    factory_stop
    return 1
}

# factory_run FUNCTION [ARGUMENTS [OPTIONS]]
factory_run() {
    local arguments=${2:-} options=${3:-} function out status LC_ALL=C
    FACTORY_RESULT='' FACTORY_KIND='' FACTORY_MESSAGE='' FACTORY_ANSWER=''
    # Inside JSON strings these are escaped, so the raw ones are only layout.
    arguments=${arguments//[$'\n\t\r']/ } options=${options//[$'\n\t\r']/ }
    [[ $1 =~ ^[a-z_][a-z0-9_]*$ && -n ${_factory_pid:-} ]] || { FACTORY_KIND=bad_request FACTORY_MESSAGE='"no program is running, or the name is not a function"'; return 1; }
    printf 'call\t%s\t%s\t%s\n' "$1" "$arguments" "$options" >&8 || return 1
    while IFS= read -r _factory_line <&9; do
        _factory_next
        case $_factory_field in
        result)
            _factory_next
            FACTORY_RESULT=$_factory_field FACTORY_ANSWER=$_factory_line
            return 0
            ;;
        fault)
            _factory_next
            FACTORY_KIND=$_factory_field
            _factory_next
            FACTORY_MESSAGE=$_factory_field FACTORY_ANSWER=$_factory_line
            return 1
            ;;
        foreign)
            _factory_next
            function=$_factory_field
            if [[ $function =~ ^[a-z_][a-z0-9_]*$ ]] && declare -F "factory_host_$function" > /dev/null; then
                # The function must not read the answers that are meant for us.
                out=$("factory_host_$function" "$_factory_line" < /dev/null 8>&- 9<&-)
                status=$?
            else
                out="the host has no function \`$function\`" status=1
            fi
            if [[ $status == 0 ]]; then printf 'ok\t%s\n' "${out//[$'\n\t\r']/ }" >&8
            else printf 'error\t%s\n' "$(factory_text "${out:-the host failed}")" >&8; fi
            ;;
        esac
    done
    FACTORY_KIND=ended FACTORY_MESSAGE='"factory ended"'
    return 1
}

factory_stop() {
    [[ -n ${_factory_pid:-} ]] || return 0
    exec 8>&- 9<&-
    wait "$_factory_pid" 2> /dev/null
    _factory_pid=''
}
