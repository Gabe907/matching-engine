FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y \
    build-essential \
    cmake \
    gdb \
    netcat-openbsd \
    linux-tools-common \
    linux-tools-generic \
    git \
    perl \
    python3 \
    && rm -rf /var/lib/apt/lists/* \
    && ln -sf $(find /usr/lib/linux-tools* -name perf | head -n 1) /usr/local/bin/perf \
    && git clone --depth 1 https://github.com/brendangregg/FlameGraph.git /opt/FlameGraph

WORKDIR /app