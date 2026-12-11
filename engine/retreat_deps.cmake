# The repositories this one builds against, pinned by commit in coresdk.pin (the one place; cpp.mjs reads it too).
# `cpp.mjs` has already checked the pinned CoreSDK out (or RETREAT_CORESDK_DIR, the development override) and
# names its `cpp/` folder in the environment: the vcpkg triplets, overlay ports and chainload toolchain are
# needed before CMake runs, so FetchContent cannot be the only way in. FetchContent is still declared, for
# a repository that fetches this one: the first declaration of a name wins, so the top-level repository's
# declaration is the one used.
include(FetchContent)
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/coresdk.pin" retreat_coresdk_pin_lines)
foreach(line IN LISTS retreat_coresdk_pin_lines)
    if(line MATCHES "^url[ \t]+([^ \t]+)")
        set(retreat_coresdk_url "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^commit[ \t]+([0-9a-f]+)")
        set(retreat_coresdk_commit "${CMAKE_MATCH_1}")
    endif()
endforeach()
if(NOT retreat_coresdk_url OR NOT retreat_coresdk_commit)
    message(FATAL_ERROR "engine/coresdk.pin needs the lines 'url <git url>' and 'commit <sha>'")
endif()
if(DEFINED ENV{RETREAT_CORESDK_CPP})
    # cpp.mjs's checkout: the same files the toolchain was configured from.
    get_filename_component(retreat_coresdk_source "$ENV{RETREAT_CORESDK_CPP}/.." ABSOLUTE)
    set(FETCHCONTENT_SOURCE_DIR_RETREAT_CORESDK "${retreat_coresdk_source}" CACHE PATH "" FORCE)
endif()
FetchContent_Declare(retreat_coresdk
    GIT_REPOSITORY "${retreat_coresdk_url}"
    GIT_TAG "${retreat_coresdk_commit}"
    SOURCE_SUBDIR cpp)
FetchContent_MakeAvailable(retreat_coresdk)
