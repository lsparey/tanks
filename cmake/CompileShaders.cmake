find_program(GLSLC_EXECUTABLE glslc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)

# compile_shaders(<target> <shader-source-files...>)
# Compiles each GLSL source in shaders/ to SPIR-V (same name + .spv) next to
# it, and makes <target> depend on the compiled outputs so shader edits
# trigger recompilation as part of the normal build.
function(compile_shaders TARGET_NAME)
    set(SHADER_OUTPUTS)
    file(GLOB SHADER_INCLUDES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/shaders/*.glsl")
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
            DEPENDS ${SHADER_INPUT} ${SHADER_INCLUDES}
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
                    DEPENDS ${SHADER_INPUT} ${SHADER_INCLUDES}
                    COMMENT "Compiling shader ${SHADER_SOURCE} (${VARIANT})"
                    VERBATIM
                )
                list(APPEND SHADER_OUTPUTS ${GI_OUTPUT})
            endforeach()
        endif()
    endforeach()

    # AMD's FSR, set up for this game: light rather than colours on a screen, depth that grows with
    # distance, motion at the drawn size, and none of its own sharpening.
    set(FSR "${CMAKE_SOURCE_DIR}/third_party/fsr3")
    file(GLOB_RECURSE FSR_INCLUDES CONFIGURE_DEPENDS "${FSR}/*.h")
    set(FSR_OPTIONS -DFFX_GPU=1 -DFFX_GLSL=1 -DFFX_SPD_NO_WAVE_OPERATIONS=1)
    foreach(OPTION HDR_COLOR_INPUT=1 LOW_RESOLUTION_MOTION_VECTORS=1 JITTERED_MOTION_VECTORS=0 INVERTED_DEPTH=0 APPLY_SHARPENING=0
                   UPSAMPLE_USE_LANCZOS_TYPE=2 REPROJECT_USE_LANCZOS_TYPE=0 UPSAMPLE_SAMPLERS_USE_DATA_HALF=0
                   ACCUMULATE_SAMPLERS_USE_DATA_HALF=0 REPROJECT_SAMPLERS_USE_DATA_HALF=0 POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF=0)
        list(APPEND FSR_OPTIONS -DFFX_FSR3UPSCALER_OPTION_${OPTION})
    endforeach()
    foreach(PASS prepare_inputs luma_pyramid shading_change_pyramid shading_change prepare_reactivity luma_instability accumulate)
        set(FSR_OUTPUT "${CMAKE_SOURCE_DIR}/shaders/fsr_${PASS}.comp.spv")
        set(FSR_INPUT "${FSR}/ffx_fsr3upscaler_${PASS}_pass.glsl")
        add_custom_command(
            OUTPUT ${FSR_OUTPUT}
            COMMAND ${GLSLC_EXECUTABLE} -fshader-stage=compute --target-env=vulkan1.3 -O ${FSR_OPTIONS} -I${FSR} -I${FSR}/fsr3upscaler ${FSR_INPUT} -o ${FSR_OUTPUT}
            DEPENDS ${FSR_INPUT} ${FSR_INCLUDES}
            COMMENT "Compiling FSR's ${PASS}"
            VERBATIM
        )
        list(APPEND SHADER_OUTPUTS ${FSR_OUTPUT})
    endforeach()

    add_custom_target(${TARGET_NAME}_shaders DEPENDS ${SHADER_OUTPUTS})
    add_dependencies(${TARGET_NAME} ${TARGET_NAME}_shaders)
endfunction()
