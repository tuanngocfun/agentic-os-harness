# Build and test environment for the OSS Scanner (https://red.anthropic.com/oss-scanner).
#
# The tests require exactly these tool versions, so the cross compiler and QEMU
# are built from checksummed release archives. Everything is fetched here; the
# tests then run without a network.
FROM debian:bookworm
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      bison build-essential ca-certificates cppcheck curl flex git jq \
      libglib2.0-dev libgmp-dev libmpc-dev libmpfr-dev libpixman-1-dev \
      nasm perl pkg-config procps python3 ripgrep texinfo xz-utils zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /tmp/toolchain
RUN set -eu; \
    curl -fsSLO --retry 5 --retry-all-errors https://ftp.gnu.org/gnu/binutils/binutils-2.41.tar.xz; \
    echo "ae9a5789e23459e59606e6714723f2d3ffc31c03174191ef0d015bdf06007450  binutils-2.41.tar.xz" | sha256sum -c -; \
    tar -xf binutils-2.41.tar.xz; mkdir b-binutils; cd b-binutils; \
    ../binutils-2.41/configure --target=i686-elf --prefix=/opt/cross \
      --with-sysroot --disable-nls --disable-werror --disable-gdb \
      --disable-gprofng; \
    make -j"$(nproc)"; make install; \
    rm -rf /tmp/toolchain/*
RUN set -eu; export PATH="/opt/cross/bin:$PATH"; \
    curl -fsSLO --retry 5 --retry-all-errors https://ftp.gnu.org/gnu/gcc/gcc-13.2.0/gcc-13.2.0.tar.xz; \
    echo "e275e76442a6067341a27f04c5c6b83d8613144004c0413528863dc6b5c743da  gcc-13.2.0.tar.xz" | sha256sum -c -; \
    tar -xf gcc-13.2.0.tar.xz; mkdir b-gcc; cd b-gcc; \
    ../gcc-13.2.0/configure --target=i686-elf --prefix=/opt/cross \
      --disable-nls --enable-languages=c --without-headers; \
    make -j"$(nproc)" all-gcc all-target-libgcc; \
    make install-gcc install-target-libgcc; \
    rm -rf /tmp/toolchain/*
# ROMS is emptied because modern binutils cannot build the option ROM sources;
# the prebuilt firmware in the archive is what the tests check and use.
RUN set -eu; \
    curl -fsSLO --retry 5 --retry-all-errors https://download.qemu.org/qemu-4.2.1.tar.xz; \
    echo "7e331163b72e7bcf63bd35cb85cba87b48d12fab3f264b94c23f7d3991094207  qemu-4.2.1.tar.xz" | sha256sum -c -; \
    tar -xf qemu-4.2.1.tar.xz; mkdir b-qemu; cd b-qemu; \
    ../qemu-4.2.1/configure --prefix=/opt/qemu --target-list=i386-softmmu \
      --disable-werror --disable-docs --disable-tools --disable-gtk \
      --disable-sdl --disable-vnc --disable-curses --disable-opengl \
      --disable-kvm --disable-xen --disable-libusb --disable-guest-agent \
      --disable-vhost-net --disable-capstone --disable-user \
      --python=/usr/bin/python3; \
    sed -i 's/^ROMS=.*/ROMS=/' config-host.mak; \
    make -j"$(nproc)"; make install; \
    rm -rf /tmp/toolchain/*

ENV TOOLCHAIN_PATH=/opt/cross/bin:/opt/qemu/bin \
    QEMU_BIOS_DIR=/opt/qemu/share/qemu
ENV PATH=/opt/cross/bin:/opt/qemu/bin:$PATH

# scanner contract: the checkout lives inside the image, at /src
COPY . /src
WORKDIR /src
# Building does not test: .github/workflows/test.yml runs every test in this
# image without a network and fails when one does.
RUN make all
