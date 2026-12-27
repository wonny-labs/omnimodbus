# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# All tools for the tests on Linux and on Zephyr, on x86-64 and 64-bit Arm. Build it in the folder of the
# repository; doc/build.md has the commands.
#
# Zephyr is installed as its Getting Started Guide says, but with the Arm toolchain only and without the
# packages that this library does not need. The CI image of the Zephyr project has the toolchains of all
# architectures and is several times as large. The version of Zephyr is in .github/zephyr-west.yml, and
# Zephyr names the version of its SDK. Not pinned: the packages of Debian, and those of Python that
# Zephyr asks for.
FROM debian:13-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979

# libmodbus is for the interop tests only, like pymodbus below.
RUN apt-get update \
	&& apt-get install -y --no-install-recommends \
		build-essential ca-certificates ccache cmake curl device-tree-compiler file git gperf less \
		libmagic1 libmodbus-dev ninja-build pkg-config python3-dev python3-venv wget xz-utils \
	&& rm -rf /var/lib/apt/lists/*

ENV PATH=/opt/venv/bin:$PATH
COPY tests/interop/pymodbus-requirements.txt /opt/
RUN python3 -m venv /opt/venv \
	&& pip install --no-cache-dir west==1.5.0 \
	&& pip install --no-cache-dir --require-hashes --only-binary :all: \
		-r /opt/pymodbus-requirements.txt

# Zephyr belongs to root, and git refuses a repository of another user unless it is listed.
WORKDIR /opt/zephyrproject
COPY .github/zephyr-west.yml manifest/west.yml
RUN west init -l manifest \
	&& west update -o=--depth=1 -n \
	&& pip install --no-cache-dir -r zephyr/scripts/requirements-base.txt \
	&& git config --system --add safe.directory '/opt/zephyrproject/*'
ENV ZEPHYR_BASE=/opt/zephyrproject/zephyr

# The host tools of the SDK have QEMU.
ENV ZEPHYR_SDK_INSTALL_DIR=/opt/zephyr-sdk
RUN version=$(cat zephyr/SDK_VERSION) \
	&& release=https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v$version \
	&& bundle=zephyr-sdk-${version}_linux-$(uname -m)_minimal.tar.xz \
	&& mkdir "$ZEPHYR_SDK_INSTALL_DIR" \
	&& cd /tmp \
	&& wget -q "$release/$bundle" "$release/sha256.sum" \
	&& sha256sum --check --ignore-missing sha256.sum \
	&& tar -xf "$bundle" -C "$ZEPHYR_SDK_INSTALL_DIR" --strip-components=1 \
	&& "$ZEPHYR_SDK_INSTALL_DIR/setup.sh" -h -t arm-zephyr-eabi \
	&& rm -f "$bundle" sha256.sum "$ZEPHYR_SDK_INSTALL_DIR"/hosttools/*.sh

# Zephyr and ccache keep files here between builds. Any user can write, because on Linux the container
# runs with the user number of the person who starts it. Zephyr needs the folder to exist.
ENV XDG_CACHE_HOME=/var/cache/dev
RUN mkdir -m 1777 "$XDG_CACHE_HOME"

RUN useradd --create-home --shell /bin/bash dev

# SEGGER J-Link software, for flashing and debugging real boards through a J-Link probe (doc/build.md).
# The package comes from the first of: a file in .devcontainer/jlink/packages/; OMB_JLINK_URL, a copy
# that an organisation hosts, checked against OMB_JLINK_DEB_SHA256; the version below from SEGGER.
# OMB_JLINK=auto installs it, and the download accepts SEGGER's terms of use. CI passes
# --build-arg OMB_JLINK=0, so it never downloads from SEGGER. Change the two SEGGER values together.
ARG OMB_JLINK=auto
ARG OMB_JLINK_DEB=
ARG OMB_JLINK_DEB_SHA256=
ARG OMB_JLINK_URL=
ARG OMB_JLINK_SEGGER_VERSION=V996a
ARG OMB_JLINK_SEGGER_SHA256=e23591160efa39e0f9e184031195a594d962853a801a1261b168a02644ab2a0a
COPY .devcontainer/jlink/ /tmp/omb-jlink/
RUN if [ "$OMB_JLINK" != 0 ]; then \
        sh /tmp/omb-jlink/install-jlink.sh /tmp/omb-jlink/packages \
        && /opt/venv/bin/pip install --no-cache-dir pylink-square \
        && rm -rf /var/lib/apt/lists/*; \
    fi \
    && rm -rf /tmp/omb-jlink
USER dev
WORKDIR /home/dev
CMD ["bash"]
