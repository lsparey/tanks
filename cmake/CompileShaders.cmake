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
            # Second build of the lighting shader with the one-bounce indirect
            # gather compiled in (see basic.frag's kGlobalIllumination for
            # why this must be a separate module rather than a specialization
            # constant). Pipeline loads it for its GI pipeline variants.
            set(GI_OUTPUT "${CMAKE_SOURCE_DIR}/shaders/basic_gi.frag.spv")
            add_custom_command(
                OUTPUT ${GI_OUTPUT}
                COMMAND ${GLSLC_EXECUTABLE} ${SHADER_OPTIONS} -DGLOBAL_ILLUMINATION ${SHADER_INPUT} -o ${GI_OUTPUT}
                DEPENDS ${SHADER_INPUT}
                    "${CMAKE_SOURCE_DIR}/shaders/frame.glsl"
                    "${CMAKE_SOURCE_DIR}/shaders/ground_cover.glsl"
                    "${CMAKE_SOURCE_DIR}/shaders/leaf_shape.glsl"
                    "${CMAKE_SOURCE_DIR}/shaders/tree_wind.glsl"
                    "${CMAKE_SOURCE_DIR}/shaders/tree_shadow_filter.glsl"
                COMMENT "Compiling shader ${SHADER_SOURCE} (GLOBAL_ILLUMINATION)"
                VERBATIM
            )
            list(APPEND SHADER_OUTPUTS ${GI_OUTPUT})
        endif()
    endforeach()

    add_custom_target(${TARGET_NAME}_shaders DEPENDS ${SHADER_OUTPUTS})
    add_dependencies(${TARGET_NAME} ${TARGET_NAME}_shaders)
endfunction()
