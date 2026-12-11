# Local build/run environment for xv6-riscv.
# Ubuntu 24.04 ships QEMU 8.2 (xv6 needs >= 7.2) and a RISC-V cross compiler.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential gcc-riscv64-linux-gnu binutils-riscv64-linux-gnu \
        qemu-system-misc gdb-multiarch python3 bc git ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /xv6
CMD ["bash"]
