#!/bin/sh
# Configure Apsilume from this repository root.
set -eu
project_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$project_dir"
cmake -S . -B build-s4 -DCMAKE_BUILD_TYPE=Release -DORBITSIMLITE_BUILD_DEMO=ON -DORBITSIMLITE_BUILD_TESTS=ON
cmake --build build-s4 -j 2
exec ./build-s4/orbit_simulator "$@"
