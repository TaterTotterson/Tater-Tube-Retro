FROM debian:trixie-slim

RUN apt-get update && apt-get install -y --no-install-recommends \
    bison build-essential ca-certificates clang cmake curl flex git libclang-rt-dev lld llvm \
    nasm pacman-package-manager patch pkgconf python3 xz-utils zstd \
    && rm -rf /var/lib/apt/lists/*
