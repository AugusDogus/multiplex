#!/usr/bin/env bash
# Installs Ubuntu packages on a CI machine. A mirror that stops answering costs one try here, not the
# whole job: apt itself would wait for it without end.
set -uo pipefail

apt() {
  sudo DEBIAN_FRONTEND=noninteractive timeout --kill-after=10 "$1" \
    apt-get -o Acquire::Retries=3 -o Acquire::http::Timeout=20 -o Acquire::https::Timeout=20 "${@:2}"
}

for try in 1 2 3; do
  # What a try cut short left half done.
  sudo dpkg --configure -a
  if apt 90 update && apt 240 install -y --no-install-recommends "$@"; then exit 0; fi
  echo "Try $try of 3 to install the packages did not finish." >&2
  # The mirror next to the machine comes first on its list, and can be too slow for any try. The ones
  # after it are Ubuntu's own.
  [ ! -f /etc/apt/apt-mirrors.txt ] || sudo sed -i '/azure/d' /etc/apt/apt-mirrors.txt
  sleep $((try * 5))
done
echo "The packages could not be installed. The package mirror may be down: run the job again later." >&2
exit 1
