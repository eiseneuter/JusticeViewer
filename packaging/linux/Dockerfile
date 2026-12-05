# Bau-Umgebung für das Linux-AppImage von JusticeViewer.
# Ubuntu 20.04, damit das Programm gegen eine alte glibc (2.31) gebunden wird
# und auf allen neueren Distributionen läuft.

# --- Stufe 1: offizielles Qt holen (aqtinstall braucht ein neueres Python als 20.04 hat)
FROM python:3.12-slim AS qt
# 6.9.x ist die letzte Qt-Reihe, deren Linux-Pakete noch mit glibc 2.28 auskommen
# (ab 6.10 auf RHEL 9 gebaut, braucht glibc 2.34).
ARG QT_VERSION=6.9.3
RUN pip install --no-cache-dir aqtinstall==3.3.0 \
 && aqt install-qt linux desktop ${QT_VERSION} linux_gcc_64 \
        -m qtpdf qtimageformats --archives qtbase qtwayland qtsvg icu -O /opt/qt \
 && test -f /opt/qt/${QT_VERSION}/gcc_64/lib/libQt6Pdf.so.6 \
 && mv /opt/qt/${QT_VERSION}/gcc_64 /opt/qt/current \
 && rm -rf /opt/qt/current/doc /opt/qt/current/examples

# --- Stufe 2: Compiler, Bibliotheken, OpenSSL 3, Tesseract, linuxdeploy
FROM ubuntu:20.04
ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential ninja-build pkg-config perl curl ca-certificates file \
        python3-pip python3-pil \
        zlib1g-dev libjpeg-dev \
        libgl1-mesa-dev libegl1-mesa-dev libopengl0 libfontconfig1-dev libfreetype6-dev \
        libglib2.0-0 libdbus-1-3 libcups2-dev \
        libx11-xcb1 libxcb1 libxcb-cursor0 libxcb-glx0 libxcb-icccm4 libxcb-image0 \
        libxcb-keysyms1 libxcb-randr0 libxcb-render0 libxcb-render-util0 libxcb-shape0 \
        libxcb-shm0 libxcb-sync1 libxcb-xfixes0 libxcb-xinerama0 libxcb-xkb1 libxcb-util1 \
        libxkbcommon0 libxkbcommon-x11-0 libxkbcommon-dev \
        libwayland-client0 libwayland-cursor0 libwayland-egl1 \
        tesseract-ocr tesseract-ocr-deu tesseract-ocr-ita tesseract-ocr-ron \
        tesseract-ocr-eng tesseract-ocr-fra tesseract-ocr-spa tesseract-ocr-ell \
        tesseract-ocr-ukr tesseract-ocr-rus tesseract-ocr-chi-sim tesseract-ocr-nld \
        tesseract-ocr-pol tesseract-ocr-tur tesseract-ocr-hun tesseract-ocr-ces \
        tesseract-ocr-por \
 && rm -rf /var/lib/apt/lists/*

# CMake aus pip – das von Ubuntu 20.04 (3.16) ist zu alt, verlangt wird 3.21.
RUN pip3 install --no-cache-dir "cmake>=3.28,<4"

# OpenSSL 3 aus dem Quelltext: Qts TLS-Unterbau (libqopensslbackend.so) verlangt
# libssl.so.3, Ubuntu 20.04 hat nur 1.1. Die beiden .so wandern ins AppImage.
ARG OPENSSL_VERSION=3.5.10
RUN cd /tmp \
 && curl -fsSLO https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VERSION}/openssl-${OPENSSL_VERSION}.tar.gz \
 && curl -fsSLO https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VERSION}/openssl-${OPENSSL_VERSION}.tar.gz.sha256 \
 && echo "$(cut -d' ' -f1 openssl-${OPENSSL_VERSION}.tar.gz.sha256)  openssl-${OPENSSL_VERSION}.tar.gz" | sha256sum -c - \
 && tar xf openssl-${OPENSSL_VERSION}.tar.gz && cd openssl-${OPENSSL_VERSION} \
 && ./Configure linux-x86_64 shared no-tests no-docs --prefix=/opt/openssl --libdir=lib \
        --openssldir=/etc/ssl \
 && make -j"$(nproc)" && make install_sw \
 && cd /tmp && rm -rf openssl-*

# linuxdeploy sammelt die abhängigen Bibliotheken ein und schnürt das AppImage.
# Im Container gibt es kein FUSE, deshalb wird es ausgepackt.
ARG LINUXDEPLOY_VERSION=1-alpha-20251107-1
RUN cd /opt \
 && curl -fsSLo ld.AppImage https://github.com/linuxdeploy/linuxdeploy/releases/download/${LINUXDEPLOY_VERSION}/linuxdeploy-x86_64.AppImage \
 && chmod +x ld.AppImage && ./ld.AppImage --appimage-extract >/dev/null \
 && mv squashfs-root linuxdeploy && rm ld.AppImage \
 && ln -s /opt/linuxdeploy/AppRun /usr/local/bin/linuxdeploy \
 && printf '#!/bin/sh\nexec /opt/linuxdeploy/plugins/linuxdeploy-plugin-appimage/appimagetool-prefix/AppRun "$@"\n' \
        > /usr/local/bin/appimagetool && chmod +x /usr/local/bin/appimagetool

# Startteil des AppImage: uruntime statt des üblichen type2-Startteils. Es hängt das Abbild
# über FUSE ein, wenn das geht; fehlt FUSE (fusermount) auf dem Zielrechner, weicht es von
# selbst aus (Namensräume bzw. Auspacken in einen Zwischenordner) – niemand muss
# --appimage-extract-and-run kennen. URUNTIME_EXTRACT=2: Auspacken als Ausweg ohne Größengrenze.
# Fest hinterlegt und geprüft, damit beim Schnüren nichts Ungeprüftes aus dem Netz kommt.
ARG URUNTIME_VERSION=v0.8.5
ARG URUNTIME_SHA256=95fcae18298788ee08e8fc29c4e33ac85dcd2b01fb631dda33d60b8ab8e5b4a5
RUN curl -fsSLo /opt/appimage-runtime-x86_64 \
        https://github.com/VHSgunzo/uruntime/releases/download/${URUNTIME_VERSION}/uruntime-appimage-squashfs-lite-x86_64 \
 && echo "${URUNTIME_SHA256}  /opt/appimage-runtime-x86_64" | sha256sum -c - \
 && sed -i 's|URUNTIME_EXTRACT=[0-9]|URUNTIME_EXTRACT=2|' /opt/appimage-runtime-x86_64

COPY --from=qt /opt/qt/current /opt/qt
ENV QT_DIR=/opt/qt OPENSSL_DIR=/opt/openssl
