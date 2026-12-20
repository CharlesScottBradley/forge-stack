# Airgapped Linux runtime & build image for forge-stack (PrintGuard v3 + ForgeECS)
# Copyright (c) 2026 Charles Scott Bradley (MITNC-1.0 / LicenseRef-MITNC-1.0)

FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    ninja-build \
    pkg-config \
    libocct-foundation-dev \
    libocct-modeling-data-dev \
    libocct-modeling-algorithms-dev \
    libocct-ocaf-dev \
    libocct-data-exchange-dev \
    libfontconfig-dev \
    libtbb-dev \
    libz3-dev \
    libsqlite3-dev \
    nlohmann-json3-dev \
    libsdl2-dev \
    tesseract-ocr \
    tesseract-ocr-eng \
    fonts-liberation \
    fonts-dejavu-core \
    python3 \
    python3-venv \
    python3-pip \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /opt/forge-stack
COPY CMakeLists.txt pyproject.toml LICENSE README.md ./
COPY fir ./fir
COPY printguard ./printguard
COPY forge_ecs ./forge_ecs
COPY scripts ./scripts
COPY data/locked ./data/locked
COPY data/examples ./data/examples

RUN cmake -S . -B build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DFORGE_STRICT_WARNINGS=ON \
    && cmake --build build -j

RUN python3 -m venv /opt/forge-stack/.venv \
    && /opt/forge-stack/.venv/bin/pip install --no-cache-dir \
        pymupdf opencv-python-headless pillow scipy numpy pytest

FROM ubuntu:24.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive \
    HF_HUB_OFFLINE=1 \
    TRANSFORMERS_OFFLINE=1 \
    PATH="/opt/forge-stack/build:/opt/forge-stack/.venv/bin:${PATH}"

RUN apt-get update && apt-get install -y --no-install-recommends \
    libocct-foundation-7.6t64 \
    libocct-modeling-data-7.6t64 \
    libocct-modeling-algorithms-7.6t64 \
    libocct-ocaf-7.6t64 \
    libocct-data-exchange-7.6t64 \
    libz3-4 \
    libsqlite3-0 \
    libsdl2-2.0-0 \
    tesseract-ocr \
    tesseract-ocr-eng \
    fonts-liberation \
    fonts-dejavu-core \
    python3 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /opt/forge-stack
COPY --from=builder /opt/forge-stack /opt/forge-stack

ENTRYPOINT ["printguard_cli"]
CMD ["--help"]
