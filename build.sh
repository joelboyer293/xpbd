set -e

CFLAGS="-std=c11 -pedantic -Wall -Wextra -Wconversion -Wdouble-promotion -O0 -g3"
LIBS="-lraylib -lvulkan -lm -Isrc -isystem third_party/"

SLANGFLAGS="-target spirv -profile spirv_1_6 -fvk-use-scalar-layout -O2 -g"
mkdir -p build/shaders
slangc src/shaders/test.slang $SLANGFLAGS -o build/shaders/test.spv

mkdir -p build/
gcc src/app/app.c $CFLAGS $LIBS -o build/xpbd
