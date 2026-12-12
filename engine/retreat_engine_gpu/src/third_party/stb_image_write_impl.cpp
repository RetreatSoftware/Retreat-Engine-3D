// The one translation unit holding stb_image_write's code (PNG encoding of snapshots). Its warnings are not
// ours, so CMake builds it with warnings off and the folder's .clang-tidy turns the checks off.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
