# Scans repository source files for forbidden cross-layer includes.
#
# Usage:
#   cmake -DMRE_SOURCE_DIR=<repository root> -P Tools/CheckLayerBoundaries.cmake
#
# The rules mirror the target layering described in ECS/readme.md. CMakeLists.txt also performs a
# configure-time link-boundary check (editor/runtime/tools never link mukki_game_* targets).

if(NOT DEFINED MRE_SOURCE_DIR)
    message(FATAL_ERROR "MRE_SOURCE_DIR is required")
endif()
get_filename_component(MRE_SOURCE_DIR "${MRE_SOURCE_DIR}" ABSOLUTE)

set(mre_violations "")

function(mre_scan_layer layer)
    set(patterns ${ARGN})
    set(files "")
    foreach(extension IN ITEMS h hpp inl cpp cc cxx)
        file(GLOB_RECURSE matches
            LIST_DIRECTORIES false
            "${MRE_SOURCE_DIR}/${layer}/*.${extension}")
        list(APPEND files ${matches})
    endforeach()
    list(REMOVE_DUPLICATES files)

    foreach(file IN LISTS files)
        file(STRINGS "${file}" include_lines REGEX "^[ \t]*#[ \t]*include")
        foreach(line IN LISTS include_lines)
            if(NOT line MATCHES "#[ \t]*include[ \t]*[<\"]([^>\"]+)[>\"]")
                continue()
            endif()

            set(include_path "${CMAKE_MATCH_1}")
            string(REPLACE "\\" "/" include_path "${include_path}")
            string(TOLOWER "${include_path}" include_lower)

            foreach(pattern IN LISTS patterns)
                if(include_lower MATCHES "${pattern}")
                    file(RELATIVE_PATH relative "${MRE_SOURCE_DIR}" "${file}")
                    string(REPLACE "\\" "/" relative "${relative}")
                    list(APPEND mre_violations
                        "${layer}: ${relative} includes '${include_path}' (rule: ${pattern})")
                endif()
            endforeach()
        endforeach()
    endforeach()

    set(mre_violations "${mre_violations}" PARENT_SCOPE)
endfunction()

# ECS core is engine-independent: no application, renderer, editor, game or runtime includes, and
# no graphics/UI backend headers.
mre_scan_layer("ECS"
    "(^|/)application/"
    "(^|/)renderer/"
    "(^|/)editor/"
    "(^|/)games/"
    "(^|/)runtime/"
    "(^|/)(vulkan|vk_mem_alloc|imgui|glfw|slang)"
)

# Engine libraries and tools must not depend on games, the editor or the runtime host layer.
foreach(layer IN ITEMS Animation Audio Application Assets Core Physics PCG Renderer Scene Terrain Utilities Tools)
    mre_scan_layer("${layer}"
        "(^|/)games/"
        "(^|/)editor/"
        "(^|/)runtime/"
    )
endforeach()

# Game modules use the public game API only: no application, renderer, editor, runtime host or
# tools includes, and no graphics/UI backend headers.
mre_scan_layer("Games"
    "(^|/)application/"
    "(^|/)renderer/"
    "(^|/)editor/"
    "(^|/)runtime/"
    "(^|/)tools/"
    "(^|/)(vulkan|vk_mem_alloc|imgui|glfw|slang)"
)

# Runtime must not include editor or game code; game modules are loaded dynamically.
mre_scan_layer("Runtime"
    "(^|/)editor/"
    "(^|/)games/"
)

# Editor loads game modules dynamically and must not include game headers.
mre_scan_layer("Editor"
    "(^|/)games/"
)

# Transitional sandbox/editor shell (Sandbox/main.cpp) loads game modules dynamically only.
mre_scan_layer("Sandbox"
    "(^|/)games/"
)

if(mre_violations)
    list(LENGTH mre_violations violation_count)
    list(JOIN mre_violations "\n  " violation_report)
    message(FATAL_ERROR
        "Found ${violation_count} layer include boundary violation(s):\n  ${violation_report}")
endif()

message(STATUS "Layer include boundaries OK")
