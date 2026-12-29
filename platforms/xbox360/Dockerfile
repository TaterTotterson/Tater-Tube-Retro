FROM python:3.12-slim-trixie

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential bison ca-certificates cmake curl flex git glslang-tools libgmp-dev \
    libmpc-dev libmpfr-dev ninja-build patch python3-pil texinfo xz-utils \
    && rm -rf /var/lib/apt/lists/*
