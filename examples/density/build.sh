#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build/density-web
emcc -std=c99 -O3 -Iinclude -Isrc -flto src/geometry.c examples/density/arch.c \
  -sEXPORTED_FUNCTIONS=_generate,_records -sSTANDALONE_WASM=1 --no-entry -o build/density-web/arch.wasm
node -e 'const fs=require("fs");fs.writeFileSync("build/density-web/arch.html",fs.readFileSync("examples/density/arch.html","utf8").replace("</html>","<!--\n"+fs.readFileSync("LICENSE","utf8")+"\n-->\n</html>").replace("WASM_BASE64",fs.readFileSync("build/density-web/arch.wasm").toString("base64")))'
