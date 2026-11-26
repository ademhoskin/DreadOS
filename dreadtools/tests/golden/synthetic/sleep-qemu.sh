#!/bin/sh
# Synthetic QEMU that outlives any short --timeout, so the timeout branch and
# its trace re-run are observable.
sleep 5
exit 1
