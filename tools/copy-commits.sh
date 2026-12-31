#!/usr/bin/env bash
# Copies commits onto the current branch without taking them over: the author and the
# committer of each one stay the people who wrote it and who landed it. Otherwise a release
# cut from dev puts whoever copied it on every foreign commit, where they did nothing.
#
# Usage: copy-commits.sh FROM..TO
#
# Conflicts stop it like cherry-pick does; resolve them and run it again from the next
# commit.
set -euo pipefail

range=${1:?the commits to copy, as FROM..TO}

for sha in $(git rev-list --reverse "$range"); do
    name=$(git log -1 --format=%cn "$sha")
    email=$(git log -1 --format=%ce "$sha")
    date=$(git log -1 --format=%cI "$sha")
    GIT_COMMITTER_NAME=$name GIT_COMMITTER_EMAIL=$email GIT_COMMITTER_DATE=$date \
        git cherry-pick "$sha"
done
