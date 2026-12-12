#!/bin/sh
set -eu
cd "$(dirname "$0")"
mkdir -p build
head -7 original.sha256 | sha256sum -c -
cc -std=c11 -O2 -Wall -Wextra -Werror -DE3Q_HOST_TEST -I/usr/include/libdrm bridge-host-test.c -o build/bridge-host-test -ldrm -lgbm -ldl -pthread
./build/bridge-host-test
cc -std=c11 -O3 -Wall -Wextra -Werror -fPIC -shared -I/usr/include/libdrm bridge.c gpu-copy.c -o build/libe3q-linear-alpha-phoc-bridge-r3ad.so -Wl,-z,defs -lgbm -ldrm -lEGL -lGLESv2 -pthread -ldl
sha256sum build/*.so
readelf -d build/*.so | grep NEEDED
