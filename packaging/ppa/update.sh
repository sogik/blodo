#!/usr/bin/env bash
# Build, sign and upload the PPA source package for one Ubuntu series.
#
# Usage: packaging/ppa/update.sh <series> <version>
#   series  one of: noble resolute stonking tenacious
#   version like 0.4.0 (the release tag without the leading v)
#
# Needs: curl, python3, dpkg-dev, devscripts, dput-ng, fakeroot.
# The GPG private key comes from the environment (PPA_GPG_PRIVATE_KEY, armored);
# an ephemeral GNUPGHOME is used and removed afterwards.
set -euo pipefail

series=${1:?usage: update.sh SERIES VER}
ver=${2:?usage: update.sh SERIES VER}
: "${PPA_GPG_PRIVATE_KEY:?Missing PPA_GPG_PRIVATE_KEY}"
keyid=3A80EF0B10FA1892C55CA60303CB9522A19438B0
repo=https://github.com/sogik/blodo
tag=v$ver

here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work" "${GNUPGHOME:-}"' EXIT

# Revision N: highest one already published for this series, plus one.
n=$(curl -fsS "https://api.launchpad.net/devel/~sogik/+archive/ubuntu/blodo?ws.op=getPublishedSources&source_package_name=blodo" \
  | python3 -c '
import json, re, sys
ver, ser = sys.argv[1], sys.argv[2]
n = 0
for e in json.load(sys.stdin).get("entries", []):
    m = re.match(r"^%s~%s(\d+)$" % (re.escape(ver), re.escape(ser)), e["source_package_version"])
    if m:
        n = max(n, int(m.group(1)))
print(n + 1)
' "$ver" "$series")

cp -a "$here/debian" "$work/"
curl -fsSL -o "$work/Blodo-x86_64.AppImage"  "$repo/releases/download/$tag/Blodo-x86_64.AppImage"
curl -fsSL -o "$work/Blodo-aarch64.AppImage" "$repo/releases/download/$tag/Blodo-aarch64.AppImage"
curl -fsSL -o "$work/SHA256SUMS.txt"         "$repo/releases/download/$tag/SHA256SUMS.txt"
grep -E 'Blodo-(x86_64|aarch64)\.AppImage$' "$work/SHA256SUMS.txt" | (cd "$work" && sha256sum -c -)

cat > "$work/debian/changelog" <<EOF
blodo ($ver~$series$n) $series; urgency=medium

  * Package $ver from the release AppImages.

 -- sogik <itssogik@gmail.com>  $(date -R)
EOF

(cd "$work" && dpkg-buildpackage -S -us -uc)

# dpkg-buildpackage writes the upload files to the PARENT of the source dir.
outdir=$(cd "$work/.." && pwd)

export GNUPGHOME=$(mktemp -d)
chmod 700 "$GNUPGHOME"
printf '%s' "$PPA_GPG_PRIVATE_KEY" | gpg --batch --import
changes="$outdir/blodo_${ver}~${series}${n}_source.changes"
debsign -k "$keyid" "$changes"

printf '[blodo]\nfqdn = ppa.launchpad.net\nmethod = ftp\nincoming = ~sogik/ubuntu/blodo/\nlogin = anonymous\nallow_unsigned_uploads = 0\n' > "$HOME/.dput.cf"
dput --force blodo "$changes"