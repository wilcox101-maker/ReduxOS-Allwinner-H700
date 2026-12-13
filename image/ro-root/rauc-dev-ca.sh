#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# rauc-dev-ca.sh DIR — make a throwaway DEVELOPMENT signing certificate for RAUC bundles: DIR/cert.pem (the
# keyring a development A/B image trusts) and DIR/key.pem (signs bundles; stays in DIR, never in an image or a
# CI artifact). A self-signed certificate used as its own keyring is the minimal setup in RAUC's docs
# (rauc.readthedocs.io, "Getting Started > Signing your bundle"). Release images use the maintainer's CA
# instead (RAUC_KEYRING for build-ro-image.sh; RAUC_CERT/RAUC_KEY for build-bundle.sh): that key is the
# maintainer's decision and is not made here. Existing files in DIR are reused, so an image and the bundles
# built next to it share one key.
set -euo pipefail
D=${1:?usage: rauc-dev-ca.sh DIR}
mkdir -p "$D"; chmod 0700 "$D"
if [ -s "$D/cert.pem" ] && [ -s "$D/key.pem" ]; then echo "RAUC dev CA: reusing $D"; exit 0; fi
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 3650 \
	-subj "/O=ReduxOS development (not for release)/CN=ReduxOS dev bundle signer $(date -u +%Y%m%dT%H%M%SZ)" \
	-addext "keyUsage=critical,digitalSignature" -addext "extendedKeyUsage=emailProtection" \
	-keyout "$D/key.pem" -out "$D/cert.pem" 2>/dev/null
chmod 0600 "$D/key.pem"
echo "RAUC dev CA: new throwaway key in $D (development only)"
