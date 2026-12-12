// The one translation unit holding miniaudio's code. Its warnings are not ours, so CMake builds it with warnings off
// and the folder's .clang-tidy turns the checks off.
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
