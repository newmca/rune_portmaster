# 32-bit x86 build and test environment for runeloader.
# Debian 12 (glibc 2.36) keeps the loader's glibc symbol versions old; on the
# device box64's box32 mode forwards libc, SDL2, OpenAL, EGL and GL to native
# aarch64 libraries.
FROM docker.io/library/debian:bookworm
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential gdb make pkg-config file python3 binutils ca-certificates \
      libsdl2-dev libopenal-dev libgles-dev libegl-dev libgl-dev \
      libgl1-mesa-dri libegl-mesa0 libgles2 \
      clang lld llvm \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /work
