find_program(GLSLC_EXECUTABLE glslc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)

# compile_shaders(<target> <shader-source-files...>)
# Compiles each GLSL source in shaders/ to SPIR-V (same name + .spv) next to
# it, and makes <target> depend on the compiled outputs so shader edits
# trigger recompilation as part of the normal build.
function(compile_shaders TARGET_NAME)
    set(SHADER_OUTPUTS)
    foreach(SHADER_SOURCE ${ARGN})
        set(SHADER_INPUT "${CMAKE_SOURCE_DIR}/shaders/${SHADER_SOURCE}")
        set(SHADER_OUTPUT "${CMAKE_SOURCE_DIR}/shaders/${SHADER_SOURCE}.spv")
        set(SHADER_OPTIONS --target-env=vulkan1.3)
        if(SHADER_SOURCE STREQUAL "foliage_depth.frag" OR SHADER_SOURCE STREQUAL "leaf_cutout.frag" OR SHADER_SOURCE STREQUAL "particle.frag")
            # Use core OpKill for discard. SPIR-V 1.6 emits demotion, whose
            # optional Vulkan feature is not required by our renderer.
            list(APPEND SHADER_OPTIONS --target-spv=spv1.5)
        endif()
        add_custom_command(
            OUTPUT ${SHADER_OUTPUT}
            COMMAND ${GLSLC_EXECUTABLE} ${SHADER_OPTIONS} ${SHADER_INPUT} -o ${SHADER_OUTPUT}
            DEPENDS ${SHADER_INPUT}
                "${CMAKE_SOURCE_DIR}/shaders/frame.glsl"
                "${CMAKE_SOURCE_DIR}/shaders/ground_cover.glsl"
                "${CMAKE_SOURCE_DIR}/shaders/leaf_shape.glsl"
                "${CMAKE_SOURCE_DIR}/shaders/tree_wind.glsl"
                "${CMAKE_SOURCE_DIR}/shaders/tree_shadow_filter.glsl"
            COMMENT "Compiling shader ${SHADER_SOURCE}"
            VERBATIM
        )
        list(APPEND SHADER_OUTPUTS ${SHADER_OUTPUT})
        if(SHADER_SOURCE STREQUAL "basic.frag")
            # The lighting shader again with bounced light compiled in, and once more
            # with its second bounce (see basic.frag's kGlobalIllumination for why
            # these must be separate modules rather than a specialization constant).
            # Pipeline loads them for its bounced-light variants.
            foreach(VARIANT gi gi_full)
                set(GI_OUTPUT "${CMAKE_SOURCE_DIR}/shaders/basic_${VARIANT}.frag.spv")
                set(GI_DEFINES -DGLOBAL_ILLUMINATION)
                if(VARIANT STREQUAL "gi_full")
                    list(APPEND GI_DEFINES -DSECOND_BOUNCE)
                endif()
                add_custom_command(
                    OUTPUT ${GI_OUTPUT}
                    COMMAND ${GLSLC_EXECUTABLE} ${SHADER_OPTIONS} ${GI_DEFINES} ${SHADER_INPUT} -o ${GI_OUTPUT}
                    DEPENDS ${SHADER_INPUT}
                        "${CMAKE_SOURCE_DIR}/shaders/frame.glsl"
                        "${CMAKE_SOURCE_DIR}/shaders/ground_cover.glsl"
                        "${CMAKE_SOURCE_DIR}/shaders/leaf_shape.glsl"
                        "${CMAKE_SOURCE_DIR}/shaders/tree_wind.glsl"
                        "${CMAKE_SOURCE_DIR}/shaders/tree_shadow_filter.glsl"
                    COMMENT "Compiling shader ${SHADER_SOURCE} (${VARIANT})"
                    VERBATIM
                )
                list(APPEND SHADER_OUTPUTS ${GI_OUTPUT})
            endforeach()
        endif()
    endforeach()

    add_custom_target(${TARGET_NAME}_shaders DEPENDS ${SHADER_OUTPUTS})
    add_dependencies(${TARGET_NAME} ${TARGET_NAME}_shaders)
endfunction()
