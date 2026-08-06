# syntax=docker/dockerfile:1.7

ARG UBUNTU_IMAGE=ubuntu:24.04

FROM rust:1.88.0-bookworm AS rust-build
ARG TARGETARCH
WORKDIR /build/rust
COPY rust/Cargo.toml rust/Cargo.lock ./
COPY rust/src ./src
RUN --mount=type=cache,id=cargo-registry,target=/usr/local/cargo/registry \
    --mount=type=cache,id=rust-target-${TARGETARCH},target=/build/rust/target \
    cargo build --locked --release \
    && cp target/release/ydb-sdk-compare-rust /tmp/rust-benchmark

FROM ${UBUNTU_IMAGE} AS cpp-build
ARG TARGETARCH
RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install --yes --no-install-recommends \
        build-essential \
        ca-certificates \
        cmake \
        git \
        libbrotli-dev \
        libbz2-dev \
        libc-ares-dev \
        libdouble-conversion-dev \
        libgrpc++-dev \
        libidn-dev \
        liblz4-dev \
        libprotobuf-dev \
        libre2-dev \
        libsnappy-dev \
        libssl-dev \
        libxxhash-dev \
        libzstd-dev \
        ninja-build \
        pkg-config \
        protobuf-compiler \
        protobuf-compiler-grpc \
        python3 \
        python3-six \
        ragel \
        rapidjson-dev \
        yasm \
        zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*
ENV SDK_COMPARE_PYTHON_EXECUTABLE=/usr/bin/python3
WORKDIR /build/cpp
COPY cpp ./
RUN --mount=type=cache,id=cpp-build-${TARGETARCH},target=/build/cpp/build \
    cmake --preset native \
    && cmake --build --preset native \
    && cp build/native/ydb-sdk-compare /tmp/cpp-benchmark

FROM ${UBUNTU_IMAGE} AS typst
ARG TARGETARCH
RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install --yes --no-install-recommends ca-certificates curl xz-utils \
    && rm -rf /var/lib/apt/lists/* \
    && case "$TARGETARCH" in \
        amd64) archive=x86_64-unknown-linux-musl; checksum=a6d077d0a95eed5a2eba715b2dae06be954f624ccbf85758a03f389ded33118c ;; \
        arm64) archive=aarch64-unknown-linux-musl; checksum=5aa8d74a3d906e60ea12a66ac2f37f8eef1b14cbad7182a745e393a10c23dcee ;; \
        *) echo "unsupported architecture: $TARGETARCH" >&2; exit 1 ;; \
    esac \
    && curl --fail --location --retry 3 \
        --output /tmp/typst.tar.xz \
        "https://github.com/typst/typst/releases/download/v0.15.1/typst-${archive}.tar.xz" \
    && echo "${checksum}  /tmp/typst.tar.xz" | sha256sum --check \
    && tar --extract --file /tmp/typst.tar.xz --xz --strip-components=1 --directory /usr/local/bin \
        "typst-${archive}/typst"

FROM ${UBUNTU_IMAGE} AS runtime-base
RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install --yes --no-install-recommends \
        bash \
        ca-certificates \
        python3 \
    && rm -rf /var/lib/apt/lists/*
COPY scripts/container-entrypoint /usr/local/bin/benchmark
ENV HOME=/tmp
WORKDIR /workspace
ENTRYPOINT ["benchmark"]

FROM runtime-base AS cpp-runtime
RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install --yes --no-install-recommends \
        libbrotli1 \
        libbz2-1.0 \
        libcares2 \
        libdouble-conversion3 \
        libgrpc++1.51t64 \
        libidn12 \
        liblz4-1 \
        libprotobuf32t64 \
        libre2-10 \
        libsnappy1v5 \
        libssl3t64 \
        libzstd1 \
        zlib1g \
    && rm -rf /var/lib/apt/lists/*

FROM runtime-base AS rust
COPY --from=rust-build /tmp/rust-benchmark /opt/benchmarks/rust

FROM cpp-runtime AS cpp
COPY --from=cpp-build /tmp/cpp-benchmark /opt/benchmarks/cpp

FROM runtime-base AS tools
COPY --from=typst /usr/local/bin/typst /usr/local/bin/typst

FROM cpp-runtime AS runner
COPY --from=rust-build /tmp/rust-benchmark /opt/benchmarks/rust
COPY --from=cpp-build /tmp/cpp-benchmark /opt/benchmarks/cpp
COPY --from=typst /usr/local/bin/typst /usr/local/bin/typst
ENV BENCHMARK_RUST_BINARY=/opt/benchmarks/rust
ENV BENCHMARK_CPP_BINARY=/opt/benchmarks/cpp
