#!/usr/bin/env bash
set -eu
if [[ $GITHUB_EVENT_NAME == pull_request ]]; then
    echo "0.0.0~pr${GITHUB_RUN_NUMBER}"
elif [[ $GITHUB_REF_NAME =~ ^v([0-9]+\.[0-9]+\.[0-9]+)(-([a-zA-Z0-9.]+))?$ ]]; then
    version=${GITHUB_REF_NAME#v}
    echo "${version/-/\~}"
else
    echo "Unsupported release tag: $GITHUB_REF_NAME" >&2
    exit 1
fi
