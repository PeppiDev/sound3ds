#!/usr/bin/env bash
# Compila el módulo de segundo plano (bg/module) y lo deja como data/s3dsbg_cxi.bin, que
# la app embebe y copia a sdmc:/luma/sysmodules/ al activarlo. Después hay que compilar
# la app (scripts/build.sh o build_cia.sh).
set -e
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TOOLS_DIR="${CTR_TOOLS_DIR:-$HOME/.local/share/3ds-tools}"
MAKEROM="${MAKEROM:-$TOOLS_DIR/makerom/makerom}"

echo "==> [Sound3DS BG] Compilando el módulo..."
podman run --rm \
    --security-opt label=disable \
    -v "${PROJECT_DIR}:/workspace:Z" \
    -w /workspace/bg/module \
    docker.io/devkitpro/devkitarm:latest \
    bash -c ". /opt/devkitpro/3dsvars.sh && make $*"
[ "$1" = "clean" ] && { rm -f "$PROJECT_DIR/data/s3dsbg_cxi.bin"; exit 0; }

echo "==> [Sound3DS BG] Empaquetando el .cxi..."
cd "$PROJECT_DIR/bg/module"
"$MAKEROM" -f ncch -rsf s3dsbg.rsf -elf s3dsbg.elf -o "$PROJECT_DIR/data/s3dsbg_cxi.bin"
ls -la "$PROJECT_DIR/data/s3dsbg_cxi.bin"
