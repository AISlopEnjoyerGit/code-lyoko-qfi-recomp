#!/usr/bin/env bash
# setup-ubuntu.sh - what the Linux build needs, on Ubuntu 22.04 (glibc 2.35), as root
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq ca-certificates wget gnupg curl git rsync python3 python3-venv ninja-build pkg-config zip unzip file patchelf squashfs-tools xz-utils \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxfixes-dev libxkbcommon-dev libxtst-dev libwayland-dev wayland-protocols libdecor-0-dev \
  libpulse-dev libpipewire-0.3-dev libasound2-dev libudev-dev libdbus-1-dev libgl-dev libegl-dev libdrm-dev libgbm-dev libusb-1.0-0-dev libibus-1.0-dev \
  libvulkan1 mesa-vulkan-drivers vulkan-tools xvfb x11-utils imagemagick libicu70 >/dev/null
if [ ! -x /usr/bin/clang-20 ]; then
  wget -qO /etc/apt/trusted.gpg.d/apt.llvm.org.asc https://apt.llvm.org/llvm-snapshot.gpg.key
  echo "deb http://apt.llvm.org/jammy/ llvm-toolchain-jammy-20 main" > /etc/apt/sources.list.d/llvm.list
  apt-get update -qq
  apt-get install -y -qq clang-20 lld-20 llvm-20 libclang-rt-20-dev >/dev/null
fi
if [ ! -x /opt/cmake/bin/cmake ]; then
  mkdir -p /opt/cmake
  wget -qO- https://github.com/Kitware/CMake/releases/download/v3.31.6/cmake-3.31.6-linux-x86_64.tar.gz | tar xz -C /opt/cmake --strip-components=1
fi
clang-20 --version | head -1
/opt/cmake/bin/cmake --version | head -1
ninja --version
vulkaninfo --summary 2>/dev/null | grep -i "deviceName\|driverName\|apiVersion" || true
# Dawn's library needs the static libstdc++ of GCC 13; the glibc stays the one of 22.04
if [ ! -d /usr/lib/gcc/x86_64-linux-gnu/13 ]; then
  apt-get install -y -qq software-properties-common >/dev/null
  add-apt-repository -y ppa:ubuntu-toolchain-r/test >/dev/null 2>&1
  apt-get update -qq
  apt-get install -y -qq g++-13 libstdc++-13-dev >/dev/null
fi
ls /usr/lib/gcc/x86_64-linux-gnu/
