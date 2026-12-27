// Shared by visible geometry and the sun shadow pass.
vec3 bendTreePosition(vec3 position, vec3 bend) {
    float height = max(position.y, 0.0);
    return position + bend * height * height;
}

// Leaves close by also rock on their stalks. The phase varies along a leaf, so
// it twists as well as moves; amounts are too small for shadows to follow.
// amount is RasterInstance's wind.w. Every rate is a whole number of turns in the
// wind's 128 s. A smoothed triangle wave costs less than a sine for each leaf.
// Don't skip it where amount is 0: on Arc, that branch in foliage_depth.vert cost
// 0.5 ms and the sum itself nothing.
vec3 leafFlutter(vec3 position, float seconds, float amount) {
    float phase = dot(position, vec3(1.45, 1.1, 1.75));
    vec3 wave = abs(fract(seconds * (vec3(197.0, 251.0, 223.0) / 128.0) + phase * vec3(1.0, 1.3, -0.9)) * 2.0 - 1.0);
    return amount * (wave * wave * (6.0 - 4.0 * wave) - 1.0);
}
