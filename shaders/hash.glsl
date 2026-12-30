// Random numbers, 0 to 1, for whole-numbered places. In integers, because neighbouring cells
// of a noise must get the very same number for the corner they share: worked out in floats,
// some cards round the two differently, and the noise breaks up into squares.
float hashBits(uint h) {
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xFFFFFFu) / float(0xFFFFFFu);
}
const uvec3 kHashStep = uvec3(374761393u, 668265263u, 2246822519u);
float hash21(ivec2 p) { return hashBits(uint(p.x) * kHashStep.x + uint(p.y) * kHashStep.y); }

// Smooth noise through a plane.
float valueNoise2D(vec2 p) {
    vec2 cell = floor(p), f = p - cell;
    f = f * f * (3.0 - 2.0 * f);
    // hash21 of the four corners, sharing its first step.
    uvec2 at = uvec2(ivec2(cell)) * kHashStep.xy;
    uint h = at.x + at.y;
    return mix(mix(hashBits(h), hashBits(h + kHashStep.x), f.x),
               mix(hashBits(h + kHashStep.y), hashBits(h + kHashStep.x + kHashStep.y), f.x), f.y);
}

// Smooth noise through a solid, for what covers one from every side.
float solidNoise(vec3 p) {
    vec3 cell = floor(p), f = p - cell;
    f = f * f * (3.0 - 2.0 * f);
    uvec3 at = uvec3(ivec3(cell)) * kHashStep;
    uint h = at.x + at.y + at.z, x = kHashStep.x, y = kHashStep.y, z = kHashStep.z;
    vec4 low = vec4(hashBits(h), hashBits(h + x), hashBits(h + y), hashBits(h + x + y));
    vec4 high = vec4(hashBits(h + z), hashBits(h + x + z), hashBits(h + y + z), hashBits(h + x + y + z));
    vec4 n = mix(low, high, f.z);
    vec2 row = mix(n.xz, n.yw, f.x);
    return mix(row.x, row.y, f.y);
}
