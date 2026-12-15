#!/bin/sh
# Builds and runs the FreeInkThai host tests (freestanding C++17, no device).
set -e
cd "$(dirname "$0")"
BUILD_DIR="${TMPDIR:-/tmp}/freeinkthai-tests"
rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR"
python3 ../../tools/build_dict.py ../../data/thaidict.txt "$BUILD_DIR/thai.dict"
c++ -std=c++17 -O1 -Wall -Wextra -Werror -I../../include ../../src/FreeInkThai.cpp test_thai.cpp \
  -o "$BUILD_DIR/test_thai"
"$BUILD_DIR/test_thai" "$BUILD_DIR/thai.dict" segment_goldens.txt
