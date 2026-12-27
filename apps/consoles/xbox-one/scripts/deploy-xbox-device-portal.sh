#!/usr/bin/env sh
set -eu

# Deploy the package from CI or package.ps1 to an Xbox One / Xbox One X in Retail Dev Mode
# via Xbox Device Portal (https://<XBOX_IP>:11443).
: "${XBOX_IP:?Set XBOX_IP to your Xbox One / One X Dev Mode IP address.}"
: "${XBOX_USER:?Set XBOX_USER to your Xbox Device Portal username.}"
: "${XBOX_PASS:?Set XBOX_PASS to your Xbox Device Portal password.}"

PKG_PATH=${1:-"build/Multiplex.msix"}
if [ ! -s "$PKG_PATH" ]; then
  echo "MSIX package missing: $PKG_PATH" >&2
  exit 1
fi

# The portal only takes uploads from outside a browser if the name says "auto-".
curl --fail-with-body -k -u "auto-${XBOX_USER}:${XBOX_PASS}" \
  -F "package=@${PKG_PATH}" \
  "https://${XBOX_IP}:11443/api/app/packagemanager/package?package=$(basename "$PKG_PATH")"
echo ""
echo "Uploaded ${PKG_PATH} to Xbox Device Portal at https://${XBOX_IP}:11443"
