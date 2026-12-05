#!/bin/sh
# Build and run the sensor event detector's host tests (main/pet/events.cpp),
# plus the trace replay tool. No hardware needed.
#   tools/host/events_test/run.sh
set -e
cd "$(dirname "$0")/../../.."
D=tools/host/events_test
mkdir -p "$D/build"
clang++ -std=c++17 -O2 -Wall -Wextra -I main $D/events_test.cpp main/pet/events.cpp -o "$D/build/events_test"
clang++ -std=c++17 -O2 -Wall -Wextra -I main $D/replay.cpp main/pet/events.cpp -o "$D/build/replay"
"$D/build/events_test"
