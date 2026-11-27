# Cross-compiler for box64 (aarch64 target). Ubuntu 20.04 has glibc 2.31 and
# GCC 9.4, so the binary needs nothing newer than glibc 2.31 and runs on the
# oldest PortMaster firmware as well as on muOS (glibc >= 2.34).
# CMake is not from Ubuntu (3.16 is older than box64's 3.19); build.sh mounts
# a pinned Kitware release into /opt/cmake.
FROM docker.io/library/ubuntu:20.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      gcc-aarch64-linux-gnu g++-aarch64-linux-gnu binutils-aarch64-linux-gnu \
      libc6-dev-arm64-cross make ninja-build python3 git ca-certificates file \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /work
