// The one translation unit holding the single-header libraries' code. Their warnings are not ours,
// so CMake builds it with warnings off and the folder's .clang-tidy turns the checks off.
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
