# NVIDIA DLSS, only for a build that is given their SDK. It is theirs, under their own licence, so
# neither it nor anything from it belongs in this repository:
#   git clone https://github.com/NVIDIA/DLSS   (read its LICENSE.txt: using it accepts that)
#   cmake ... -DTANKS_DLSS_SDK=/path/to/DLSS
set(TANKS_DLSS_SDK "" CACHE PATH "Folder of NVIDIA's DLSS SDK; empty builds the game without DLSS")
option(TANKS_DLSS_DEBUG "Use the DLSS library with NVIDIA's on-screen checks. It must never be released." OFF)
if(NOT TANKS_DLSS_SDK)
    return()
endif()

file(TO_CMAKE_PATH "${TANKS_DLSS_SDK}" TANKS_DLSS_SDK)

set(DLSS_KIND rel)
if(TANKS_DLSS_DEBUG)
    set(DLSS_KIND dev)
endif()
if(WIN32)
    # The game links the C++ runtime into itself (see CMakePresets.json), and so must this.
    set(DLSS_LINK "${TANKS_DLSS_SDK}/lib/Windows_x86_64/x64/nvsdk_ngx_s$<$<CONFIG:Debug>:_dbg>.lib")
    file(GLOB DLSS_LIBRARY "${TANKS_DLSS_SDK}/lib/Windows_x86_64/${DLSS_KIND}/nvngx_dlss.dll")
else()
    set(DLSS_LINK "${TANKS_DLSS_SDK}/lib/Linux_x86_64/libnvsdk_ngx.a")
    file(GLOB DLSS_LIBRARY "${TANKS_DLSS_SDK}/lib/Linux_x86_64/${DLSS_KIND}/libnvidia-ngx-dlss.so.*")
endif()
if(NOT DLSS_LIBRARY OR NOT EXISTS "${TANKS_DLSS_SDK}/include/nvsdk_ngx_helpers_vk.h")
    message(FATAL_ERROR "TANKS_DLSS_SDK is not a complete DLSS SDK: ${TANKS_DLSS_SDK}")
endif()
message(STATUS "Building with DLSS (${DLSS_KIND}) from ${TANKS_DLSS_SDK}")
set_source_files_properties(src/render/Dlss.cpp PROPERTIES
    COMPILE_DEFINITIONS TANKS_DLSS INCLUDE_DIRECTORIES "${TANKS_DLSS_SDK}/include")
target_link_libraries(tanks PRIVATE "${DLSS_LINK}" ${CMAKE_DL_LIBS})
add_custom_command(TARGET tanks POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DLSS_LIBRARY} $<TARGET_FILE_DIR:tanks>)
install(FILES ${DLSS_LIBRARY} DESTINATION .)
install(FILES "${TANKS_DLSS_SDK}/LICENSE.txt" DESTINATION licenses RENAME nvidia-dlss.txt)
install(FILES licenses/dlss-third-party.txt DESTINATION licenses RENAME nvidia-dlss-third-party.txt)
