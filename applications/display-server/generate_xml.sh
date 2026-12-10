#!/bin/sh
cd "$(dirname "$0")"
mkdir -p ../../interfaces
p() {
    echo "qdbuscpp2xml $1 -> $2.xml"
    target="../../interfaces/$2.xml"
    tmp="$(mktemp "${target}.XXXXXX")"
    qdbuscpp2xml -A "$1" -o "$tmp" -t "FrameBufferInfo=(iii)"
    cmp -s "$tmp" "$target" || cp "$tmp" "$target"
    rm -f "$tmp"
}

p dbusinterface.h blight
