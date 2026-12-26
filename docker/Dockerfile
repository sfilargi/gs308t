FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
      bash bc binutils bison build-essential bzip2 ca-certificates cpio curl \
      device-tree-compiler diffutils file flex gawk git gzip libelf-dev libncurses-dev \
      libssl-dev make patch perl python3 rsync tar unzip wget xz-utils zstd \
      u-boot-tools \
 && rm -rf /var/lib/apt/lists/*
ENV LANG=C.UTF-8 HOME=/tmp
WORKDIR /work
