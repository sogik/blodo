#!/usr/bin/env bash
# GitHub builds its notes from the pull requests merged into the released branch. A release
# cut by copying commits from dev therefore loses the credit of everyone whose pull request
# went to dev instead: neither the change nor the person shows up.
#
# This adds those people to New Contributors, in the same words and format GitHub uses, and
# leaves every other line of the notes as it is.
#
# It also undoes the other copy artefact: a cherry-picked release repeats commits the previous
# release already announced, and GitHub lists them again because their SHAs are new. Lines for
# pull requests the previous release already named, and New Contributors entries for people it
# already credited, are dropped here.
#
# Usage: release-notes.sh PREVIOUS_TAG TAG OWNER/NAME NOTES_FILE
set -euo pipefail

prev=${1:?the tag before this release}
tag=${2:?the tag being released}
repo=${3:?the repository, as owner/name}
notes=${4:?the file with the notes from GitHub}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# The notes of the previous release, to know what it already announced.
gh release view "$prev" -R "$repo" --json body -q .body > "$work/prev"

# Drop the lines and people the previous release already announced.
python3 - "$notes" "$work/prev" <<'PY'
import re
import sys

notes_file, prev_file = sys.argv[1], sys.argv[2]
prev = open(prev_file).read()
prev_prs = set(re.findall(r"/pull/(\d+)", prev))

kept = []
for line in open(notes_file).read().splitlines():
    m = re.match(r"\* .*https://github\.com/[^/]+/[^/]+/pull/(\d+)\s*$", line)
    if m and m.group(1) in prev_prs:
        continue
    kept.append(line)

if "## New Contributors" in kept:
    at = kept.index("## New Contributors")
    end = at + 1
    while end < len(kept) and not (kept[end].startswith("## ") or kept[end].startswith("**Full Changelog**")):
        end += 1
    entries = [l for l in kept[at + 1:end] if l.strip()]
    fresh = []
    for e in entries:
        m = re.search(r"@([\w-]+)", e)
        if m and ("@" + m.group(1)) in prev:
            continue
        fresh.append(e)
    if not fresh:
        del kept[at:end]
    elif len(fresh) != len(entries):
        kept[at + 1:end] = fresh + [""]

open(notes_file, "w").write("\n".join(kept) + "\n")
PY

# Who had already contributed before this release.
git log "$prev" --format='%ae' | tr '[:upper:]' '[:lower:]' | sort -u > "$work/before"

# Everyone who contributed in this release, oldest commit first.
git log --reverse --format='%ae%x09%H' "$prev..$tag" > "$work/range"

# The first commit of each one, for those who were not there before.
declare -A first=()
while IFS=$'\t' read -r email sha; do
    email=$(printf '%s' "$email" | tr '[:upper:]' '[:lower:]')
    if grep -qxF -- "$email" "$work/before"; then continue; fi
    if [ -z "${first[$email]:-}" ]; then first[$email]=$sha; fi
done < "$work/range"

: > "$work/added"
for email in "${!first[@]}"; do
    sha=${first[$email]}
    login=$(gh api "repos/$repo/commits/$sha" --jq '.author.login // empty' 2>/dev/null || true)
    # A commit with no account behind it cannot be credited, and one already named, in these
    # notes or in the previous release's, is done.
    if [ -z "$login" ] || grep -qF -- "@$login" "$notes"; then continue; fi
    if grep -qE "@$login([^A-Za-z0-9-]|$)" "$work/prev"; then continue; fi
    # The pull request of that first commit: from its title, or from the branch it went to.
    subject=$(git log -1 --format=%s "$sha")
    num=""
    if [[ $subject =~ \(#([0-9]+)\)$ ]]; then num=${BASH_REMATCH[1]}; fi
    if [ -z "$num" ]; then
        num=$(gh api "repos/$repo/commits/$sha/pulls" --jq '[.[] | select(.base.ref != "dev")][0].number // empty' 2>/dev/null || true)
    fi
    if [ -z "$num" ]; then continue; fi
    printf '* @%s made their first contribution in https://github.com/%s/pull/%s\n' \
        "$login" "$repo" "$num" >> "$work/added"
done

if [ ! -s "$work/added" ]; then
    echo "everyone in $prev..$tag is already credited"
    exit 0
fi

sort -o "$work/added" "$work/added"
python3 - "$notes" "$work/added" <<'PY'
import sys

notes, added = sys.argv[1], sys.argv[2]
lines = open(notes).read().splitlines()
new = open(added).read().splitlines()
heading = "## New Contributors"


def is_heading(line):
    return line.startswith("## ") or line.startswith("**Full Changelog**")


if heading in lines:
    at = lines.index(heading)
    end = at + 1
    while end < len(lines) and not is_heading(lines[end]):
        end += 1
    # Keep the blank line that closes the list, if there is one.
    while end > at + 1 and lines[end - 1].strip() == "":
        end -= 1
    lines[end:end] = new
else:
    # GitHub left the section out, so it goes before the changelog.
    at = len(lines)
    for i, line in enumerate(lines):
        if line.startswith("**Full Changelog**"):
            at = i
            break
    block = new + [""]
    if at == len(lines):
        lines = lines + [""] + [heading] + block
    else:
        lines[at:at] = [heading] + block

open(notes, "w").write("\n".join(lines) + "\n")
PY

echo "credited:"
cat "$work/added"
