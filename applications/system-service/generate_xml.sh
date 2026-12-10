#!/bin/sh
cd "$(dirname "$0")"
mkdir -p ../../interfaces
p() {
    echo "qdbuscpp2xml $1"
    target="../../interfaces/$(basename "$1" .h).xml"
    tmp="$(mktemp "${target}.XXXXXX")"
    qdbuscpp2xml -A "$1" -o "$tmp"
    cmp -s "$tmp" "$target" || cp "$tmp" "$target"
    rm -f "$tmp"
}

p dbusservice.h
p network.h
p bss.h
p application.h
p screenshot.h
p notification.h
\ls ./*api.h | while read file; do
    p "$file"
done
