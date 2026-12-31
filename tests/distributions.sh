#!/bin/bash
# Runs smoke.sh with a package on the distributions of its processor. Usage: distributions.sh PACKAGE.tar.xz [IMAGE ...]
set -eu
here=$(cd "$(dirname "$0")" && pwd); package=$1; shift
dir=$(mktemp -d); mkdir "$dir/p"; tar xf "$package" -C "$dir/p" --strip-components 1; cp "$here/smoke.sh" "$dir/"
platform= limit=60
case $(basename "$package") in
  *-linux-musl.*) images="alpine:3.20 alpine:3.22 alpine:edge" ;;
  *-x86_64-linux.*) images="ubuntu:20.04 ubuntu:22.04 ubuntu:24.04 debian:12 debian:13 fedora:latest almalinux:8 almalinux:9 almalinux:10 amazonlinux:2023 opensuse/tumbleweed archlinux:latest" ;;
  *-aarch64-linux.*) images="ubuntu:22.04 ubuntu:24.04 debian:12 debian:13 fedora:latest almalinux:9 almalinux:10 amazonlinux:2023 opensuse/tumbleweed" ;;
  *-riscv64-linux.*) platform=linux/riscv64 images="ubuntu:24.04 debian:13" ;;
  *-ppc64le-linux.*) platform=linux/ppc64le images="ubuntu:24.04 debian:13" ;;
  *-s390x-linux.*) platform=linux/s390x images="ubuntu:24.04 debian:13" ;;
  *-loongarch64-linux.*) platform=linux/loong64 images="ghcr.io/loong64/debian:trixie" ;;
esac
[ -z "$platform" ] || limit=900 # emulated
[ $# = 0 ] || images=$*
cat > "$dir/run.sh" <<'R'
set -e
if command -v apt-get; then export DEBIAN_FRONTEND=noninteractive; apt-get update -qq; apt-get install -y -qq binutils libc6-dev
elif command -v dnf; then dnf install -y -q binutils glibc-devel findutils diffutils
elif command -v zypper; then zypper -nq install binutils glibc-devel diffutils
elif command -v pacman; then pacman -Sy --noconfirm --needed binutils diffutils glibc linux-api-headers
else apk add -q bash binutils musl-dev coreutils; fi > /tmp/log 2>&1 || { tail /tmp/log; exit 1; }
exec bash /t/smoke.sh /t/p/bin/gccplus
R
test_one() { docker run --rm ${platform:+--platform "$platform"} -e LIMIT=$limit -v "$dir:/t:ro" "$1" sh /t/run.sh; }
bad=0
for i in $images; do
  start=$(date +%s)
  if test_one "$i" > "$dir/log" 2>&1; then echo "ok: $i ($(grep -c '^ok' "$dir/log") tests, $(($(date +%s) - start)) s)"; else bad=1; echo "FAILED: $i"; tail -40 "$dir/log"; grep '^WRONG' "$dir/log" || true; fi
done
rm -rf "$dir"; exit $bad
