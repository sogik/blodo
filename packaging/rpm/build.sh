#!/usr/bin/env bash
# Both AppImages are sources so COPR can rebuild the same SRPM on either CPU.
set -euo pipefail
version=${1:?version}
[[ $version =~ ^[0-9]+(\.[0-9]+)*(~[a-zA-Z0-9.]+)?$ ]]
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/SOURCES"
cp Blodo-{x86_64,aarch64}.AppImage "$tmp/SOURCES/"
sed "s/@VERSION@/$version/" packaging/rpm/blodo.spec.in > "$tmp/blodo.spec"
rpmbuild --define "_topdir $tmp" -ba "$tmp/blodo.spec"
cp "$tmp"/RPMS/"$(uname -m)"/blodo-*.rpm .
if [[ $(uname -m) == x86_64 ]]; then
    cp "$tmp"/SRPMS/blodo-*.src.rpm .
fi
