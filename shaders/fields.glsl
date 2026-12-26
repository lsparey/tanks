// The patchwork of fields beyond the map. Countryside.cpp plants hedges and
// woods along the same lines: keep the two in step.
const vec2 kFieldSize = vec2(62.0, 44.0);

float fieldHash(ivec2 cell, int salt) {
    uint h = uint(cell.x) * 374761393u + uint(cell.y) * 668265263u + uint(salt) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return float(h & 0xFFFFFFu) / float(0xFFFFFFu);
}

// Position within the layout: turned, and bent so no boundary is quite straight.
vec2 fieldLayout(vec2 xz, float offset) {
    vec2 p = xz + vec2(offset, offset * 0.37);
    p = vec2(0.891 * p.x + 0.454 * p.y, -0.454 * p.x + 0.891 * p.y);
    return p + 8.0 * sin(p.yx * 0.023 + vec2(0.7, 2.1));
}

ivec2 fieldAt(vec2 layoutPos) {
    int row = int(floor(layoutPos.y / kFieldSize.y));
    float shift = fieldHash(ivec2(row, 0), 1) * kFieldSize.x;
    return ivec2(int(floor((layoutPos.x + shift) / kFieldSize.x)), row);
}

// Tint of the grass in a field: grazed, growing or lately mown.
vec3 fieldTint(vec2 xz, float offset, float pixel) {
    vec2 p = fieldLayout(xz, offset);
    ivec2 field = fieldAt(p);
    float kind = fieldHash(field, 2), shade = fieldHash(field, 3);
    vec3 tint = kind < 0.30 ? vec3(0.58, 0.72, 0.70)     // a dark, tall crop
              : kind < 0.62 ? vec3(0.96, 0.98, 0.94)     // pasture
              : kind < 0.84 ? vec3(1.30, 1.20, 0.90)     // young grass
                            : vec3(1.75, 1.50, 1.30);    // mown for hay
    // Mower stripes and the tractor's lines, until they are too fine to draw.
    float across = fieldHash(field, 4) < 0.5 ? p.x : p.y;
    float lines = sin(across * 1.6) * (1.0 - smoothstep(0.25, 0.9, pixel));
    return tint * (0.93 + 0.14 * shade) * (1.0 + lines * (kind > 0.84 ? 0.07 : kind < 0.30 ? 0.04 : 0.0));
}
