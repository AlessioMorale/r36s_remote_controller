# Build environment for image/noble/build.sh: Ubuntu 24.04 (noble) arm64, the same glibc (2.39),
# GStreamer (1.24) and Qt (6.4) as the handheld, with Rust and cargo-c.
#
# build.sh builds it as rc-noble-builder and Docker's layer cache keeps it, so the packages are
# installed once; editing this file rebuilds from the changed line. To pick up newer noble
# packages or Rust: RC_BUILDER_REBUILD=1 image/noble/build.sh
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq \
 && apt-get install -y -qq --no-install-recommends \
      build-essential cmake ninja-build pkg-config curl git ca-certificates \
      libssl-dev libglib2.0-dev libnice-dev \
      libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libgstreamer-plugins-bad1.0-dev \
      qt6-base-dev qt6-declarative-dev qt6-declarative-dev-tools qt6-multimedia-dev \
      qt6-webengine-dev libqt6opengl6-dev \
 && rm -rf /var/lib/apt/lists/*

# Rust in the image; build.sh points CARGO_HOME at the cache volume for the registry and git
# checkouts, and finds these binaries on PATH.
ENV RUSTUP_HOME=/usr/local/rustup PATH=/usr/local/cargo/bin:$PATH
RUN curl -sSf https://sh.rustup.rs | CARGO_HOME=/usr/local/cargo sh -s -- -y --profile minimal --no-modify-path \
 && CARGO_HOME=/usr/local/cargo cargo install cargo-c --locked \
 && rm -rf /usr/local/cargo/registry /usr/local/cargo/git
