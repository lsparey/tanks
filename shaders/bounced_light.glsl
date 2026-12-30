// Shared by basic.frag and ground_light.frag. Needs light_rays.glsl and ground_cover.glsl.
#ifndef BOUNCE_MASK
#define BOUNCE_MASK 0x07u
#endif
const uint kBounceMask = BOUNCE_MASK;  // AccelerationStructure::Instance's masks

// ---------------------------------------------------------------------------
// One-bounce indirect lighting (the "GI mode", frame.skyZenith.w).
//
// Replaces the analytic ambient term with a real cosine-weighted hemisphere
// gather: each ray that escapes returns the sky's radiance in that direction
// (so sky occlusion by a crown or a wall is measured, not guessed), and each
// ray that lands on geometry returns that surface's sun-lit radiance -- its
// approximate albedo times the direct sun it receives, decided by a second
// shadow ray from the hit point. That second ray is what makes this a real
// bounce rather than a tinted AO: ground next to a sunlit lawn receives warm
// green bounce, ground under the same tree's shadow does not, because the
// hit points there are themselves in shade.
//
// This is exactly the term the reference photographs were missing from the
// analytic model. Their shaded turf is a cool but clearly *green* colour with
// far more red in it than sky light alone can supply; that red is sunlit
// grass a few metres away bouncing into the shade.

// Radiance of the sky along an escaping ray. skyGradient is the dome's
// colour as *drawn*; scaled here so that a flat, unoccluded surface gathers
// the same total fill the analytic ambient term (skyAmbientTint *
// ambientColor.w) gave it -- the whole scene's exposure was calibrated
// against that level, and the point of this term is to redistribute the
// fill by visibility and colour, not to change its overall amount. The
// denominator is skyGradient's cosine-weighted hemisphere mean for an
// up-facing normal (see skyAmbientTint's comment for that 0.83).
//
// Colour is tinted the same way skyAmbientTint tints the analytic fill --
// only kSkyTintStrength of the way from ambientColor's tone toward the
// dome's own colour -- not taken raw from skyGradient. The first version
// used the raw dome colour and cooled the entire scene: shaded turf lost
// red (R/G 0.37 -> 0.29 against the reference photos' ~0.47) and even
// sunlit midtones picked up blue. That is the same finding skyAmbientTint's
// comment records for the analytic term: the drawn dome is a saturated
// zenith-to-horizon gradient, but the light a surface actually receives is
// washed by the sun's aureole and horizon haze and is far less blue.
vec3 skyRadiance(vec3 dir) {
    const vec3 luma = vec3(0.299, 0.587, 0.114);
    float baseLuma = dot(frame.ambientColor.rgb, luma);
    vec3 hemisphereMean = mix(frame.skyHorizon.rgb, frame.skyZenith.rgb, 0.83);
    // Directional brightness: this direction's share of the dome relative to
    // the hemisphere mean, so a ray toward the bright horizon band gathers
    // more than one toward the dark zenith, at unchanged total.
    float directional = dot(skyGradient(dir), luma) / max(dot(hemisphereMean, luma), 0.001);
    // Chroma: the dome colour luma-matched to ambientColor, then blended
    // back toward ambientColor by the shared tint strength.
    vec3 skyChroma = skyGradient(dir) * (baseLuma / max(dot(skyGradient(dir), luma), 0.001));
    vec3 tinted = mix(frame.ambientColor.rgb, skyChroma, kSkyTintStrength);
    return tinted * directional * frame.ambientColor.w;
}

// How far a bounce ray looks before treating the direction as open. Well
// past contact range so a crown 15m overhead still registers as sky
// occlusion, but bounded: what matters for bounce is nearby sunlit ground,
// and the far field is what the horizon fallback below stands in for.
const float kIndirectRange = 30.0;
// Fraction of direct sun a thin leaf passes to its underside as a warm
// glow -- lets the underside of a canopy read as lit foliage rather than a
// black ceiling when a bounce ray hits it from below.
const float kLeafUndersideTransmit = 0.40;
// Diffuse skylight a crown passes through to the ground beneath it. The hull
// the gather rays hit is opaque, but a real canopy is not: leaves transmit a
// good fraction of the sky above them, green-shifted, and that is most of
// the light in a tree's shade on an overcast-bright day. Without this term
// deep shade under the copse measured ~0.10 of sunlit turf against the
// reference photos' ~0.15, and read as a grey-black pit rather than shade.
const float kCanopySkyTransmit = 0.60;
const vec3 kCanopyTransmitTint = vec3(0.72, 1.0, 0.55);

// Structured as two sequential passes over a small fixed-size hit list
// rather than one loop that traces a bounce ray and then immediately a
// shadow ray from its hit point. The one-loop form has two rayQueryEXT
// objects live at the same time, and on the Intel driver that made the
// WHOLE shader ~30x slower for every pixel -- including pixels that never
// took this branch. With the phases separated, each loop body holds
// exactly one query, like every other trace helper in this file.
const int kMaxIndirectSamples = 4;

// The n-th of a sequence of points that fills a square evenly however many are taken
// (Roberts' R2), so each frame's rays go where earlier frames' did not.
vec2 indirectPoint(vec2 start, int n) {
    return fract(start + float(n) * vec2(0.7548776662, 0.5698402910));
}

const float kLaterBounces = 1.6;
// What a bounce ray sees the ground as: the mixture of grasses growing there.
vec3 indirectAlbedoAt(uint material, vec3 position) {
    // With what later bounces would add, which are not followed.
    vec3 albedo = indirectHitAlbedo(material) * kLaterBounces;
    if (material == 1u && max(abs(position.x), abs(position.z)) < 0.5 * kTerrainWorldSize)
        albedo *= swardAt(position.xz).tint;
    return albedo;
}

// start: where in the sequence's square this pixel begins; first: how many of its
// points have been used. SECOND_BOUNCE follows the light back one more surface.
vec3 traceIndirect(vec3 origin, vec3 normal, vec2 start, int first, int sampleCount) {
    vec3 toLight = normalize(-frame.lightDir.xyz);
    sampleCount = min(sampleCount, kMaxIndirectSamples);

    // Phase 1: hemisphere rays. Escapes are resolved immediately; hits are
    // recorded for phase 2.
    vec3 sum = vec3(0.0);
    vec3 hitPos[kMaxIndirectSamples];
    vec3 hitNormal[kMaxIndirectSamples];
    vec3 hitAlbedo[kMaxIndirectSamples];
    float hitLeaf[kMaxIndirectSamples];
    bool hit[kMaxIndirectSamples];
    for (int i = 0; i < kMaxIndirectSamples; ++i) {
        hit[i] = false;
        if (i >= sampleCount) continue;
        vec2 u = indirectPoint(start, first + i);
        vec3 dir = cosineSampleHemisphere(normal, u.x, u.y);

        rayQueryInitializeEXT(rayQuery, sceneTLAS, gl_RayFlagsOpaqueEXT, kBounceMask, origin, 0.001, dir,
                              kIndirectRange);
        while (rayQueryProceedEXT(rayQuery)) {}
        if (rayQueryGetIntersectionTypeEXT(rayQuery, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
            if (dir.y >= 0.0) {
                sum += skyRadiance(dir);
            } else {
                // Escaped downward: distant open ground beyond the range.
                // Treat it as flat sunlit grass under this same sky.
                sum += indirectHitAlbedo(1u) *
                       (frame.sunColor.rgb * frame.sunColor.w * max(toLight.y, 0.0) +
                        skyAmbientTint(vec3(0.0, 1.0, 0.0)) * frame.ambientColor.w);
            }
            continue;
        }
        vec3 positions[3];
        rayQueryGetIntersectionTriangleVertexPositionsEXT(rayQuery, true, positions);
        mat4x3 objectToWorld = rayQueryGetIntersectionObjectToWorldEXT(rayQuery, true);
        vec3 p0 = objectToWorld * vec4(positions[0], 1.0);
        vec3 p1 = objectToWorld * vec4(positions[1], 1.0);
        vec3 p2 = objectToWorld * vec4(positions[2], 1.0);
        vec3 n = normalize(cross(p1 - p0, p2 - p0));
        // Face the surface toward the arriving ray: the triangle winding of
        // a hull or a leaf lamina says nothing about which side we came from.
        if (dot(n, dir) > 0.0) n = -n;
        uint material = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rayQuery, true));
        hit[i] = true;
        hitPos[i] = origin + dir * rayQueryGetIntersectionTEXT(rayQuery, true);
        hitNormal[i] = n;
        hitAlbedo[i] = indirectAlbedoAt(material, hitPos[i]);
        hitLeaf[i] = material == 2u ? 1.0 : 0.0;
        // Sky seen through a crown, attenuated -- see kCanopySkyTransmit.
        if (material == 2u && dir.y > 0.0)
            sum += skyRadiance(dir) * kCanopySkyTransmit * kCanopyTransmitTint;
    }

    // Between them: what light reaches each hit from everything else. One more ray says
    // whether that is sky or another surface; otherwise assume open sky.
    vec3 hitFill[kMaxIndirectSamples];
    for (int i = 0; i < kMaxIndirectSamples; ++i) {
        hitFill[i] = vec3(0.0);
        if (!hit[i]) continue;
        hitFill[i] = skyAmbientTint(hitNormal[i]) * frame.ambientColor.w;
#ifdef SECOND_BOUNCE
        vec2 u = indirectPoint(start.yx + 0.37, first + i);
        vec3 dir = cosineSampleHemisphere(hitNormal[i], u.x, u.y);
        rayQueryInitializeEXT(rayQuery, sceneTLAS, gl_RayFlagsOpaqueEXT, kBounceMask, hitPos[i] + hitNormal[i] * 0.02,
                              0.001, dir, kIndirectRange);
        while (rayQueryProceedEXT(rayQuery)) {}
        if (rayQueryGetIntersectionTypeEXT(rayQuery, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
            hitFill[i] = dir.y >= 0.0 ? skyRadiance(dir)
                       : indirectHitAlbedo(1u) * (frame.sunColor.rgb * frame.sunColor.w * max(toLight.y, 0.0) + hitFill[i]);
        } else {
            // No more rays from here: ground is mostly in the sun, and other things about
            // half of the time.
            uint material = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rayQuery, true));
            vec3 sun = frame.sunColor.rgb * frame.sunColor.w * max(toLight.y, 0.0);
            vec3 there = indirectAlbedoAt(material, hitPos[i] + dir * rayQueryGetIntersectionTEXT(rayQuery, true)) *
                         (sun * (material == 1u ? 0.6 : 0.3) + hitFill[i] * 0.6);
            if (material == 2u && dir.y > 0.0) there += skyRadiance(dir) * kCanopySkyTransmit * kCanopyTransmitTint;
            hitFill[i] = there;
        }
#endif
    }

    // Phase 2: shade each hit point -- N.L, then a shadow ray to find out
    // whether it is actually lit. Skipped when the point faces away from
    // the sun; the answer is already zero.
    for (int i = 0; i < kMaxIndirectSamples; ++i) {
        if (!hit[i]) continue;
        float ndl = max(dot(hitNormal[i], toLight), 0.0);
        float lit = ndl > 0.0 ? traceShadow(hitPos[i] + hitNormal[i] * 0.02, toLight, 500.0, kBounceMask) : 0.0;
        vec3 direct = frame.sunColor.rgb * frame.sunColor.w * ndl * lit;
        // Thin foliage seen from below: sunlight on the far side leaks
        // through as a warm glow. The canopy above is its own occluder here,
        // so no shadow ray is needed for this part.
        direct += hitLeaf[i] * frame.sunColor.rgb * frame.sunColor.w * kLeafUndersideTransmit *
                  max(dot(-hitNormal[i], toLight), 0.0);
        sum += hitAlbedo[i] * (direct + hitFill[i]);
    }
    return sum / float(sampleCount);
}
