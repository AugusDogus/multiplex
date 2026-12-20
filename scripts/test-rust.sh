#!/usr/bin/env sh
set -eu

if [ -z "${VK_DRIVER_FILES:-}" ] && [ -z "${VK_ICD_FILENAMES:-}" ]; then
  if ! (command -v vulkaninfo >/dev/null 2>&1 && vulkaninfo --summary >/dev/null 2>&1); then
    for icd in /usr/share/vulkan/icd.d/lvp_icd.*.json /etc/vulkan/icd.d/lvp_icd.*.json /nix/store/*/share/vulkan/icd.d/lvp_icd.*.json; do
      if [ -f "$icd" ]; then
        export VK_DRIVER_FILES="$icd"
        export VK_ICD_FILENAMES="$icd"
        break
      fi
    done
  fi
fi

exec cargo test --workspace "$@"
