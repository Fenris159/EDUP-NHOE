# Debian 11 matches the glibc baseline of Steam Linux Runtime 3.0 (sniper).
FROM debian:bullseye-slim@sha256:e5b6442dd2e9684cf5e87d8338b5968f3b348636fc0be6d7850a381e3731a2bd
RUN sed -i 's|deb.debian.org/debian-security|archive.debian.org/debian-security|' /etc/apt/sources.list \
    && apt-get -o Acquire::Check-Valid-Until=false -o Acquire::Retries=5 update \
    && apt-get -o Acquire::Retries=5 install -y --no-install-recommends \
    cmake g++ git libpulse-dev libsdl2-dev libglib2.0-dev ninja-build pkg-config python3 \
    && rm -rf /var/lib/apt/lists/*
