#!/usr/bin/env bash
# Build and run the QtTest suite. No Python, no Qt display required.
# Usage: ./test.sh [--build-dir PATH] [extra CMake arguments]
# --build-dir wins over QT_RSYNC_BUILD_DIR; a bare first path does too.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
BUILD=${QT_RSYNC_BUILD_DIR:-/tmp/opencode/qt-rsync-build}
CMAKE_ARGS=()
POSITIONAL_SEEN=0
while [ "$#" -gt 0 ]; do
  case "$1" in
    --build-dir)
      if [ "$#" -lt 2 ]; then
        printf 'test.sh: --build-dir needs a path\n' >&2
        exit 2
      fi
      BUILD=$2
      shift 2
      ;;
    --build-dir=*)
      BUILD=${1#--build-dir=}
      shift
      ;;
    -*)
      CMAKE_ARGS+=("$1")
      shift
      ;;
    *)
      # One bare path is accepted as the build dir; the rest stay CMake args.
      if [ "$POSITIONAL_SEEN" -eq 0 ]; then
        BUILD=$1
        POSITIONAL_SEEN=1
      else
        CMAKE_ARGS+=("$1")
      fi
      shift
      ;;
  esac
done
export QT_QPA_PLATFORM=offscreen
cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release "${CMAKE_ARGS[@]}"
cmake --build "$BUILD"
ctest --test-dir "$BUILD" --output-on-failure
