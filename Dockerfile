# Declared before the first FROM so the second stage's FROM line can use them.
#
# Build either architecture from this single Dockerfile:
#   docker build --build-arg ARCH=aarch64 --tag mediamtx-aarch64 .
#   docker build --build-arg ARCH=armv7hf --tag mediamtx-armv7hf .
ARG ARCH=aarch64
ARG VERSION=12.10.0
ARG UBUNTU_VERSION=24.04
ARG REPO=axisecp
ARG SDK=acap-native-sdk
# Keep in step with app/manifest.json: CI rewrites this via apply-version.sh, but
# a local build uses this value, and an older mediamtx rejects newer config keys.
ARG MEDIAMTX_VERSION=1.23.0
# Upstream MediaMTX release architecture; derived from ARCH when left empty.
ARG MEDIAMTX_ARCH=

# --- Stage 1: download and verify the MediaMTX release binary ---
FROM ubuntu:26.04 AS fetch
ARG ARCH
ARG MEDIAMTX_VERSION
ARG MEDIAMTX_ARCH
RUN apt-get update \
 && apt-get install -y --no-install-recommends curl ca-certificates \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /dl
RUN set -eux; \
    arch="$MEDIAMTX_ARCH"; \
    if [ -z "$arch" ]; then \
        case "$ARCH" in \
            aarch64) arch=linux_arm64 ;; \
            armv7hf) arch=linux_armv7 ;; \
            *) echo "unsupported ARCH '$ARCH' (use aarch64 or armv7hf)" >&2; exit 1 ;; \
        esac; \
    fi; \
    base="https://github.com/bluenviron/mediamtx/releases/download/v$MEDIAMTX_VERSION"; \
    file="mediamtx_v${MEDIAMTX_VERSION}_$arch.tar.gz"; \
    curl -fsSL -o "$file" "$base/$file"; \
    curl -fsSL -o checksums.sha256 "$base/checksums.sha256"; \
    grep -F "$file" checksums.sha256 | sha256sum --check -; \
    tar -xzf "$file" mediamtx; \
    chmod +x mediamtx

# --- Stage 2: the list behind the All settings page, from the sources of the same version.
FROM ubuntu:26.04 AS settings
ARG MEDIAMTX_VERSION
RUN apt-get update \
 && apt-get install -y --no-install-recommends curl ca-certificates python3 python3-yaml \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
RUN curl -fsSL -o ../src.tar.gz "https://github.com/bluenviron/mediamtx/archive/refs/tags/v$MEDIAMTX_VERSION.tar.gz" \
 && tar -xzf ../src.tar.gz --strip-components=1
COPY ci/settings-schema.py /tools/ci/
COPY tests/test_settings_schema.py /tools/tests/
COPY app/mediamtx.defaults.yml /tools/
# Fails when the page could not show a setting of this version.
RUN python3 /tools/tests/test_settings_schema.py \
 && python3 /tools/ci/settings-schema.py /src /tools/mediamtx.defaults.yml /settings.json

# --- Stage 3: build the ACAP application ---
FROM $REPO/$SDK:$VERSION-$ARCH-ubuntu$UBUNTU_VERSION

COPY ./app /opt/app/
COPY --from=fetch /dl/mediamtx /opt/app/lib/mediamtx
COPY --from=settings /settings.json /opt/app/html/settings.json
WORKDIR /opt/app
# Kept outside /opt/app so it never lands in the .eap. strip does not move code,
# so this resolves addresses from a stripped-binary crash via addr2line.
RUN mkdir -p /opt/debug && cp /opt/app/lib/mediamtx /opt/debug/mediamtx.unstripped
# AXIS OS sends no caching rules with the .js and .css files, so after an update a
# browser could go on using those of the version before. The pages therefore ask
# for them with a fingerprint of the page files behind the name.
RUN v=$(find /opt/app/html -type f | LC_ALL=C sort | xargs cat | md5sum | cut -c1-8) && \
    find /opt/app/html -name '*.html' -exec sed -i -E "s/((href|src)=\"[^\":?#]+\.(js|css))\"/\1?v=$v\"/g" {} + && \
    grep -rqF "?v=$v" /opt/app/html

# Upstream ships mediamtx unstripped; stripping saves ~15 MB (25% of the binary).
RUN find . -name .DS_Store -delete && chmod +x /opt/app/lib/mediamtx && . /opt/axis/acapsdk/environment-setup* && \
    "${STRIP:?SDK environment did not set STRIP}" /opt/app/lib/mediamtx && \
    acap-build ./ -a mediamtx.defaults.yml -a config.cgi
