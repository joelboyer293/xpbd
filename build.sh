CFLAGS="-std=c11 -pedantic -Wall -Wextra -Wconversion -Wdouble-promotion -O0 -g3"
LIBS="-lraylib -lm -isystem third_party/"
gcc src/app/main.c $CFLAGS $LIBS -o xpbd