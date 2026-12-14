# retreat_embed_shaders(<target> NAMESPACE <ns> HEADER <file name> SHADERS <file.wgsl>...)
# Generates `${CMAKE_CURRENT_BINARY_DIR}/generated/<header>` with one `<name>_shader()` per WGSL file (tools/
# gen_shaders.mjs; Tint is a host tool from vcpkg's `dawn[tint-tools]`) and adds that folder to the target's
# private includes. Run at configure time so the header exists for clang-tidy on a checkout that was configured but
# never built; CMake reconfigures when a shader or the generator changes.
include_guard(GLOBAL)

set(RETREAT_SHADER_TOOLS "${CMAKE_CURRENT_LIST_DIR}/../tools" CACHE INTERNAL "Folder of the shader build scripts")

function(retreat_embed_shaders target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "NAMESPACE;HEADER" "SHADERS")
    find_program(RETREAT_TINT tint HINTS "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/dawn"
                 NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    find_program(RETREAT_NODE node NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    set(generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    # An entry is `file.wgsl`, or `name=first.wgsl+second.wgsl`: one shader `name` made of those files in order.
    set(inputs "")
    set(shaders "")
    foreach(shader ${ARG_SHADERS})
        set(prefix "")
        if(shader MATCHES "^([a-z_]+=)(.*)$")
            set(prefix "${CMAKE_MATCH_1}")
            set(shader "${CMAKE_MATCH_2}")
        endif()
        string(REPLACE "+" ";" parts "${shader}")
        set(files "")
        foreach(part ${parts})
            cmake_path(ABSOLUTE_PATH part BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
            list(APPEND files "${part}")
        endforeach()
        set(parts ${files})
        list(APPEND inputs ${parts})
        list(JOIN parts "+" joined)
        list(APPEND shaders "${prefix}${joined}")
    endforeach()
    list(REMOVE_DUPLICATES inputs)
    execute_process(
        COMMAND "${RETREAT_NODE}" "${RETREAT_SHADER_TOOLS}/gen_shaders.mjs" --tint "${RETREAT_TINT}"
                --namespace "${ARG_NAMESPACE}" --out "${generated_dir}/${ARG_HEADER}" ${shaders}
        COMMAND_ERROR_IS_FATAL ANY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${inputs}
                 "${RETREAT_SHADER_TOOLS}/gen_shaders.mjs" "${RETREAT_SHADER_TOOLS}/glsl_bindings.mjs" "${RETREAT_TINT}")
    target_include_directories(${target} PRIVATE "${generated_dir}")
endfunction()
