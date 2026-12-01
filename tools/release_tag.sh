#!/usr/bin/env bash
#
# Put the tag of a release on a commit the cloud has tested.
#
# The gate of a release is the `ci` run of GitHub Actions, not a `make ci` on a
# laptop: the runner is clean, the machine is not the one of the person, and a
# local run costs half an hour of the host the person is using. This script
# makes that rule mechanical - it refuses to tag a commit that has no green
# `ci` run, so "the tests are green" is a fact of the commit and not a memory
# of the session.
#
#   tools/release_tag.sh v2.6.0-rc2            # HEAD
#   tools/release_tag.sh v2.6.0 <sha>          # a named commit
#   tools/release_tag.sh --force v2.6.0 <sha>  # move an existing tag
#
# The release workflow runs the tests again before it publishes, so a tag that
# passes here is checked twice: once by `ci` on the branch, once by `release` on
# the tag.
set -euo pipefail

force=""
if [ "${1:-}" = "--force" ]; then
    force="--force"
    shift
fi

tag="${1:-}"
sha="${2:-$(git rev-parse HEAD)}"

if [ -z "$tag" ]; then
    echo "usage: tools/release_tag.sh [--force] <tag> [commit]" >&2
    exit 2
fi

if ! command -v gh >/dev/null 2>&1; then
    echo "release-tag: gh is not installed" >&2
    exit 2
fi

git fetch --quiet origin

if ! git cat-file -e "${sha}^{commit}" 2>/dev/null; then
    echo "release-tag: $sha is not a commit of this clone" >&2
    exit 2
fi

# The commit has to be on a branch of the remote: a run of the cloud exists
# only for a commit that was pushed somewhere.
if [ -z "$(git branch -r --contains "$sha" 2>/dev/null | head -1)" ]; then
    echo "release-tag: $sha is not on any branch of origin; push it first" >&2
    exit 2
fi

# The latest `ci` run of that exact commit.
run=$(gh run list --workflow ci.yml --limit 60 \
    --json databaseId,headSha,status,conclusion \
    --jq "[.[] | select(.headSha == \"$sha\")] | first // empty")

if [ -z "$run" ]; then
    echo "release-tag: no ci run for $sha; push the commit and wait for the cloud" >&2
    exit 1
fi

id=$(printf '%s' "$run" | python3 -c 'import json,sys; print(json.load(sys.stdin)["databaseId"])')
status=$(printf '%s' "$run" | python3 -c 'import json,sys; print(json.load(sys.stdin)["status"])')
conclusion=$(printf '%s' "$run" | python3 -c 'import json,sys; print(json.load(sys.stdin).get("conclusion") or "")')

if [ "$status" != "completed" ]; then
    echo "release-tag: ci run $id of $sha is $status; waiting for it" >&2
    gh run watch "$id" --exit-status --interval 30 >/dev/null || true
    conclusion=$(gh run view "$id" --json conclusion --jq '.conclusion')
fi

if [ "$conclusion" != "success" ]; then
    echo "release-tag: ci run $id of $sha is '$conclusion'; the tag is not put" >&2
    exit 1
fi

if git rev-parse -q --verify "refs/tags/$tag" >/dev/null && [ -z "$force" ]; then
    echo "release-tag: tag $tag exists; --force moves it" >&2
    exit 1
fi

echo "release-tag: ci run $id of $sha is green; the tag $tag is put on it"
git tag -a $force "$tag" "$sha" -m "Micro OS $tag"
git push --quiet ${force:+--force} origin "$tag"

echo "release-tag: the release workflow of $tag is on its way (gh run list --workflow release.yml)"
