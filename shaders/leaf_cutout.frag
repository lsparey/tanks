#version 450
#extension GL_GOOGLE_include_directive : require
#include "leaf_shape.glsl"

// Depth of the leaves within a few metres, cut to shape. They are then lit where
// the depth is equal, so the lighting needs no discard of its own.
layout(location = 2) in vec2 fragUV;
void main() {
    if (fragUV.x > 2.0 && !insideLeaf(fragUV)) discard;
}
