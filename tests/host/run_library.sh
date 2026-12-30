#!/usr/bin/env bash
# Compila y ejecuta en el PC la prueba del índice y del orden de la biblioteca local.
# Con "tags archivo..." imprime las etiquetas que lee la consola de cada archivo.
set -e
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$(mktemp -d)"
# Algunos sistemas no traen libasan: ahí se prueba sin revisar los accesos a memoria
SAN="-fsanitize=address,undefined"
echo 'int main(void){return 0;}' > "$OUT/x.c"
gcc $SAN "$OUT/x.c" -o "$OUT/x" 2>/dev/null || { SAN=""; echo "aviso: sin libasan" >&2; }
trap 'rm -rf "$OUT"' EXIT
gcc -O1 -g -Wall -Wextra $SAN -I"$ROOT/source" "$ROOT/tests/host/test_library.c" \
    "$ROOT/source/localdb.c" "$ROOT/source/tags.c" -o "$OUT/t"
if [ "$1" = tags ]; then "$OUT/t" "$@"; else ASAN_OPTIONS=detect_leaks=0 "$OUT/t" "$OUT"; fi
