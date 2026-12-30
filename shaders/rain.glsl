// Where rain stands on level ground, 0 to 1: a pool or two together, with ragged edges.
// Grass does not stand in them, so grass.vert must ask as basic.frag does.
float standingWater(vec2 p, float up) {
    if (up < 0.982) return 0.0;
    const float hollow = valueNoise2D(p * 0.11 + vec2(7.7, 41.3));
    const float pool = valueNoise2D(p * 0.62 + 23.0) * 0.76 + valueNoise2D(p * 2.9 + 9.0) * 0.17 + valueNoise2D(p * 9.0) * 0.07;
    // The more the ground slopes, the less of it lies under water.
    const float brink = mix(0.84, 0.60, smoothstep(0.40, 0.80, hollow)) + 22.0 * max(0.996 - up, 0.0);
    return smoothstep(0.0, 0.07, pool - brink);
}

// Drops landing: rings spreading over water or a wet surface, each in its own cell of a
// grid. xy: slope of the surface, z: how much is too fine to draw at this pixel size.
vec3 rainRings(vec2 p, float time, float pixel, float rain) {
    const float drawn = 1.0 - smoothstep(0.008, 0.030, pixel);
    vec3 sum = vec3(0.0, 0.0, 0.030 * (1.0 - drawn));
    if (drawn <= 0.0) return sum * rain;
    for (int layer = 0; layer < 3; ++layer) {
        const vec2 at = p / 0.30 + vec2(0.37, 0.71) * float(layer);
        const ivec2 cell = ivec2(floor(at)) + 4096 * layer;
        const float turn = time * 1.9 + hash21(cell) * 64.0;
        const int drop = int(floor(turn));  // a new one each time, somewhere else in the cell
        const ivec2 seed = cell * 7 + ivec2(drop * 31, drop * 17);
        const vec2 off = fract(at) - (0.36 + 0.28 * vec2(hash21(seed), hash21(seed.yx + 91)));
        const float age = fract(turn), away = length(off);
        const float u = (away - 0.34 * age) / 0.055;
        sum.xy += off / max(away, 1e-3) * cos(u * 2.6) * exp(-u * u) * (1.0 - age) * (1.0 - age) * 0.42 * drawn;
    }
    return sum * rain;
}
