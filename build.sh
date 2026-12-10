set -e

CFLAGS="-std=c11 -pedantic -Wall -Wextra -Wconversion -Wdouble-promotion -O0 -g3"
LIBS="-lSDL3 -lvulkan -lm -Isrc -isystem third_party/"

SLANGFLAGS="-target spirv -profile spirv_1_6 -fvk-use-scalar-layout -matrix-layout-row-major -O2 -g"
mkdir -p build/shaders
for shader in src/shaders/*.slang; do
    name=$(basename "$shader" .slang)
    slangc "$shader" $SLANGFLAGS -o "build/shaders/$name.spv"
done

mkdir -p build/
gcc src/app/app.c $CFLAGS $LIBS -o build/xpbd
