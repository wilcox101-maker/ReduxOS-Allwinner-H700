#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for setup-build-host.sh's have_archive_suites (which archive.ubuntu.com suites the host already lists, so
# reduxos-amd64-primary.sources adds only the missing ones). Fixtures: Ubuntu 24.04's stock deb822 ubuntu.sources,
# header comments included ("## URIs:" / "## Suites:" lines broke the first parser), a CI-runner style
# azure.archive.ubuntu.com mirror, and a one-line .list entry. No root, nothing written outside a temp dir.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
load() {   # $1 = fixture dir standing in for /etc/apt
	sed -n '/^have_archive_suites()/,/^}/p' "$HERE/tools/setup-build-host.sh" |
		sed "s#/etc/apt/sources.list.d#$1/sources.list.d#g; s#/etc/apt/sources.list #$1/sources.list #" > "$T/f.sh"
	# shellcheck disable=SC1091
	. "$T/f.sh"
}
check() {  # $1 name, $2 fixture dir, $3 expected suites (sorted, space separated)
	load "$2"; got=$(have_archive_suites | sort -u | tr '\n' ' '); got=${got% }
	if [ "$got" = "$3" ]; then ok "$1"; else bad "$1" "got '$got', want '$3'"; fi
}
grep -q '^have_archive_suites()' "$HERE/tools/setup-build-host.sh" || { echo "have_archive_suites not found"; exit 1; }

A=$T/stock; mkdir -p "$A/sources.list.d"
cat > "$A/sources.list.d/ubuntu.sources" <<'SRC'
## Ubuntu distribution repository
##
## Types: Append deb-src to enable the fetching of source package.
## URIs: A URL to the repository (you may add multiple URLs)
## Suites: The following additional suites can be configured
##   <name>-updates   - Major bug fix updates produced after the final release of the
## Components: Aside from main, the following components can be added to the list
Types: deb
URIs: http://archive.ubuntu.com/ubuntu/
Suites: noble noble-updates noble-backports
Components: main universe restricted multiverse
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg

## Ubuntu security updates. Aside from URIs and Suites,
## this should mirror your choices in the previous section.
Types: deb
URIs: http://security.ubuntu.com/ubuntu/
Suites: noble-security
Components: main universe restricted multiverse
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
SRC
check "stock 24.04 ubuntu.sources (with header comments)" "$A" "noble noble-backports noble-updates"

# our own file is ignored, so a re-run doesn't count what the last run added
printf 'Types: deb\nURIs: http://archive.ubuntu.com/ubuntu\nSuites: noble-security\n' > "$A/sources.list.d/reduxos-amd64-primary.sources"
check "own reduxos-*.sources ignored" "$A" "noble noble-backports noble-updates"

B=$T/azure; mkdir -p "$B/sources.list.d"
printf 'Types: deb\nURIs: http://azure.archive.ubuntu.com/ubuntu/\nSuites: noble noble-updates noble-backports\nComponents: main\n' \
	> "$B/sources.list.d/ubuntu.sources"
check "CI runner mirror (azure.archive) is not archive.ubuntu.com" "$B" ""

printf 'deb [arch=amd64] http://azure.archive.ubuntu.com/ubuntu noble main\ndeb [arch=amd64] http://archive.ubuntu.com/ubuntu noble-security main\n# deb http://archive.ubuntu.com/ubuntu noble main\n' \
	> "$B/sources.list"
check "one-line .list: archive only, comments skipped" "$B" "noble-security"

if [ $fail = 0 ]; then echo "test-apt-sources: all cases pass"; else echo "test-apt-sources: FAILED"; exit 1; fi
