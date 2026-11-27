#!/bin/sh
# Synthetic QEMU: writes SYNTH_SERIAL to the -serial log and exits SYNTH_STATUS.
# It exists so the boot marker, exit-status and timeout paths can be exercised
# without a kernel.
serial=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        -serial)
            shift
            case "$1" in
                file:*) serial=${1#file:} ;;
            esac
            ;;
    esac
    shift
done
if [ -n "$serial" ]; then
    printf '%s' "${SYNTH_SERIAL:-}" >"$serial"
fi
exit "${SYNTH_STATUS:-1}"
