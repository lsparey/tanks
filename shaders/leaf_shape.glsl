// The outline of a leaf, from its UVs (see Mesh's appendLeafCluster): across it from
// -1 to 1, plus 4 for ash, 8 for oak or 12 for pine, and along it from stalk to tip.
// Shared by the depth pass, which cuts it out, and the shading of its veins.
float leafAcross(vec2 uv) { return mod(uv.x + 2.0, 4.0) - 2.0; }

// Counts an oak leaf's side veins, each running out to a lobe; whole at a vein.
float oakVein(float across, float along) { return along * 5.0 - abs(across) * 1.1 + (across < 0.0 ? 0.18 : 0.0); }

// A pine blade is a fan of five needles, the middle ones longest. x: how far across
// a needle, 0 at its middle; y: half its width, thickened where it would be lost
// between pixels; z: how much of its length is left.
vec3 pineNeedle(vec2 uv) {
    float spread = mix(0.22, 1.0, uv.y);
    float place = leafAcross(uv) / spread;
    float cell = (place * 0.5 + 0.5) * 5.0;
    float which = floor(cell) - 2.0;
    float left = 1.0 - 0.07 * which * which - 0.10 * fract(which * 0.62 + 0.3) - uv.y;
    float thickness = 0.17 / spread * smoothstep(0.0, 0.25, left);
    float pixel = fwidth(leafAcross(uv)) / spread * 2.5;
    return vec3(abs(fract(cell) - 0.5), max(thickness, min(0.6 * pixel, 0.25)), abs(place) < 1.0 ? left : -1.0);
}

bool insideLeaf(vec2 uv) {
    float along = uv.y, across = abs(leafAcross(uv));
    if (uv.x > 10.0) {
        vec3 needle = pineNeedle(uv);
        return needle.z > 0.0 && needle.x < needle.y;
    }
    if (uv.x > 6.0) { // English oak: rounded lobes, broadest towards a blunt tip
        float past = max(along - 0.62, 0.0) / 0.38;
        float width = along < 0.62 ? pow(along / 0.62, 0.8) : sqrt(max(1.0 - past * past, 0.0));
        float lobe = 0.5 + 0.5 * cos(6.2831853 * oakVein(leafAcross(uv), along));
        return across < max(width * (0.56 + 0.44 * sqrt(lobe)), along < 0.2 ? 0.06 : 0.0);
    }
    // Ash: a slim leaflet, finely toothed, drawn out to a point.
    float width = pow(sin(3.1415927 * pow(clamp(along, 0.0, 1.0), 0.8)), 0.9);
    return across < width * (0.94 + 0.12 * (0.5 - fract(along * 12.0))) + 0.03;
}
