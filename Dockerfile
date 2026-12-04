# Development environment, used by compose.yaml and the dev container

FROM fedora:45

ENV TZ=Europe/Berlin

RUN dnf upgrade -y --refresh \
    && dnf install -y --setopt=install_weak_deps=False \
    # Compilers and sanitizers
    gcc-c++ \
    libasan \
    libtsan \
    libubsan \
    clang \
    clang-tools-extra \
    compiler-rt \
    llvm \
    # Build tools
    cmake \
    make \
    ninja-build \
    pkgconf-pkg-config \
    git \
    # Libraries
    liburing-devel \
    openssl-devel \
    # Debugging
    gdb \
    valgrind \
    # Shell and editors
    curl \
    nano \
    procps-ng \
    tzdata \
    vim \
    wget \
    zsh \
    && dnf clean all

RUN useradd --create-home --shell /bin/zsh dev
USER dev
WORKDIR /home/dev
ADD --chown=dev:dev https://grml.org/console/zshrc .zshrc
