# ARM smoke-test environment: an amd64 Ubuntu that runs aarch64 programs
# through qemu-user, with the arm64 libraries box64 forwards to (libc, SDL2,
# OpenAL, EGL/GLES2 on Mesa's software rasteriser). It stands in for the
# handheld: box64 (aarch64) runs runeloader (i386) in it.
# Ubuntu 24.04, not 22.04: 22.04's SDL 2.0.20 is built without the "offscreen"
# video driver the headless runs need (24.04 has SDL 2.30). The glibc
# difference does not matter, box64 needs 2.31 at most.
FROM docker.io/library/ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN dpkg --add-architecture arm64 && \
    sed -i 's/^Types: deb$/Types: deb\nArchitectures: amd64/' /etc/apt/sources.list.d/ubuntu.sources && \
    printf '%s\n' \
      'deb [arch=arm64] http://ports.ubuntu.com/ubuntu-ports noble main universe' \
      'deb [arch=arm64] http://ports.ubuntu.com/ubuntu-ports noble-updates main universe' \
      'deb [arch=arm64] http://ports.ubuntu.com/ubuntu-ports noble-security main universe' \
      > /etc/apt/sources.list.d/arm64.list && \
    apt-get update && apt-get install -y --no-install-recommends \
      qemu-user-static binutils file ca-certificates \
      libc6:arm64 libstdc++6:arm64 libsdl2-2.0-0:arm64 libopenal1:arm64 \
      libegl1:arm64 libgles2:arm64 libegl-mesa0:arm64 libgl1-mesa-dri:arm64 && \
    rm -rf /var/lib/apt/lists/*
WORKDIR /work
