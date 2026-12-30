#!/usr/bin/env bash
# Compilación de prueba para la consola del desarrollador: trae la pestaña Dev en
# Configuración, que envía los registros a este PC. No publicar el resultado.
# Uso: build_test_cia.sh NOMBRE IP:PUERTO   (por ejemplo: 1.1.0-t1 192.168.1.5:8001)
set -e
[ $# -eq 2 ] || { sed -n 2,4p "$0"; exit 1; }
cd "$(dirname "${BASH_SOURCE[0]}")/.."
trap './scripts/build.sh clean </dev/null >/dev/null' EXIT
./scripts/build.sh clean </dev/null
./scripts/build.sh "-j4 EXTRA='-DSOUND3DS_DEV=$1 -DSOUND3DS_DEV_HOST=$2'" </dev/null
./scripts/build_cia.sh </dev/null
cp sound3ds.cia "sound3ds-$1.cia"
cp sound3ds.3dsx "sound3ds-$1.3dsx"
ls -la "sound3ds-$1".*
