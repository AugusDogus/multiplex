# Dolphin on a private Xvfb with software GL, for the GameCube and Wii smoke
# tests. Dolphin publishes no Linux binaries, so this is Arch's package, with
# the base image and the package archive pinned to the same day.
FROM docker.io/library/archlinux@sha256:ff915a70e9b20e35d4bd0b596df4d5955ad252c3df03b9fcc8f71890ea5ae334

RUN printf 'Server=https://archive.archlinux.org/repos/2026/12/20/$repo/os/$arch\n' \
      >/etc/pacman.d/mirrorlist && \
    pacman -Sy --noconfirm --needed --disable-download-timeout \
      dnsmasq dolphin-emu imagemagick iproute2 mesa socat xorg-server-xvfb \
      xorg-xauth && \
    rm -rf /var/cache/pacman/pkg/*
