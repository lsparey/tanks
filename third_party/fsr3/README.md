# AMD FSR 3.1 upscaler

The shaders of the FSR 3.1 upscaler from AMD's FidelityFX SDK v1.1.4
(https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK), under the licence in `LICENSE.txt`.
Only the files the game uses are here; `cmake/CompileShaders.cmake` compiles them and
`src/render/Fsr.cpp` runs them.

Changed from AMD's: in `fsr3upscaler/ffx_fsr3upscaler_callbacks_glsl.h`, `rw_upscaled_output` and
`rw_luma_history` are declared `rgba16f`, the format their images have.
