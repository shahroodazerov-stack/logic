#!/bin/bash
# Ubuntu packages needed to build Darling with its guest gates and to run them.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
apt-get install -y --no-install-recommends \
	clang-14 llvm-14 llvm-14-dev llvm-14-tools lld-14 cmake ninja-build build-essential bison flex pkg-config git git-lfs \
	python3 file binutils patch xdg-user-dirs procps util-linux libfuse-dev libudev-dev libc6-dev-i386 gcc-multilib \
	libcairo2-dev libgl1-mesa-dev libglu1-mesa-dev libegl1-mesa-dev libtiff5-dev libfreetype6-dev libharfbuzz-dev libelf-dev libxml2-dev \
	libfontconfig1-dev libbsd-dev libxrandr-dev libxcursor-dev libgif-dev libavutil-dev libpulse-dev libavformat-dev \
	libavcodec-dev libswresample-dev libdbus-1-dev libxkbfile-dev libssl-dev libvulkan-dev libcap-dev libcap2-bin libxkbcommon-dev \
	libasound2-dev pulseaudio pulseaudio-utils xvfb xauth xdotool x11-utils fonts-dejavu-core mesa-utils libgl1-mesa-dri
for tool in clang clang++ llvm-config dsymutil; do
	update-alternatives --install "/usr/bin/$tool" "$tool" "/usr/bin/$tool-14" 100
done
