#!/bin/sh
# Run from a checkout or an unpacked source archive on a Docker host.
set -eu
cd "$(dirname "$0")/.."
docker build --platform linux/amd64 -t pocketdash-build .
docker run --rm --platform linux/amd64 -v "$PWD:/work" pocketdash-build
