#version 450
// Scene fragment shader (RENDER.md section 6): texture times the lit colour, the per-pixel flashlight (Classic and
// Modern), fog by the world's fog ramp with soft_fog's fragment ramp, knee and cull fade, fog to black for
// additive surfaces, deband. The frame block has the layout of the primitive batch shader's (PrimFsUniforms), so the scene
// takes the values the PS1 prims around it are drawn with.

// SH_SCENE_QUAD (phones, native Vulkan): the exact-depth shader whose shadow filters and map lights are shared by the
// four pixels of each 2x2 quad (RENDER.md 7.9, 7.14), through quad operations in the fragment stage.
// SH_SCENE_QUAD_DERIV is the same for a GPU without them (Adreno 6xx): the fine derivatives give the neighbours.
// SH_SCENE_RASTER_DEPTH leaves out the fragment's own depth of either (the late seams of scene_renderer.cpp).
// SH_SCENE_CASTER is the shadow maps' passes alone (u_mat.z).
#ifdef SH_SCENE_QUAD_DERIV_RASTER
#define SH_SCENE_QUAD_DERIV 1
#define SH_SCENE_RASTER_DEPTH 1
#endif
#ifdef SH_SCENE_QUAD_RASTER
#define SH_SCENE_QUAD 1
#define SH_SCENE_RASTER_DEPTH 1
#endif
#ifdef SH_SCENE_QUAD_DERIV
#define SH_SCENE_QUAD 1
#else
#ifdef SH_SCENE_QUAD
#extension GL_KHR_shader_subgroup_quad : require
#endif
#endif
#ifdef SH_SCENE_QUAD
#ifndef SH_SCENE_RASTER_DEPTH
#define SH_SCENE_EXACT_DEPTH 1
#endif
#endif

// What a frame does not use, a bit each (scene_renderer.cpp SceneCuts): the pipeline is built without that code. A
// phone's GPU pays for code that never runs: an Adreno 610 shaded a frame a quarter slower while the shader held it.
#ifdef SH_SCENE_QUAD
layout(constant_id = 21) const uint kCuts = 0u;
#define SH_HAS(bit) ((kCuts & (bit)) == 0u)
#else
#define SH_HAS(bit) true
#endif
#define SH_RT 1u          // ray-traced results
#define SH_BEAMS 2u       // the other flashlights
#define SH_ONE_BEAM 4u    // the frame's own flashlight without others
#define SH_FLASHLIGHT 8u
#define SH_SHADOW 16u     // the shadow map (u_prog.w)
#define SH_TINT 32u       // translucent casters in it
#define SH_LIGHTS 64u     // the map's lights
#define SH_HELD 128u      // one of them with the shadow map
#define SH_SUN 256u
#define SH_FLAKES 512u
#define SH_WATER 1024u
#define SH_MIPS 2048u     // upscaled textures
#define SH_LINEAR 4096u   // the texture filter
#define SH_SMOOTH 8192u   // a shadow_filter above the cheapest
#define SH_MODERN 16384u  // the flashlight's Modern style
#define SH_CLASSIC 32768u // its Classic style
#define SH_SOFT_TOP 65536u    // soft highlights
#define SH_LAMP 131072u       // the lamp's rule per pixel (u_lamp.x)
#define SH_HOLDER 262144u     // the draw is a flashlight holder's own body
#define SH_MIXED 524288u      // a blended, split, isolated, see-through or untextured draw
#define SH_SOFT_FOG 1048576u
#define SH_WHOLE 2097152u     // the pipeline that takes any draw; the others know what the bits they have stand for
#define SH_PAST_FOG 4194304u  // the other beams' light per vertex past the fog (v_lamp.w -1)
#define SH_DEBAND 8388608u

#ifdef SH_RHI_VULKAN
#define SH_UBO(slot) layout(std140, set = 3, binding = slot)
#define SH_SAMPLER(slot) layout(set = 2, binding = slot)
#define SH_VARYING(n) layout(location = n)
#else
#define SH_UBO(slot) layout(std140)
#define SH_SAMPLER(slot)
#define SH_VARYING(n)
#endif

SH_VARYING(0) centroid in vec2 v_uv;
SH_VARYING(1) in vec4 v_color;
SH_VARYING(2) in vec3 v_viewpos;
SH_VARYING(3) in float v_fog;
SH_VARYING(4) flat in vec4 v_box;
SH_VARYING(10) flat in vec4 v_seam;  // a seam line: xyz its face's normal (view space), w 1 (scene.vert)
SH_VARYING(11) in vec4 v_lamp;       // the point light rule's normal (view space), w 1 where v_color came by it
SH_VARYING(12) in vec3 v_anchor;     // a character's bone place (view space, scene.vert); elsewhere the vertex
#ifdef SH_SCENE_EXACT_DEPTH
SH_VARYING(5) in float v_depth;
SH_VARYING(6) flat in vec2 v_setback;
#endif

layout(location = 0) out vec4 fragColor;

SH_SAMPLER(0) uniform sampler2D s_tex;
SH_SAMPLER(1) uniform sampler2D s_shadow;  // flashlight shadow depth map (u_prog.w)
// What the translucent surfaces between the light and the scene let through: rgb the product of their
// transmittances, a the nearest one's distance along the light over the far plane (white and 1 where there is none).
SH_SAMPLER(2) uniform sampler2D s_shadowTint;

SH_UBO(0) uniform FsFrame {
    vec4 u_fog;      // rgb: fog colour, a: fog strength
    vec4 u_modes;    // y: soft fog, z: filter (0 nearest)
    vec4 u_dither;   // z: deband, w: target height (top-left gl_FragCoord flip)
    vec4 u_flMode;   // x: flashlight on, y: style (1 Classic, 0 Modern), z: soft highlights, w: range
    vec4 u_flPos;    // xyz: light position (view space), w: inner cone cosine
    vec4 u_flDir;    // xyz: light direction, w: outer cone cosine
    vec4 u_flColor;  // rgb: light colour, w: the switch's ramp (0..1, in rgb too)
    vec4 u_prog;
#ifdef SH_SCENE_QUAD
    // The primitives' texture fields hold what the beam needs of the frame (scene_renderer.cpp phone_beam), or every
    // pixel would work it out again: divisions and roots are a phone's slow arithmetic. u_flDir.xyz is of unit length.
    vec4 u_beamK;        // x: 1 / (inner - outer cosine), y: 1 / a tenth of the range, z: the dimming under the beam,
                         // w: the scale of u_shadowMatrix
    vec4 u_beamAmbient;  // rgb: LampAmbient()
    vec4 u_beamFree;
#else
    vec4 u_rgbaTex;
    vec4 u_rgbaHalf;
    vec4 u_rgbaFb;
#endif
    mat4 u_shadowMatrix;
    vec4 u_shadowP;
    vec4 u_shadowQ;
};

SH_UBO(1) uniform WorldFog {
    vec4 u_fogRampP;
    vec4 u_fogRamp[32];
};

SH_UBO(2) uniform SceneMaterial {
    vec4 u_mat;      // x: blend (scene.h Blend: 0 opaque, 1 additive by STP, 2 average by texel alpha, 3 PS1
                     // average by STP, 4 subtractive, 5 add a quarter), y: 1 textured, 2 the water surface (SceneWater),
                     // z: shadow map pass (1 depth, 2 transmittance),
                     // w: texels drawn (0 all, 1 solid only, 2 STP only, 3 all as STP), plus 4 for an isolated
                     // model (item preview: no world fog, no flashlight)
    vec4 u_rt;       // ray-traced results bound (native Vulkan): x flashlight shadow, y reflection (2: mirror rays,
                     // not only highlights), z bounce light; w: the share of the draw's pixels left out (a ghost)
    vec4 u_mat2;     // x: mip levels of the texture (above 1 only for an upscaled one, texture_upscale), y and z: the
                     // low and high 16 bits of the mask of the map lights that can reach the draw, w: the water's
                     // mirrored picture under it (1), or a flashlight holder's own body (2: of the frame's own
                     // beam, 3 + i: of u_bPos[i])
};

// The frame's ray-traced results at this pixel (RENDER.md 2.2b): rgb, and in a the view z of the surface they were
// traced for, which may be another one than this fragment (a blended surface in front, an edge).
SH_SAMPLER(4) uniform sampler2D s_rtShadow;
SH_SAMPLER(5) uniform sampler2D s_rtReflect;
SH_SAMPLER(6) uniform sampler2D s_rtGi;
// The other beams' shadow layers (u_bShadow): depth and transmittance, a tile each, and their ray-traced light (rgb:
// layers 1 to 3, a: the view z they were traced for).
SH_SAMPLER(9) uniform sampler2D s_bShadow;
SH_SAMPLER(10) uniform sampler2D s_bShadowTint;
SH_SAMPLER(11) uniform sampler2D s_rtBeams;
#ifdef SH_SCENE_QUAD
// s_shadow again, compared by the sampler: 1 where the reference is not behind the map, filtered over four texels.
SH_SAMPLER(12) uniform sampler2DShadow s_shadowCompare;
#endif

bool RtHere(vec4 r) { return r.a > 0.0 && abs(r.a - v_viewpos.z) <= 2.0 + 0.004 * v_viewpos.z; }
// The rays of a pixel in a gap between two map faces (the seam lines drawn over it, 6.5) or on a face's very edge
// went past this surface, so its result is another surface's: the nearest pixel traced for this one stands in, or
// the gap would stay unlit, a dark line across ground the sun or a lamp lights.
vec4 RtAt(sampler2D s) {
    ivec2 at = ivec2(gl_FragCoord.xy);
    vec4 r = texelFetch(s, at, 0);
    if (RtHere(r)) return r;
    const ivec2 kNear[12] = ivec2[12](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1), ivec2(1, 1), ivec2(-1, 1),
                                      ivec2(1, -1), ivec2(-1, -1), ivec2(2, 0), ivec2(-2, 0), ivec2(0, 2),
                                      ivec2(0, -2));
    ivec2 last = textureSize(s, 0) - 1;
    for (int i = 0; i < 12; ++i) {
        vec4 q = texelFetch(s, clamp(at + kNear[i], ivec2(0), last), 0);
        if (RtHere(q)) return q;
    }
    return r;
}

// The posed meshes mirrored in the water's plane, drawn with the frame's own projection (SceneRenderer::reflect).
SH_SAMPLER(3) uniform sampler2D s_reflect;

// The water surface (RENDER.md 6.7, gamedata/effects/water.json), then the map's lights without ray tracing
// (RENDER.md 7.14): one block, since SDL3 GPU has four uniform slots per stage.
SH_UBO(3) uniform SceneFrame {
    vec4 u_wPlane;     // the surface in view space: unit normal, distance
    vec4 u_wProj;      // ndc = xy * (v.xy / v.z) + zw
    vec4 u_wTint;      // rgb: reflection tint times strength, a: 1 = there is a mirrored picture
    vec4 u_wBlur;      // xy: the mirrored picture's blur (uv)
    vec4 u_lInfo;      // x: map lights, y: sun on, z: sun shadow map on, w: flakes
    vec4 u_sunDir;     // xyz: the way the sunlight travels, w: the sun map's texel (view units)
    vec4 u_sunColor;   // rgb, w: angular radius (radians)
    vec4 u_sunMap;     // x: side (texels), y: depth range (view units), z: flake opacity, w: flakes shade the beam
    mat4 u_sunMatrix;  // view space to the sun map's clip space
    vec4 u_lShadow;    // x: 1 + the map light shaded through the flashlight's shadow map (u_prog.w), 0: none,
                       // y: the sun shadow map's taps, z: roofs in u_ceilings (no sun shadow map)
    vec4 u_lPos[32];    // xyz, w: range
    vec4 u_lDir[32];    // a spot's axis (zero: a point light), w: outer cone cosine
    vec4 u_lColor[32];  // rgb, w: inner cone cosine
    vec4 u_flakes[64];  // xyz, w: radius
    // The flakes binned by where their sun shadows can fall (split_renderer.cpp FlakeGrid): a grid of 16x16 cells in
    // the plane across the sunlight, each listing the flakes whose shadow can reach it, in rising order.
    vec4 u_flakeGrid;      // xy: the grid's corner (u, v), z: cells per view unit, w: 1 = the grid is there
    vec4 u_flakeU;         // xyz: the grid's u axis, w: the largest squared distance from the eye it holds for
    vec4 u_flakeV;         // xyz: the grid's v axis, w: the lowest point along the light it holds for
    vec4 u_flakeCells[128]; // two cells per entry: first list index, count
    vec4 u_flakeList[256]; // flake indices, four per entry
    // The lights that can reach each tile of a 16x8 grid over the picture (scene_renderer.cpp fill_light_tiles): bit i
    // of a tile's mask is light i, four tiles per entry.
    uvec4 u_lTiles[32];
    vec4 u_ceilings[24];  // per roof the cells do not draw: a corner and the two edges from it (lights.json "ceilings")
    // The flashlights beside the frame's own (scene.h FrameBeam): the same light by the same style.
    vec4 u_bInfo;     // x: how many, y: inner cone cosine, z: outer cone cosine, w: range
    vec4 u_bColor;    // rgb
    vec4 u_bPos[4];   // xyz, w: the u_mat2.w of its holder's meshes
    vec4 u_bDir[4];   // xyz, w: 1 + its shadow layer, 0: none
    // The point light of scene.vert's rule (its SceneVs, view space), for the same rule per pixel (LampColor).
    vec4 u_lamp;      // x: 1 = the rule is evaluated per pixel under the beam, y: ambient, z: max intensity, w: falloff
    vec4 u_lampTint;  // rgb: tint 0..255, w: fog on
    vec4 u_lampFar;   // rgb: far colour 0..255
    vec4 u_lampVec;   // direction times intensity (Q12)
    vec4 u_lampPos;
    // The lamp of the other beams (scene.h BeamLamp), from each beam's own place along its own axis.
    vec4 u_bLamp;         // x: 1 = on, y: ambient, z: max intensity, w: falloff
    vec4 u_bLampTint;     // rgb: tint 0..255, w: fog on
    vec4 u_bLampFar;      // rgb: far colour 0..255
    vec4 u_bLampVec[4];   // direction times intensity (Q12)
    // Their shadow layers: tiles of s_bShadow and s_bShadowTint (as the frame's own map), and channels of s_rtBeams.
    vec4 u_bShadow;       // x: 1 + shadow_filter (0: no layers), y: tiles across the atlas, z: 1 = s_rtBeams bound,
                          // w: the tiles drawn
    vec4 u_bShadowP;      // as u_shadowP
    vec4 u_bShadowQ[3];   // as u_shadowQ, of the tile
    mat4 u_bShadowMatrix[3];
    // The characters' rule of the lamps (CharaLamp): their light without the lamp (rgb 0..255) and the lamp's colour
    // (rgb Q12), the frame's own (u_charaEnv w 1: evaluated per pixel) and the other beams' (u_bCharaEnv w 1: per pixel).
    vec4 u_charaEnv;
    vec4 u_charaColor;
    vec4 u_bCharaEnv;
    vec4 u_bCharaColor;
    // The water's picture (scene.h WaterPicture): 32 x 32 PS1 colour words, two a uint, that the water reads as its
    // 15-bit texels.
    uvec4 u_owWords[128];
    vec4 u_owInfo;  // x: 1 = there is a picture, y, z: its place in the texture page (texels), w: the polygons' colour
    vec4 u_owLook;  // x: picture texels per UV texel, y: taken off with every texel (0..1)
};

// The sun's shadow map (sun_shadows): window depth of the nearest caster towards the sun.
SH_SAMPLER(7) uniform sampler2D s_sunShadow;
// The fog ramp's bytes (PrimRenderer::fogRamp): a texel fetch, since indexing u_fogRamp per pixel is a slow path
// on some GPUs. WorldFog keeps the ramp for the vertex stage, and GL links the block of both stages as one. Texel i
// holds entry i and the next one (255 past the end), so one fetch gives both ends of the interpolation.
SH_SAMPLER(8) uniform sampler2D s_fogRamp;

vec2 FogRampPair(int i) { return floor(texelFetch(s_fogRamp, ivec2(i, 0), 0).rg * 255.0 + 0.5); }

float FogAmountAtZ(float z) {
    float fi = z * u_fogRampP.y;
    float fb = 255.0;
    if (fi < 128.0) {
        float f0 = floor(max(fi, 0.0));
        vec2 r = FogRampPair(int(f0));
        fb = mix(r.x, r.y, clamp(fi - f0, 0.0, 1.0));
    }
    return clamp(fb * 16.0 + u_fogRampP.z, 0.0, 4096.0) / 4096.0;
}

// Window depth [0,1] -> linear distance along the light's forward axis (shadow frustum near/far, Q.z and Q.w).
float shLinDepth(float zw, vec4 Q) {
    float ndc = zw * 2.0 - 1.0;
    return (2.0 * Q.z * Q.w) / (Q.w + Q.z - ndc * (Q.w - Q.z));
}

// A shadow layer's place in its texture: the frame's own map fills it (vec4(0, 1, -1e30, 1e30)), a beam's layer is
// tile `tile.x` of tile.y^-1 across an atlas, x kept inside the tile (tile.z .. tile.w of its own UV).
// The whole map is the coordinate itself, by a test on a constant: the clamp and the sums stayed in every tap of the
// flashlight's filter on a Mali-G78.
vec2 ShadowAt(vec2 uv, vec4 tile) {
    if (tile.z < -1e29) return uv;
    return vec2((clamp(uv.x, tile.z, tile.w) + tile.x) * tile.y, uv.y);
}

// The 8x8 ordered-dither threshold of this pixel, (0.5 .. 63.5) / 64.
float ScreenDoorThreshold() {
    ivec2 q = ivec2(gl_FragCoord.xy) & 7;
    int x = q.x;
    int y = q.y ^ q.x;
    int v = ((y & 1) << 5) | ((x & 1) << 4) | ((y & 2) << 2) | ((x & 2) << 1) | ((y & 4) >> 1) | ((x & 4) >> 2);
    return (float(v) + 0.5) / 64.0;
}

vec2 fragCoordGL() {
#ifdef SH_RHI_VULKAN
    return vec2(gl_FragCoord.x, u_dither.w - gl_FragCoord.y);
#else
    return gl_FragCoord.xy;
#endif
}

// The flashlight's lens radius in view units (256 per metre). It is larger than a pocket torch's so the
// penumbra of a shadow a few metres behind its caster is visibly soft.
const float kLightRadius = 9.0;
// The widest blocker search and penumbra, in shadow map UV: a caster right at the lens would otherwise smear over
// the whole map.
const float kMaxPenumbraUv = 0.02;

// A Vogel disk of n taps turned by rot: tap i lies sqrt((i + 0.5) / n) out along the angle i * 2.39996323 + rot. The
// loops walk it tap by tap: the direction of tap i + 1 is tap i's turned by the golden angle (its cosine and sine
// below), so a loop pays one rotation per tap instead of a sine and a cosine.
const vec2 kGoldenTurn = vec2(-0.7373688, 0.6754903);
vec2 GoldenTurn(vec2 d) {
    return vec2(d.x * kGoldenTurn.x - d.y * kGoldenTurn.y, d.x * kGoldenTurn.y + d.y * kGoldenTurn.x);
}

// Whether the map's depth sd lies in front of the receiver at shadow map position uv. The receiver is its plane
// through luv with gradient `grad`, the step limited to sqrt(slope2) per UV so the derivatives of a silhouette pixel
// cannot throw the plane across the map: luv.z + clamp(t, -lim, lim) - bias > sd, with the limit compared in squares,
// so no square root is taken per texel.
bool Occludes(vec3 luv, vec2 grad, vec2 uv, float slope2, float bias, float sd) {
    vec2 duv = uv - luv.xy;
    float t = dot(grad, duv);
    float q = sd + bias - luv.z;
    float lim2 = slope2 * dot(duv, duv);
    float q2 = q * q;
    // clamp(t, -lim, lim) > q: always when q is below -lim, never from lim up, else when t > q.
    return (q < 0.0 && q2 > lim2) || ((q < 0.0 || q2 < lim2) && t > q);
}

// The light the translucent surfaces let through to a receiver `recvLin` along the light at shadow map position uv.
// The stored distance has 8 bits, so the surface itself and what lies right behind it (two steps) stay unfiltered.
vec3 TintTap(sampler2D st, vec4 Q, vec4 tile, vec2 uv, float recvLin) {
    vec4 t = texture(st, ShadowAt(uv, tile));
    float behind = (recvLin / Q.w - t.a) * 255.0;
    return mix(vec3(1.0), t.rgb, smoothstep(1.0, 2.5, behind));
}

// A seam line (6.5) has no width, so the derivatives of its shadow map position say nothing about its plane across
// the line, and a flat receiver shadowed part of every gap it filled (a dotted line in the beam). Its steps are taken
// along its face's plane instead (v_seam), from the receiver ps at shadow map position luv; any two steps in the
// plane give the same receiver plane.
void SeamShadowSteps(mat4 M, vec3 ps, vec3 luv, inout vec3 dx, inout vec3 dy) {
    if (v_seam.w < 0.5) return;
    vec3 n = v_seam.xyz;
    vec3 t1 = normalize(cross(n, abs(n.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
    vec3 t2 = cross(n, t1);
    vec4 a = M * vec4(ps + t1 * 8.0, 1.0);
    vec4 b = M * vec4(ps + t2 * 8.0, 1.0);
    if (a.w <= 0.0 || b.w <= 0.0) return;
    dx = a.xyz / a.w * 0.5 + 0.5 - luv;
    dy = b.xyz / b.w * 0.5 + 0.5 - luv;
}

// The per-pixel flashlight's shadow, both styles: percentage-closer soft shadows. A search over the part of the map
// the lens can see around the receiver finds the mean blocker distance; the penumbra then widens with the
// receiver's distance behind the blocker and closes at contact. Both loops walk a Vogel disk turned per pixel by a
// fixed screen-space noise, so the grain does not crawl when the light moves. The compare is in window depth with
// the receiver's own plane, and a bias that is a constant distance along the light (a constant window-depth bias
// grows with the square of the distance and detaches far shadows from their casters). The taps follow
// shadow_filter (prog - 1): 6 + 8, 12 + 20, 16 + 32. rgb: the light that arrives. The layer: its depth sm and
// transmittance st, matrix M, inputs P and Q (as u_shadowP, u_shadowQ) and its place in the textures (ShadowAt).
vec3 ShadowOf(sampler2D sm, sampler2D st, mat4 M, vec4 P, vec4 Q, float prog, vec4 tile, vec3 p, vec3 L, float d) {
    vec3 ps = p + L * (P.y * d);
    vec4 lp = M * vec4(ps, 1.0);
    if (lp.w <= 0.0) return vec3(1.0);
    vec3 luv = lp.xyz / lp.w * 0.5 + 0.5;
    if (luv.x <= 0.0 || luv.x >= 1.0 || luv.y <= 0.0 || luv.y >= 1.0 || luv.z >= 1.0) return vec3(1.0);
    vec3 dx = dFdx(luv);
    vec3 dy = dFdy(luv);
    SeamShadowSteps(M, ps, luv, dx, dy);
    float det = dx.x * dy.y - dx.y * dy.x;
    vec2 grad = vec2(0.0);
    if (abs(det) > 1e-12) grad = vec2(dx.z * dy.y - dy.z * dx.y, dy.z * dx.x - dx.z * dy.x) / det;

    float zn = Q.z;
    float recv = max(lp.w, zn);
    // The projection's scale: half the map spans recv / scale view units at the receiver.
    float scale = length(vec3(M[0][0], M[1][0], M[2][0]));
    float lens = 0.5 * scale * kLightRadius;
    // d(window depth) / d(distance) at the receiver.
    float perUnit = zn / (recv * recv);
    // One view unit plus half a percent of the distance at the default shadow_bias (console shadowbias scales it).
    float bias = perUnit * (1.0 + 0.005 * recv) * (P.x / 0.0018);
    float slope = 12.0 * recv * perUnit / max(scale, 1e-4);
    float texel = Q.x;
    int quality = clamp(int(prog + 0.5) - 1, 0, 2);
    int searchTaps = (quality == 0) ? 6 : ((quality == 1) ? 12 : 16);
    int filterTaps = (quality == 0) ? 8 : ((quality == 1) ? 20 : 32);
    float rot = 6.2831853 * fract(52.9829189 * fract(dot(fragCoordGL(), vec2(0.06711056, 0.00583715))));

    float searchUv = clamp(lens * (recv - zn) / (recv * zn), 2.0 * texel, kMaxPenumbraUv);
    float slope2 = slope * slope;
    vec2 dir0 = vec2(cos(rot), sin(rot));
    vec2 dir = dir0;
    float blockers = 0.0, blockerSum = 0.0;
    for (int i = 0; i < searchTaps; i++) {
        vec2 o = sqrt((float(i) + 0.5) / float(searchTaps)) * dir;
        dir = GoldenTurn(dir);
        vec2 uv = (floor((luv.xy + o * searchUv) / texel) + 0.5) * texel;
        float sd = texture(sm, ShadowAt(uv, tile)).r;
        if (Occludes(luv, grad, uv, slope2, bias, sd)) {
            blockerSum += shLinDepth(sd, Q);
            blockers += 1.0;
        }
    }
    // Translucent surfaces: their own penumbra, from the nearest one's distance at the receiver's texel.
    float glass = texture(st, ShadowAt(luv.xy, tile)).a * Q.w;
    float tintUv = clamp(lens * max(recv - glass, 0.0) / (recv * max(glass, zn)), texel, kMaxPenumbraUv);
    int tintTaps = (quality == 0) ? 4 : 8;
    vec3 tint = vec3(0.0);
    dir = dir0;
    for (int i = 0; i < tintTaps; i++) {
        tint += TintTap(st, Q, tile, luv.xy + sqrt((float(i) + 0.5) / float(tintTaps)) * dir * tintUv, recv);
        dir = GoldenTurn(dir);
    }
    tint = mix(vec3(1.0), tint / float(tintTaps), P.z);
    if (blockers < 0.5) return tint;

    float blocker = clamp(blockerSum / blockers, zn, recv);
    float filterUv = clamp(lens * (recv - blocker) / (recv * blocker), 1.25 * texel, kMaxPenumbraUv);
    float occ = 0.0;
    dir = dir0;
    for (int i = 0; i < filterTaps; i++) {
        // Each tap is a bilinear compare of four texels, so an edge is smooth below the tap spacing too. SPIR-V
        // fetches them with one gather at the corner they share (w, z, x, y: the texels at +0,0, +1,0, +0,1, +1,1).
        vec2 tp = (luv.xy + sqrt((float(i) + 0.5) / float(filterTaps)) * dir * filterUv) / texel - 0.5;
        dir = GoldenTurn(dir);
        vec2 base = floor(tp);
        vec2 fr = tp - base;
        vec2 uv0 = (base + 0.5) * texel;
        vec2 uv1 = uv0 + texel;
#ifdef SH_RHI_VULKAN
        vec4 g = textureGather(sm, ShadowAt((base + 1.0) * texel, tile), 0);
#else
        vec4 g = vec4(texture(sm, ShadowAt(vec2(uv0.x, uv1.y), tile)).r, texture(sm, ShadowAt(uv1, tile)).r,
                      texture(sm, ShadowAt(vec2(uv1.x, uv0.y), tile)).r, texture(sm, ShadowAt(uv0, tile)).r);
#endif
        if (Occludes(luv, grad, uv0, slope2, bias, g.w)) occ += (1.0 - fr.x) * (1.0 - fr.y);
        if (Occludes(luv, grad, vec2(uv1.x, uv0.y), slope2, bias, g.z)) occ += fr.x * (1.0 - fr.y);
        if (Occludes(luv, grad, vec2(uv0.x, uv1.y), slope2, bias, g.x)) occ += (1.0 - fr.x) * fr.y;
        if (Occludes(luv, grad, uv1, slope2, bias, g.y)) occ += fr.x * fr.y;
    }
    return tint * (1.0 - P.z * (occ / float(filterTaps)));
}

// The frame's own map, which fills its textures.
const vec4 kWholeMap = vec4(0.0, 1.0, -1e30, 1e30);
vec3 FlashlightShadow(vec3 p, vec3 L, float d) {
    return ShadowOf(s_shadow, s_shadowTint, u_shadowMatrix, u_shadowP, u_shadowQ, u_prog.w, kWholeMap, p, L, d);
}

#ifdef SH_SCENE_QUAD
// The pixel's place in its 2x2 quad: the quads of a fragment shader are aligned to even window coordinates.
int QuadLane() {
    ivec2 f = ivec2(gl_FragCoord.xy);
    return (f.x & 1) | ((f.y & 1) << 1);
}
// The values of the neighbours beside and below or above in the quad.
#ifdef SH_SCENE_QUAD_DERIV
// The difference of the two pixels of a row (a column) is its fine derivative. Whole numbers come back exact, so the
// counts and the masks the branches depend on are the same in the four pixels, as with the operations.
#define SH_QUAD_SWAPS(T) \
    T QuadSwapH(T x) { T d = dFdxFine(x); return (int(gl_FragCoord.x) & 1) == 0 ? x + d : x - d; } \
    T QuadSwapV(T x) { T d = dFdyFine(x); return (int(gl_FragCoord.y) & 1) == 0 ? x + d : x - d; }
SH_QUAD_SWAPS(float)
SH_QUAD_SWAPS(vec2)
SH_QUAD_SWAPS(vec3)
uint QuadSwapH(uint x) {
    vec2 h = QuadSwapH(vec2(float(x & 0xFFFFu), float(x >> 16)));
    return uint(h.x + 0.5) | (uint(h.y + 0.5) << 16);
}
uint QuadSwapV(uint x) {
    vec2 h = QuadSwapV(vec2(float(x & 0xFFFFu), float(x >> 16)));
    return uint(h.x + 0.5) | (uint(h.y + 0.5) << 16);
}
#else
#define QuadSwapH subgroupQuadSwapHorizontal
#define QuadSwapV subgroupQuadSwapVertical
#endif
// Sums over the quad. Every lane adds the same values (in another order of commutative pairs), so the result is the
// same bits in all four and a branch on it stays uniform over the quad.
float QuadSum(float x) {
    x += QuadSwapH(x);
    return x + QuadSwapV(x);
}
vec2 QuadSum(vec2 x) {
    x += QuadSwapH(x);
    return x + QuadSwapV(x);
}
vec3 QuadSum(vec3 x) {
    x += QuadSwapH(x);
    return x + QuadSwapV(x);
}
uint QuadOr(uint x) {
    x |= QuadSwapH(x);
    return x | QuadSwapV(x);
}
bool QuadAny(bool b) { return QuadOr(b ? 1u : 0u) != 0u; }

// The golden angle turned four times: a lane walks every fourth tap of a disk.
const vec2 kGoldenTurn4 = vec2(-0.9847135, -0.1741820);
vec2 GoldenTurn4(vec2 d) {
    return vec2(d.x * kGoldenTurn4.x - d.y * kGoldenTurn4.y, d.x * kGoldenTurn4.y + d.y * kGoldenTurn4.x);
}
// The direction of tap `lane` of a disk whose first tap lies along `dir`: the golden angle turned `lane` times.
vec2 QuadFirstDir(vec2 dir, int lane) {
    vec2 t = lane == 0 ? vec2(1.0, 0.0)
                       : (lane == 1 ? kGoldenTurn : (lane == 2 ? vec2(0.0874258, -0.9961711) : vec2(0.6084389, 0.7936008)));
    return vec2(dir.x * t.x - dir.y * t.y, dir.x * t.y + dir.y * t.x);
}

// FlashlightShadow for a whole quad: each pixel walks every fourth tap of the quad's disks from its own position, the
// counts are pooled, and the four pixels take the one result: the taps of one pixel per quad, a 2x2 box over the
// filter. The quad has 8 + 16 taps (shadow_filter 0), 16 + 32, 16 + 48; those of the search are gathers of four texels,
// those of the filter compares of the sampler, and no disk is wider than its taps cover (kQuadReach): past that a
// phone's coarse map showed the turned disks as hatching. Every pixel of the quad must call it.
// It is one run of arithmetic, without early outs: on an Adreno 610 each branch here cost more than the taps it saved,
// and the same filter with four gathers and their weights in the shader instead of the compares three times as much.
const float kQuadReach = 1.25;  // texels of radius per square root of the filter's taps
vec3 FlashlightShadowQuad(vec3 p, vec3 L, float d) {
    vec4 P = u_shadowP, Q = u_shadowQ;
    float texel = Q.x, zn = Q.z;
    vec3 ps = p + L * (P.y * d);
    vec4 lp = u_shadowMatrix * vec4(ps, 1.0);
    float recv = max(lp.w, zn);
    vec3 luv = lp.xyz / recv * 0.5 + 0.5;
    // The receiver's plane as ShadowOf takes it, in window depth per texel, its slope limited once for the pixel.
    vec3 dx = dFdx(luv);
    vec3 dy = dFdy(luv);
#ifdef SH_SCENE_RASTER_DEPTH
    SeamShadowSteps(u_shadowMatrix, ps, luv, dx, dy);
#endif
    float det = dx.x * dy.y - dx.y * dy.x;
    vec2 grad = abs(det) > 1e-12 ? vec2(dx.z * dy.y - dy.z * dx.y, dy.z * dx.x - dx.z * dy.x) / det : vec2(0.0);
    float perUnit = zn / (recv * recv);
    float slope = 12.0 * recv * perUnit / u_beamK.w;
    grad *= min(1.0, slope * inversesqrt(max(dot(grad, grad), 1e-20))) * texel;
    float depth = luv.z - perUnit * (1.0 + 0.005 * recv) * (P.x / 0.0018);
    vec2 at = luv.xy / texel - 0.5;

    int quality = SH_HAS(SH_SMOOTH) ? clamp(int(u_prog.w + 0.5) - 1, 0, 2) : 0;
    int searchTaps = (quality == 0) ? 8 : 16;
    int filterTaps = (quality == 0) ? 16 : ((quality == 1) ? 32 : 48);
    float rot = 6.2831853 * fract(52.9829189 * fract(dot(fragCoordGL(), vec2(0.06711056, 0.00583715))));
    int lane = QuadLane();
    vec2 dir0 = QuadFirstDir(vec2(cos(rot), sin(rot)), lane);
    float first = float(lane) + 0.5;  // the pixel's first tap, then every fourth

    // The lens as the receiver sees it through a blocker at distance b: lens * (1 / b - 1 / recv), here in texels.
    float lens = 0.5 * u_beamK.w * kLightRadius / texel;
    float reach = min(kQuadReach * sqrt(float(filterTaps)), kMaxPenumbraUv / texel);
    float search = clamp(lens * (recv - zn) / (recv * zn), 2.0, max(reach, 2.0));
    vec4 corner = depth + vec4(grad.y, grad.x + grad.y, grad.x, 0.0);  // at the texels of a gather placed at `at`
    vec2 found = vec2(0.0);  // the blocking texels and the sum of their window depths
    vec2 dir = dir0;
    for (int i = 0; i < searchTaps; i += 4) {
        vec2 base = floor(at + sqrt((float(i) + first) / float(searchTaps)) * search * dir);
        vec4 depths = textureGather(s_shadow, (base + 1.0) * texel, 0);
        vec4 hit = vec4(greaterThan(corner + dot(grad, base - at), depths));
        found += vec2(dot(hit, vec4(1.0)), dot(hit, depths));
        dir = GoldenTurn4(dir);
    }
    found = QuadSum(found);
    // 1 / b is linear in the window depth, so the mean depth of the blockers gives the mean of the penumbra.
    float blocker = clamp(shLinDepth(found.y / max(found.x, 1.0), Q), zn, recv);
    float radius = found.x < 0.5 ? 1.25 : clamp(lens * (recv - blocker) / (recv * blocker), 1.25, max(reach, 1.25));
    float front = depth - abs(grad.x) - abs(grad.y);  // as in FlashlightShadowQuick
    float lit = 0.0;
    dir = dir0;
    for (int i = 0; i < filterTaps; i += 4) {
        vec2 o = sqrt((float(i) + first) / float(filterTaps)) * radius * dir;
        lit += textureLod(s_shadowCompare, vec3(luv.xy + o * texel, front + dot(grad, o)), 0.0);
        dir = GoldenTurn4(dir);
    }
    vec3 light = vec3(1.0 - P.z * (1.0 - QuadSum(lit) / float(filterTaps)));
    if (SH_HAS(SH_TINT)) {
        int tintTaps = (quality == 0) ? 4 : 8;
        float glass = textureLod(s_shadowTint, luv.xy, 0.0).a * Q.w;
        float wide = clamp(lens * texel * max(recv - glass, 0.0) / (recv * max(glass, zn)), texel, kMaxPenumbraUv);
        vec3 tint = vec3(0.0);
        dir = dir0;
        for (int i = 0; i < tintTaps; i += 4) {
            tint += TintTap(s_shadowTint, Q, kWholeMap, luv.xy + sqrt((float(i) + first) / float(tintTaps)) * dir * wide,
                            recv);
            dir = GoldenTurn4(dir);
        }
        light *= mix(vec3(1.0), QuadSum(tint) / float(tintTaps), P.z);
    }
    bool inside = lp.w > 0.0 && all(lessThan(abs(luv.xy - 0.5), vec2(0.5))) && luv.z < 1.0;
    return inside ? light : vec3(1.0);
}
// The same at the cheapest shadow_filter, 8 + 16 taps for the quad, each pixel's taps written out: a loop with its
// square roots took an Adreno 610 a fifth longer for the whole frame. The translucent casters' tint is one tap.
vec3 FlashlightShadowQuick(vec3 p, vec3 L, float d) {
    vec4 P = u_shadowP, Q = u_shadowQ;
    vec4 lp = u_shadowMatrix * vec4(p + L * (P.y * d), 1.0);
    float recv = max(lp.w, Q.z);
    vec3 luv = lp.xyz / recv * 0.5 + 0.5;
    vec3 dx = dFdx(luv);
    vec3 dy = dFdy(luv);
#ifdef SH_SCENE_RASTER_DEPTH
    SeamShadowSteps(u_shadowMatrix, p + L * (P.y * d), luv, dx, dy);
#endif
    float det = dx.x * dy.y - dx.y * dy.x;
    vec2 grad = abs(det) > 1e-12 ? vec2(dx.z * dy.y - dy.z * dx.y, dy.z * dx.x - dx.z * dy.x) / det : vec2(0.0);
    float perUnit = Q.z / (recv * recv);
    grad *= min(1.0, 12.0 * recv * perUnit / u_beamK.w * inversesqrt(max(dot(grad, grad), 1e-20))) * Q.x;
    float depth = luv.z - perUnit * (1.0 + 0.005 * recv) * (P.x / 0.0018);
    vec4 corner = depth + vec4(grad.y, grad.x + grad.y, grad.x, 0.0);
    vec2 at = luv.xy / Q.x - 0.5;
    float rot = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec2 dir = QuadFirstDir(vec2(cos(rot), sin(rot)), QuadLane());

    float lens = 0.5 * u_beamK.w * kLightRadius / Q.x;
    float reach = max(min(kQuadReach * 4.0, kMaxPenumbraUv / Q.x), 2.0);
    float search = clamp(lens * (recv - Q.z) / (recv * Q.z), 2.0, reach);
    vec2 base = floor(at + dir * (0.45 * search));
    vec4 depths = textureGather(s_shadow, (base + 1.0) * Q.x, 0);
    vec4 hit = vec4(greaterThan(corner + dot(grad, base - at), depths));
    vec2 found = vec2(dot(hit, vec4(1.0)), dot(hit, depths));
    base = floor(at + vec2(-dir.y, dir.x) * (0.95 * search));
    depths = textureGather(s_shadow, (base + 1.0) * Q.x, 0);
    hit = vec4(greaterThan(corner + dot(grad, base - at), depths));
    found = QuadSum(found + vec2(dot(hit, vec4(1.0)), dot(hit, depths)));
    float blocker = clamp(shLinDepth(found.y / max(found.x, 1.0), Q), Q.z, recv);
    // Where the search missed every blocker the filter keeps its narrowest: at the widest it found the ledges around,
    // and light without a filter left bright specks along the edge of a shadow.
    float radius = found.x < 0.5 ? 1.25 : clamp(lens * (recv - blocker) / (recv * blocker), 1.25, reach);

    // A compare takes one reference for its four texels, which lie up to a texel nearer along a sloped plane.
    float front = depth - abs(grad.x) - abs(grad.y);
    const float kRing[4] = float[4](0.35, 0.6, 0.8, 0.97);
    float lit = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec2 o = dir * (kRing[i] * radius);
        lit += textureLod(s_shadowCompare, vec3(luv.xy + o * Q.x, front + dot(grad, o)), 0.0);
        dir = GoldenTurn4(dir);
    }
    vec3 light = vec3(1.0 - P.z * (1.0 - QuadSum(lit) * 0.0625));
    if (SH_HAS(SH_TINT)) light *= mix(vec3(1.0), TintTap(s_shadowTint, Q, kWholeMap, luv.xy, recv), P.z);
    bool inside = lp.w > 0.0 && all(lessThan(abs(luv.xy - 0.5), vec2(0.5))) && luv.z < 1.0;
    return inside ? light : vec3(1.0);
}
vec3 FlashlightShadowPhone(vec3 p, vec3 L, float d) {
    if (SH_HAS(SH_SMOOTH) && u_prog.w > 1.5) return FlashlightShadowQuad(p, L, d);
    return FlashlightShadowQuick(p, L, d);
}
#endif

// The Modern flashlight: a soft spotlight. The cone's edge eases over the whole penumbra between the outer and the
// inner cosine (smootherstep) with a faint spill past the outer edge, so no ring is visible; the beam falls off with
// the inverse square of the distance, windowed to zero at the range; a wrapped Lambert term turns the surfaces to it
// without the hard terminator of a plain N.L on flat-shaded faces.
float ModernCone(float c, float outer, float inner) {
    float t = clamp((c - outer) / max(inner - outer, 1e-4), 0.0, 1.0);
    float cone = t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
    return cone + 0.06 * smoothstep(outer - 0.2, outer, c) * (1.0 - cone);
}

float ModernFalloff(float d, float range) {
    float r0 = 0.4 * range;
    float x = d / max(range, 1.0);
    float window = clamp(1.0 - x * x * x * x, 0.0, 1.0);
    return window * window / (1.0 + (d * d) / (r0 * r0));
}

float ModernTurn(float nl) { return 0.1 + 0.9 * max((nl + 0.3) / 1.3, 0.0); }

// The fog of a stretch of `d` view units, as the surface shading takes it (rt_trace.comp FogAt).
float FogAlong(float d) { return u_fogRampP.x > 0.5 ? clamp(FogAmountAtZ(d) * u_fog.a, 0.0, 1.0) : 0.0; }

// What the falling flakes leave of a light reaching p along unit L from `dist` away (0: the sun). `spread` is the
// emitter's radius over its distance (the sun: its angular radius), so a flake's shadow is the light's cone at the
// flake: sharp close to the receiver, wider and fainter further up. Only ever darkens, by the flake's opacity.
void FlakeStep(int i, vec3 p, vec3 L, float dist, float spread, inout float vis) {
    vec4 f = u_flakes[i];
    vec3 c = f.xyz - p;
    float t = dot(c, L);
    if (t <= f.w || (dist > 0.0 && t >= dist)) return;
    float cone = max(spread * t, 0.5);
    float reach = cone + f.w;
    float e2 = dot(c, c) - t * t;
    if (e2 >= reach * reach) return;
    float cover = min(1.0, (f.w * f.w) / (cone * cone));
    float k = 1.0 - smoothstep(abs(cone - f.w), reach, sqrt(max(e2, 0.0)));
    vis *= 1.0 - u_sunMap.z * cover * k;
}

float FlakeShadow(vec3 p, vec3 L, float dist, float spread) {
    float vis = 1.0;
    int n = int(u_lInfo.w + 0.5);
    for (int i = 0; i < n; ++i) FlakeStep(i, p, L, dist, spread, vis);
    return vis;
}

// The sun's flake shadow through the grid: only the flakes listed for p's cell are tried, in the same order, and every
// flake left out is one whose shadow cannot reach p (the grid keeps a margin for rounding), so the product is the
// one of FlakeShadow. A point outside the grid lies in no flake's shadow; one too far from the eye or too far below
// the flakes along the light takes them all.
float FlakeShadowSun(vec3 p, vec3 L, float spread) {
    if (u_flakeGrid.w < 0.5 || dot(p, p) > u_flakeU.w || dot(p, L) < u_flakeV.w) return FlakeShadow(p, L, 0.0, spread);
    vec2 g = (vec2(dot(p, u_flakeU.xyz), dot(p, u_flakeV.xyz)) - u_flakeGrid.xy) * u_flakeGrid.z;
    if (g.x < 0.0 || g.y < 0.0 || g.x >= 16.0 || g.y >= 16.0) return 1.0;
    int cell = int(g.y) * 16 + int(g.x);
    vec4 entry = u_flakeCells[cell / 2];
    vec2 range = (cell % 2 == 0) ? entry.xy : entry.zw;
    int first = int(range.x + 0.5);
    int count = int(range.y + 0.5);
    float vis = 1.0;
    for (int k = first; k < first + count; ++k) {
        vec4 four = u_flakeList[k / 4];
        int c = k % 4;
        float idx = (c == 0) ? four.x : ((c == 1) ? four.y : ((c == 2) ? four.z : four.w));
        FlakeStep(int(idx + 0.5), p, L, 0.0, spread, vis);
    }
    return vis;
}

// The sun's shadow map at p (facing N): a rotated disc of u_lShadow.y compares (12, 6 at the cheapest shadow_filter),
// 1.5 texels wide; the receiver moves off its
// surface along the normal by more texels the more it slopes away from the sun. Alpha holes of fences and leaves
// were never written, so light passes them.
float SunShadow(vec3 p, vec3 N, float nl, float rot) {
    float slope = sqrt(max(1.0 - nl * nl, 0.0)) / max(nl, 0.2);
    vec3 q = p + N * (u_sunDir.w * (1.0 + slope));
    vec3 c = (u_sunMatrix * vec4(q, 1.0)).xyz * 0.5 + 0.5;
    if (c.x <= 0.0 || c.x >= 1.0 || c.y <= 0.0 || c.y >= 1.0 || c.z >= 1.0) return 1.0;
    float bias = 2.0 / max(u_sunMap.y, 1.0);
    float r = 1.5 / max(u_sunMap.x, 1.0);
    float lit = 0.0;
    int taps = int(u_lShadow.y + 0.5);
    vec2 dir = vec2(cos(rot), sin(rot));
    for (int i = 0; i < taps; ++i) {
        lit += c.z - bias <= texture(s_sunShadow, c.xy + sqrt((float(i) + 0.5) / float(taps)) * dir * r).r ? 1.0 : 0.0;
        dir = GoldenTurn(dir);
    }
    return lit / float(taps);
}

// The map's lights and the sun on the surface without ray tracing (map_lights): the same unshadowed light as the
// ray tracer's (colour, a spot's cone, the modern beam's windowed falloff, the fog of the way from the light; the sun
// fades with the fog between the eye and the point), Lambert, times the caller's albedo. The sun takes its shadow
// map and the flakes' term; one map light may take the flashlight's shadow map while the flashlight is off (a held
// flame, lights.json "shadow_map"); the others are unshadowed.
// Light i at lp (u_lPos[i]) on p, added to sum; out of reach or facing away it is rejected before the square root and
// the fog.
void MapLight(int i, vec4 lp, vec3 p, vec3 N, int shadowed, vec3 held, inout vec3 sum) {
    vec3 d = lp.xyz - p;
    float d2 = dot(d, d);
    if (d2 >= lp.w * lp.w || dot(N, d) <= 0.0) return;
    float dist = sqrt(d2);
    vec3 l = d / max(dist, 1e-4);
    float nl = dot(N, l);
    if (dist >= lp.w || nl <= 0.0) return;
    float f = ModernFalloff(dist, lp.w);
    if (dot(u_lDir[i].xyz, u_lDir[i].xyz) > 0.5) f *= smoothstep(u_lDir[i].w, u_lColor[i].w, dot(-l, u_lDir[i].xyz));
    sum += u_lColor[i].rgb * (f * nl * (1.0 - FogAlong(dist))) * (i == shadowed ? held : vec3(1.0));
}

// Without the sun's shadow map: the way from p towards the sun (unit l) meets a roof the cells do not draw, so the
// sun does not reach p (the ray tracer's UnderCeiling). The map takes the roofs as casters itself.
bool SunUnderRoof(vec3 p, vec3 l) {
    for (int i = 0; i < int(u_lShadow.z + 0.5); ++i) {
        vec3 c = u_ceilings[3 * i].xyz, e1 = u_ceilings[3 * i + 1].xyz, e2 = u_ceilings[3 * i + 2].xyz;
        vec3 nrm = cross(e1, e2);
        float dn = dot(l, nrm);
        if (abs(dn) < 1e-12) continue;
        float t = dot(c - p, nrm) / dn;
        if (t <= 0.0) continue;
        vec3 q = p + l * t - c;
        float u = dot(q, e1) / dot(e1, e1), v = dot(q, e2) / dot(e2, e2);
        if (u >= 0.0 && u <= 1.0 && v >= 0.0 && v <= 1.0) return true;
    }
    return false;
}

vec3 MapLights(vec3 p, vec3 N) {
    vec3 sum = vec3(0.0);
    int count = int(u_lInfo.x + 0.5);
    // Before the loop: the filter's derivatives need every pixel of the quad to take it.
    int shadowed = int(u_lShadow.x + 0.5) - 1;
    vec3 held = vec3(1.0);
    if (shadowed >= 0 && u_prog.w > 0.5) {
        vec3 d = u_lPos[shadowed].xyz - p;
        float dist = length(d);
        if (dist < u_lPos[shadowed].w) held = FlashlightShadow(p, d / max(dist, 1e-4), dist);
    }
    // Only the lights whose reach touches this pixel's tile and the draw's box; every other one would fail the range
    // test below.
    vec2 ndc = u_wProj.xy * (p.xy / p.z) + u_wProj.zw;
    ivec2 tc = clamp(ivec2(floor((ndc * 0.5 + 0.5) * vec2(16.0, 8.0))), ivec2(0), ivec2(15, 7));
    int tile = tc.y * 16 + tc.x;
    uint mask = u_lTiles[tile >> 2][tile & 3] & (uint(u_mat2.y) | (uint(u_mat2.z) << 16));
    // Four lights at a time: their positions are loaded together, so the loads' latency is paid once per group. The
    // sum keeps the order of the lights.
    for (int g = 0; g < count; g += 4) {
        uint gm = (mask >> uint(g)) & 15u;
        if (gm == 0u) continue;
        vec4 a = u_lPos[g], b = u_lPos[g + 1], c = u_lPos[g + 2], e = u_lPos[g + 3];
        if ((gm & 1u) != 0u) MapLight(g, a, p, N, shadowed, held, sum);
        if ((gm & 2u) != 0u) MapLight(g + 1, b, p, N, shadowed, held, sum);
        if ((gm & 4u) != 0u) MapLight(g + 2, c, p, N, shadowed, held, sum);
        if ((gm & 8u) != 0u) MapLight(g + 3, e, p, N, shadowed, held, sum);
    }
    if (u_lInfo.y > 0.5) {
        vec3 l = -normalize(u_sunDir.xyz);
        float nl = dot(N, l);
        if (nl > 0.0) {
            vec3 c = u_sunColor.rgb * (nl * (1.0 - FogAlong(length(p))));
            if (u_lInfo.z > 0.5) {
                float rot = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
                c *= SunShadow(p, N, nl, rot);
            } else if (SunUnderRoof(p, l)) {
                c = vec3(0.0);
            }
            if (u_lInfo.w > 0.5) c *= FlakeShadowSun(p, l, u_sunColor.w);
            sum += c;
        }
    }
    return sum;
}

#ifdef SH_SCENE_QUAD
// SunShadow for a whole quad: the quad's taps (u_lShadow.y rounded up to a multiple of four, at least eight) are
// shared out as in FlashlightShadowQuad. Every pixel of the quad must call it.
float SunShadowQuad(vec3 p, vec3 N, float nl, float rot) {
    int lane = QuadLane();
    float slope = sqrt(max(1.0 - nl * nl, 0.0)) / max(nl, 0.2);
    vec3 q = p + N * (u_sunDir.w * (1.0 + slope));
    vec3 c = (u_sunMatrix * vec4(q, 1.0)).xyz * 0.5 + 0.5;
    bool inside = c.x > 0.0 && c.x < 1.0 && c.y > 0.0 && c.y < 1.0 && c.z < 1.0;
    int taps = max((int(u_lShadow.y + 0.5) + 3) / 4 * 4, 8);
    float lit = 0.0;
    if (inside) {
        float bias = 2.0 / max(u_sunMap.y, 1.0);
        float r = 1.5 / max(u_sunMap.x, 1.0);
        vec2 dir = QuadFirstDir(vec2(cos(rot), sin(rot)), lane);
        for (int i = lane; i < taps; i += 4) {
            vec2 uv = c.xy + sqrt((float(i) + 0.5) / float(taps)) * dir * r;
            lit += c.z - bias <= texture(s_sunShadow, uv).r ? 1.0 : 0.0;
            dir = GoldenTurn4(dir);
        }
    } else {
        lit = float(taps / 4);
    }
    return QuadSum(lit) / float(taps);
}

// MapLights for a whole quad: the lights that can reach any of its pixels are shared out over its four pixels, each
// evaluates its share at its own position, and the sum is pooled, so a quad pays about a quarter of the lights and its
// four pixels take one light (the map lights at half resolution, the albedo still per pixel). The sun's own term stays
// per pixel, its shadow map taps are shared. Every pixel of the quad must call it.
vec3 MapLightsQuad(vec3 p, vec3 N, bool want) {
    int lane = QuadLane();
    vec3 sum = vec3(0.0);
    int count = SH_HAS(SH_LIGHTS) ? int(u_lInfo.x + 0.5) : 0;
    int shadowed = SH_HAS(SH_HELD) ? int(u_lShadow.x + 0.5) - 1 : -1;
    vec3 held = vec3(1.0);
    if (shadowed >= 0 && u_prog.w > 0.5) {
        vec3 d = u_lPos[shadowed].xyz - p;
        float dist = length(d);
        if (QuadAny(want && dist < u_lPos[shadowed].w)) held = FlashlightShadowPhone(p, d / max(dist, 1e-4), dist);
    }
    if (count > 0) {
        vec2 ndc = u_wProj.xy * (p.xy / p.z) + u_wProj.zw;
        ivec2 tc = clamp(ivec2(floor((ndc * 0.5 + 0.5) * vec2(16.0, 8.0))), ivec2(0), ivec2(15, 7));
        int tile = tc.y * 16 + tc.x;
        uint mask = want ? (u_lTiles[tile >> 2][tile & 3] & (uint(u_mat2.y) | (uint(u_mat2.z) << 16))) : 0u;
        int groups = (count + 3) / 4 * 4;
        if (groups < 32) mask &= (1u << uint(groups)) - 1u;
        // Light i goes to the pixel i % 4 of the quad: each pixel walks its own quarter of the mask.
        uint mine = QuadOr(mask) & (0x11111111u << uint(lane));
        while (mine != 0u) {
            int i = findLSB(mine);
            mine &= mine - 1u;
            MapLight(i, u_lPos[i], p, N, shadowed, held, sum);
        }
        sum = QuadSum(sum);
    }
    if (SH_HAS(SH_SUN) && u_lInfo.y > 0.5) {
        vec3 l = -normalize(u_sunDir.xyz);
        float nl = dot(N, l);
        float vis = 1.0;
        if (u_lInfo.z > 0.5 && QuadAny(want && nl > 0.0)) {
            float rot = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
            vis = SunShadowQuad(p, N, nl, rot);
        } else if (u_lInfo.z < 0.5 && nl > 0.0 && SunUnderRoof(p, l)) {
            vis = 0.0;
        }
        if (nl > 0.0) {
            vec3 c = u_sunColor.rgb * (nl * (1.0 - FogAlong(length(p)))) * vis;
            if (SH_HAS(SH_FLAKES) && u_lInfo.w > 0.5) c *= FlakeShadowSun(p, l, u_sunColor.w);
            sum += c;
        }
    }
    return sum;
}
#endif

vec4 TexelAt(ivec2 t, ivec2 size, int level) {
    return texelFetch(s_tex, clamp(t, ivec2(0), size - 1), level);
}

// The texture as the PS1 polygon shows it. Map cells carry their triangle's UV box: their UVs are PS1 texel coordinates
// + 0.5, the PS1 shows texels lo .. hi - 1 of the box (texel hi lies on the far edge and is never drawn), and nothing
// outside it may be read, or the next cell of the atlas shows as a light seam along the edge. Filtering weighs the
// four taps by alpha class like the PS1 path's coverage filter: transparent texels give no colour, the cut-out edge
// stays where nearest sampling puts it, and the STP class is the weighted majority, so the edge of a solid cut-out is
// never blended into an additive band (the light rims of blood pools and blinds).
vec4 SampleLevel(int level, bool linear) {
    ivec2 isz = textureSize(s_tex, level);
    vec2 size = vec2(isz);
    bool boxed = v_box.z >= v_box.x;
    vec2 q = v_uv * size;
    vec2 lo = vec2(0.0), hi = vec2(0.0);
    if (boxed) {
        q -= 0.5;
        lo = floor(v_box.xy * size);
        hi = max(lo, floor(v_box.zw * size) - 1.0);
    }
    if (!linear) {
        if (!boxed) {
            if (level == 0) return texture(s_tex, v_uv);
            ivec2 t = ivec2(floor(v_uv * size));
            return texelFetch(s_tex, ((t % isz) + isz) % isz, level);  // the sampler repeats
        }
        return TexelAt(ivec2(clamp(floor(q), lo, hi)), isz, level);
    }
    if (boxed) q = clamp(q, lo + 0.5, hi + 0.5);
    vec2 p = q - 0.5;
    vec2 f = fract(p);
    ivec2 b = ivec2(floor(p));
#ifdef SH_SCENE_QUAD
    // Phones: where none of the four texels is transparent the weighted mean is the plain bilinear one, which the
    // sampler gives in one fetch (its weights have 8 bits); the alpha classes come from one gather.
    if (level == 0 && all(greaterThanEqual(b, ivec2(0))) && all(lessThan(b + 1, isz))) {
        vec2 uv = (vec2(b) + 1.0) / size;
        vec4 ga = textureGather(s_tex, uv, 3);  // w: +0,+0, z: +1,+0, x: +0,+1, y: +1,+1
        if (all(greaterThan(ga, vec4(0.0)))) {
            vec4 w4 = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
            float stpw = dot(w4, vec4(lessThan(ga, vec4(0.75))));
            return vec4(textureLod(s_tex, (p + 0.5) / size, 0.0).rgb, stpw * 2.0 > 1.0 ? 0.5 : 1.0);
        }
    }
#endif
    vec3 rgb = vec3(0.0);
    float cov = 0.0, stpw = 0.0;
    for (int i = 0; i < 4; i++) {
        ivec2 o = ivec2(i & 1, i >> 1);
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        // A picture without a box repeats (a mod's own material laid over a wall), as the nearest path's does.
        vec4 c = boxed ? TexelAt(b + o, isz, level) : texelFetch(s_tex, (((b + o) % isz) + isz) % isz, level);
        if (c.a > 0.0) {
            rgb += c.rgb * w;
            cov += w;
            if (c.a < 0.75) stpw += w;
        }
    }
    if (cov < 0.5) return vec4(0.0);
    return vec4(rgb / cov, (stpw * 2.0 > cov) ? 0.5 : 1.0);
}

// A texture with one level (every texture but an upscaled one, texture_upscale) is the level as it is. An upscaled
// one is minified at a distance: the level comes from the screen footprint of a texel of level 0, each level is
// filtered as above (its box scaled with it, so no neighbouring cell of the atlas is read), and two levels blend
// for the linear filters. Alpha keeps its classes: it is the nearer level's.
vec4 SampleTexture() {
    bool linear = SH_HAS(SH_LINEAR) && u_modes.z > 0.5;
    int levels = SH_HAS(SH_MIPS) ? int(u_mat2.x + 0.5) : 1;
    if (levels <= 1) return SampleLevel(0, linear);
    vec2 t0 = v_uv * vec2(textureSize(s_tex, 0));
    vec2 dx = dFdx(t0), dy = dFdy(t0);
    float lod = clamp(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)), 0.0, float(levels - 1));
    if (!linear) return SampleLevel(int(lod + 0.5), false);
    int l0 = int(floor(lod));
    float f = lod - float(l0);
    vec4 a = SampleLevel(l0, true);
    if (f < 1.0 / 64.0 || l0 + 1 >= levels) return a;
    vec4 b = SampleLevel(l0 + 1, true);
    vec3 rgb = a.a == 0.0 ? b.rgb : (b.a == 0.0 ? a.rgb : mix(a.rgb, b.rgb, f));
    return vec4(rgb, f < 0.5 ? a.a : b.a);
}

// The original water's texel here: the picture's colour word under the texel (u, v) of the page (0 is a hole; STP
// texels are the class 0.5, as SampleTexture's).
vec4 OriginalWaterTexel() {
    vec2 q = v_uv * 256.0;
    vec2 lo = vec2(0.0);
    if (v_box.z >= v_box.x) {
        lo = floor(v_box.xy * 256.0);
        q = clamp(q, lo, max(lo, floor(v_box.zw * 256.0) - 1.0));
    }
    // A finer picture than the console's: more of its texels over the polygon, from the polygon's first texel.
    ivec2 t = ivec2(floor(lo + (q - lo) * u_owLook.x));
    int at = ((t.y - int(u_owInfo.z)) & 31) * 32 + ((t.x - int(u_owInfo.y)) & 31);
    uint c = (u_owWords[at >> 3][(at >> 1) & 3] >> (16u * uint(at & 1))) & 0xFFFFu;
    if (c == 0u) return vec4(0.0);
    vec3 v5 = vec3(float(c & 31u), float((c >> 5) & 31u), float((c >> 10) & 31u));
    return vec4((v5 * 8.0 + floor(v5 / 4.0)) / 255.0, (c & 0x8000u) != 0u ? 0.5 : 1.0);
}

// The mirrored picture around uv: three taps over the blur radius.
vec3 Mirrored(vec2 uv) {
    vec3 s = texture(s_reflect, uv - vec2(0.0, u_wBlur.y)).rgb;
    s += texture(s_reflect, uv + vec2(0.87 * u_wBlur.x, 0.5 * u_wBlur.y)).rgb;
    s += texture(s_reflect, uv + vec2(-0.87 * u_wBlur.x, 0.5 * u_wBlur.y)).rgb;
    return s * (1.0 / 3.0);
}

// The surface's unit normal at view position p, facing the eye: the plane of the pixel's own triangle, or for a seam
// line (6.5), which has no width to take it from, its face's normal; the line then shades as the face beside the gap
// does instead of losing the light that depends on the normal (a dark dotted line over a lit floor).
vec3 SurfaceNormal(vec3 p) {
    vec3 fn = cross(dFdx(p), dFdy(p));
    float nl = length(fn);
    vec3 N = (nl > 1e-9) ? fn / nl : vec3(0.0, 0.0, -1.0);
#if !defined(SH_SCENE_QUAD) || defined(SH_SCENE_RASTER_DEPTH)
    if (v_seam.w > 0.5) N = v_seam.xyz;
#endif
    if (dot(N, p) > 0.0) N = -N;
    return N;
}

// scene.vert's point light rule (SceneVertexColor, mode 1) at the pixel p with the rule's normal n: the colour a vertex
// here would get. The rule is far from linear over a large face (the ground behind the lamp, a wall the beam's edge
// crosses), so interpolated from the corners it moves by triangles as the lamp does; its terms are continuous here,
// without the rounding to whole steps.
vec3 LampShade(float inten) {
    if (u_lampTint.w > 0.5) return min(u_lampTint.rgb * inten / 128.0, vec3(255.0)) / 128.0;
    // The rule's step at 8 (black below it) over one unit of intensity.
    return mix(u_lampFar.rgb, u_lampTint.rgb, inten * 32.0 / 4096.0) * clamp(inten - 7.0, 0.0, 1.0) / 128.0;
}

// The rule without the lamp: the place's own light.
vec3 LampAmbient() { return LampShade(min(u_lamp.y / 32.0, u_lamp.z)); }

// The rule with the lamp.
vec3 LampFull(vec3 p, vec3 n) {
    if (dot(n, n) > 1e-12) n = normalize(n);
    vec3 d = p - u_lampPos.xyz;
    float sz = clamp(dot(d, d) / 4096.0, 0.0, 65535.0);
    float q = sz <= 8.0 ? 131071.0 : min(16.0 * 65536.0 / sz, 131071.0);
    float sx = clamp(dot(u_lampVec.xyz, d) / 4096.0 * q / 65536.0, 0.0, 2047.0);
    float sy = clamp(dot(n, d) * q / 65536.0, 0.0, 2047.0);
    float dp = clamp(u_lamp.w * q / 4096.0, 0.0, 4096.0);
    float a1 = max((sx * sy + sy * dp / 16.0) / 32.0 - 16.0, 0.0);
    float a2 = min(sx / 2.0 + dp / 4.0, 48.0);
    return LampShade(min(a1 + u_lamp.y / 32.0 + a2, u_lamp.z));
}

bool ClassicBeam() { return !SH_HAS(SH_MODERN) || (SH_HAS(SH_CLASSIC) && u_flMode.y > 0.5); }

// How much of a flashlight at `pos` shining along `dirRaw` reaches p: the cone (its inner and outer cosines), the
// falloff over `range` and the face term of the flashlight's style (u_flMode.y). L and d are the way from p to the
// light. Every flashlight of the frame goes through here.
float BeamReach(vec3 p, vec3 N, vec3 pos, vec3 dirRaw, float innerCos, float outerCos, float range, bool held,
                out vec3 L, out float d) {
    bool classic = ClassicBeam();
    vec3 dir = (dot(dirRaw, dirRaw) > 1e-12) ? normalize(dirRaw) : vec3(0.0, 0.0, 1.0);
    vec3 origin = classic ? (pos - dir * 39.0) : pos;
    L = origin - p;
    d = length(L);
    L /= max(d, 0.0001);
    if (classic) {
        float cone = smoothstep(outerCos, innerCos, dot(-L, dir));
        cone = cone * (2.0 - cone);
        float ad = d * 2.0;
        float inv = 1.0 / max(ad, 1.0);
        float lit = max(0.0, 134217728.0 * inv * inv - 16.0);
        // The holder's own body (`held`) lies within the shadow's near clip, so nothing shades what of it is turned
        // away from the lamp inside its chest, and it took the whole beam: the face from 0.3 m. As in the console's
        // rule (section 6.3), its faces take that part by how they face the light, and the near term whole.
        if (held) lit *= max(dot(N, L), 0.0);
        float atten = clamp((lit + min(48.0, 32768.0 * inv)) / 255.0, 0.0, 1.0);
        return cone * atten * (1.0 - smoothstep(range * 0.9, range, ad));
    }
    return ModernCone(dot(-L, dir), outerCos, innerCos) * ModernTurn(dot(N, L)) *
           ModernFalloff(d, range);
}

// The lamp of the other beams (u_bLamp): LampShade, LampAmbient and LampFull by its own tint and numbers, from
// beam i's place along its axis.
vec3 BeamLampShade(float inten) {
    if (u_bLampTint.w > 0.5) return min(u_bLampTint.rgb * inten / 128.0, vec3(255.0)) / 128.0;
    return mix(u_bLampFar.rgb, u_bLampTint.rgb, inten * 32.0 / 4096.0) * clamp(inten - 7.0, 0.0, 1.0) / 128.0;
}


vec3 BeamLampFull(int i, vec3 p, vec3 n) {
    if (dot(n, n) > 1e-12) n = normalize(n);
    vec3 d = p - u_bPos[i].xyz;
    float sz = clamp(dot(d, d) / 4096.0, 0.0, 65535.0);
    float q = sz <= 8.0 ? 131071.0 : min(16.0 * 65536.0 / sz, 131071.0);
    float sx = clamp(dot(u_bLampVec[i].xyz, d) / 4096.0 * q / 65536.0, 0.0, 2047.0);
    float sy = clamp(dot(n, d) * q / 65536.0, 0.0, 2047.0);
    float dp = clamp(u_bLamp.w * q / 4096.0, 0.0, 4096.0);
    float a1 = max((sx * sy + sy * dp / 16.0) / 32.0 - 16.0, 0.0);
    float a2 = min(sx / 2.0 + dp / 4.0, 48.0);
    return BeamLampShade(min(a1 + u_bLamp.y / 32.0 + a2, u_bLamp.z));
}

// The console's light of a character (scene.vert CharaRule, the rule its bones take) at the bone place `at` (its
// bones' places blended across the pixel's triangle) with the pixel's inward unit normal n, from a lamp at lampPos
// along lampVec: what the vertex colour of a character is, without the steps of its vertices. 0..255.
vec3 CharaLamp(vec3 at, vec3 n, vec3 lampPos, vec3 lampVec, float maxIntensity, float falloff, vec3 env, vec3 tint,
               vec3 color) {
    vec3 d = at - lampPos;
    float len = max(length(d), 1e-4);
    float sz = clamp(dot(d, d) / 4096.0, 0.0, 65535.0);
    float q = sz <= 8.0 ? 131071.0 : min(16.0 * 65536.0 / sz, 131071.0);
    float sx = clamp(dot(lampVec, d) / 4096.0 * q / 65536.0, 0.0, 2047.0);
    float sy = clamp(len * q / 65536.0, 0.0, 2047.0);
    float dp = clamp(falloff * q / 4096.0, 0.0, 4096.0);
    float a1 = max((sx * sy + sy * dp / 16.0) / 32.0 - 16.0, 0.0);
    float a2 = min(sx / 2.0 + dp / 4.0, 48.0);
    float level = min((a1 + a2) * 0.5, maxIntensity);
    float dim = level * 0.25 > 40.0 ? level - 40.0 : level * 0.75;
    float mixed = min(level * 0.25, 40.0);
    vec3 source = clamp(d / len * (32.0 * dim), vec3(-5734.0), vec3(5734.0));
    float ir = clamp(dot(source, n), 0.0, 32767.0);
    return clamp(env + tint * mixed / 128.0 + color * ir / 65536.0, vec3(0.0), vec3(255.0));
}

// A character's pixel: a posed mesh that carries its normals (v_lamp w 0.25), which it does while the characters'
// rule is evaluated here or other beams light it.
bool CharaPixel(bool water) {
    return !water && v_lamp.w > 0.1 && v_lamp.w < 0.5 && dot(v_lamp.xyz, v_lamp.xyz) > 0.25;
}

// The picture's values are display values: two lights on one surface add in linear light, or their overlap would
// burn out where neither does alone.
vec3 Linear(vec3 c) { return pow(max(c, vec3(0.0)), vec3(2.2)); }
vec3 Gamma(vec3 c) { return pow(max(c, vec3(0.0)), vec3(1.0 / 2.2)); }

#ifdef SH_SCENE_QUAD
// The phones' variant: the shadow of the first layer (the nearest beam), one compare of its tile, taken once before
// the loop of the beams. A filtered lookup (the far shadow's pooled compare, or the penumbra's search) anywhere in the
// branch of the other beams made all of it slow on a Mali-G78: twice the scene's GPU time with one beam more on, also
// where that beam lit nothing. Phones give one beam a layer (beam_shadow_layers); the others light without a shadow.
vec3 g_beamShadow0 = vec3(1.0);
void BeamShadowFirst(vec3 p, vec3 N, bool water, bool on) {
    g_beamShadow0 = vec3(1.0);
    if (!on || int(u_bDir[0].w + 0.5) != 1 || u_bShadow.x < 0.5 || u_bShadow.w < 0.5) return;
    vec3 L = u_bPos[0].xyz - p;
    float d = length(L);
    L /= max(d, 0.0001);
    vec4 Q = u_bShadowQ[0];
    vec4 lp = u_bShadowMatrix[0] * vec4(p + L * (u_bShadowP.y * d), 1.0);
    if (lp.w <= 0.0) return;
    vec3 luv = lp.xyz / lp.w * 0.5 + 0.5;
    if (luv.x <= 0.0 || luv.x >= 1.0 || luv.y <= 0.0 || luv.y >= 1.0 || luv.z >= 1.0) return;
    // The far shadow's bias, four times over: one compare has no receiver plane to follow a sloped surface.
    float recv = max(lp.w, Q.z);
    float bias = 4.0 * Q.z / (recv * recv) * (1.0 + 0.005 * recv) * (u_bShadowP.x / 0.0018);
    vec4 tile = vec4(0.0, 1.0 / max(u_bShadow.y, 1.0), 0.5 * Q.x, 1.0 - 0.5 * Q.x);
    float depth = textureLod(s_bShadow, ShadowAt(luv.xy, tile), 0.0).r;
    if (depth < luv.z - bias) g_beamShadow0 = vec3(1.0 - u_bShadowP.z);
}
#endif

#ifdef SH_SCENE_QUAD
// LampFull without its divisions by constants and with one division of its own.
vec3 PhoneLamp(vec3 p, vec3 n) {
    n *= inversesqrt(max(dot(n, n), 1e-12));
    vec3 d = p - u_lampPos.xyz;
    float q = min(4294967296.0 / max(min(dot(d, d), 268431360.0), 1.0), 131071.0);
    float sx = clamp(dot(u_lampVec.xyz, d) * q * (1.0 / 268435456.0), 0.0, 2047.0);
    float sy = clamp(dot(n, d) * q * (1.0 / 65536.0), 0.0, 2047.0);
    float dp = clamp(u_lamp.w * q * (1.0 / 4096.0), 0.0, 4096.0);
    float a1 = max(sy * (sx + dp * (1.0 / 16.0)) * (1.0 / 32.0) - 16.0, 0.0);
    float a2 = min(sx * 0.5 + dp * 0.25, 48.0);
    return LampShade(min(a1 + u_lamp.y * (1.0 / 32.0) + a2, u_lamp.z));
}

// The frame's own beam without others, as main() shades it on the other platforms: the same light, with what is one
// value for the frame taken from u_beamK, and its shadow shared by the quad. Every pixel of the quad must call it;
// only where `lit` is it added.
void PhoneBeam(vec3 albedo, bool lit, bool water, inout vec3 rgb) {
    vec3 p = v_viewpos;
    vec3 axis = u_flDir.xyz;
    bool classic = ClassicBeam();
    bool held = SH_HAS(SH_HOLDER) && u_mat2.w > 1.5 && !water;
    vec3 N = (classic && !held) ? vec3(0.0, 0.0, -1.0) : SurfaceNormal(p);
    vec3 L = (classic ? u_flPos.xyz - axis * 39.0 : u_flPos.xyz) - p;
    float d2 = max(dot(L, L), 1e-8);
    float invD = inversesqrt(d2);
    float d = d2 * invD;
    L *= invD;
    float c = -dot(L, axis);
    float inCone = clamp((c - u_flDir.w) * u_beamK.x, 0.0, 1.0);
    inCone *= inCone * (3.0 - 2.0 * inCone);
    inCone *= 2.0 - inCone;
    float reach;
    if (classic) {
        float inv = min(0.5 * invD, 1.0);
        float near = max(0.0, 134217728.0 * inv * inv - 16.0);
        if (held && u_mat2.w < 2.5) near *= max(dot(N, L), 0.0);
        float far = clamp((2.0 * d - 0.9 * u_flMode.w) * u_beamK.y, 0.0, 1.0);
        reach = inCone * clamp((near + min(48.0, 32768.0 * inv)) * (1.0 / 255.0), 0.0, 1.0) *
                (1.0 - far * far * (3.0 - 2.0 * far));
    } else {
        reach = ModernCone(c, u_flDir.w, u_flPos.w) * ModernTurn(dot(N, L)) * ModernFalloff(d, u_flMode.w);
    }
    float dim = u_beamK.z;
    vec3 lamp = vec3(0.0);
    if (SH_HAS(SH_LAMP)) {
        bool ruled = lit && !water && (!SH_HAS(SH_WHOLE) || (u_lamp.x > 0.5 && v_lamp.w > 0.5));
        vec3 place = min(albedo * u_beamAmbient.rgb, vec3(1.0));
        vec3 full = min(albedo * PhoneLamp(p, v_lamp.xyz), vec3(1.0));
        rgb = ruled ? place : rgb;
        lamp = ruled ? max(full - place, vec3(0.0)) * (dim * inCone) : vec3(0.0);
    }
    rgb *= lit ? dim : 1.0;
    vec3 shadow = vec3(1.0);
    if (SH_HAS(SH_SHADOW) && (!SH_HAS(SH_WHOLE) || u_prog.w > 0.5)) shadow = FlashlightShadowPhone(p, L, d);
    if (SH_HAS(SH_RT) && u_rt.x > 0.5) {
        vec4 rts = RtAt(s_rtShadow);
        if (RtHere(rts)) shadow = rts.rgb;
    }
    if (SH_HAS(SH_FLAKES) && u_lInfo.w > 0.5 && u_sunMap.w > 0.5 && reach > 0.001)
        shadow *= FlakeShadow(p, L, d, kLightRadius / max(d, 1.0));
    vec3 beam = (u_flColor.rgb * reach * albedo * (1.0 - clamp(v_color.a, 0.0, 1.0)) + lamp) * shadow;
    rgb += lit ? beam : vec3(0.0);
    if (SH_HAS(SH_SOFT_TOP) && lit && u_flMode.z > 0.5) {
        float pk = max(rgb.r, max(rgb.g, rgb.b));
        if (pk > 0.85) rgb *= (0.85 + 0.15 * (1.0 - exp((0.85 - pk) / 0.15))) / pk;
    }
}
#endif

// Beam i of the others at p (u_bPos, u_bDir): what it adds, as the frame's own beam adds its light: the cone, the
// falloff and its share of the lamp (at the dimming the own beam's share takes), all under its shadow layer (the
// ray-traced light where it was traced for this surface, else its tile of the atlas) when it has one. Every pixel of
// a quad calls it (SH_SCENE_QUAD shares the shadow), `on` is whether this one takes the light.
vec3 OtherBeam(int i, vec3 p, vec3 N, vec3 albedo, vec3 base, bool water, bool on, bool classic) {
    vec3 L;
    float d;
    float reach = BeamReach(p, N, u_bPos[i].xyz, u_bDir[i].xyz, u_bInfo.y, u_bInfo.z, u_bInfo.w,
                            abs(u_mat2.w - u_bPos[i].w) < 0.5 && !water, L, d);
    vec3 axis = dot(u_bDir[i].xyz, u_bDir[i].xyz) > 1e-12 ? normalize(u_bDir[i].xyz) : vec3(0.0, 0.0, 1.0);
    float inCone = smoothstep(u_bInfo.z, u_bInfo.y, dot(-L, axis));
    inCone *= 2.0 - inCone;
    vec3 lamp = vec3(0.0);
    // A character takes the beam's lamp by its own rule, all around the lamp as the player's own lights him; per
    // vertex in scene.vert unless it is evaluated here. The phones' variant has it per vertex only: the rule here
    // made a frame take half again as long on the GPU of a Mali-G78, also where no character was drawn.
    bool chara = CharaPixel(water);
    if (chara) {
#ifndef SH_SCENE_QUAD
        if (on && u_bLamp.x > 0.5 && u_bCharaEnv.w > 0.5) {
            float dim = classic ? 0.72 : 0.15;
            vec3 c = CharaLamp(v_anchor, normalize(v_lamp.xyz), u_bPos[i].xyz, u_bLampVec[i].xyz, u_bLamp.z, u_bLamp.w,
                               u_bCharaEnv.rgb, u_bLampTint.rgb, u_bCharaColor.rgb) / 128.0;
            lamp = max(min(albedo * c, vec3(1.0)) * dim - base, vec3(0.0));
        }
#endif
    // Up to what the player's own share brings the pixel to (the lamp at its dimming), from whatever it shows
    // without the beams: the same light with his own off as on, where his own already brought the place's ambient.
    } else if (on && u_bLamp.x > 0.5 && v_lamp.w > 0.1 && !water && inCone > 0.0) {
        float dim = classic ? 0.72 : 0.15;
        lamp = max(min(albedo * BeamLampFull(i, p, v_lamp.xyz), vec3(1.0)) * dim - base, vec3(0.0)) * inCone;
    }
    bool lampLit = max(lamp.r, max(lamp.g, lamp.b)) > 0.002;
    vec3 shadow = vec3(1.0);
    int layer = int(u_bDir[i].w + 0.5) - 1;
    if (layer >= 0) {
        vec4 rt = SH_HAS(SH_RT) && u_bShadow.z > 0.5 ? RtAt(s_rtBeams) : vec4(0.0);
        bool rtHere = RtHere(rt);
        vec4 Q = u_bShadowQ[layer];
        vec4 tile = vec4(float(layer), 1.0 / max(u_bShadow.y, 1.0), 0.5 * Q.x, 1.0 - 0.5 * Q.x);
        // A layer the rays cover may have no tile of the atlas (u_bShadow.w: the tiles drawn).
        bool maps = u_bShadow.x > 0.5 && float(layer) + 0.5 < u_bShadow.w;
#ifdef SH_SCENE_QUAD
        // The phones' variant has the first layer's shadow from before the beams' loop (BeamShadowFirst).
        if (layer == 0 && !rtHere) shadow = g_beamShadow0;
#else
        if (!rtHere && maps && (reach > 0.001 || lampLit))
            shadow = ShadowOf(s_bShadow, s_bShadowTint, u_bShadowMatrix[layer], u_bShadowP, Q, u_bShadow.x, tile, p, L,
                              d);
#endif
        if (rtHere) shadow = vec3(layer == 0 ? rt.r : (layer == 1 ? rt.g : rt.b));
    }
    if (!on) return vec3(0.0);
    // The holder's own body lies within its map's near clip: its lamp's light on it takes no shadow, as the player's
    // own lamp on his body takes none.
    if (chara && abs(u_mat2.w - u_bPos[i].w) < 0.5)
        return u_bColor.rgb * reach * albedo * (1.0 - clamp(v_color.a, 0.0, 1.0)) * shadow + lamp;
    return (u_bColor.rgb * reach * albedo * (1.0 - clamp(v_color.a, 0.0, 1.0)) + lamp) * shadow;
}

// The fog main() puts over a surface that is not isolated.
float SurfaceFog() {
    bool softFog = SH_HAS(SH_SOFT_FOG) && u_modes.y > 0.5;
    float fogSrc = v_fog;
    if (softFog && u_fogRampP.x > 0.5 && v_viewpos.z > 0.0) fogSrc = FogAmountAtZ(v_viewpos.z);
    float fogLin = fogSrc * u_fog.a;
    float fogAmt = clamp(fogLin, 0.0, 1.0);
    if (softFog && fogLin > 0.85) {
        float kt = clamp((fogLin - 0.85) / 0.15, 0.0, 1.0);
        fogAmt = 0.85 + 0.15 * (kt - kt * kt + kt * kt * kt);
    }
    if (softFog && u_fogRampP.x > 0.5 && u_fogRampP.w > 0.0 && v_viewpos.z > 0.0)
        fogAmt = max(fogAmt, smoothstep(u_fogRampP.w * 0.85, u_fogRampP.w, v_viewpos.z));
    return fogAmt;
}

void main() {
#ifdef SH_SCENE_EXACT_DEPTH
    // The surface's own depth at this point (scene.vert v_depth): the rasterised one is interpolated along the screen
    // and lies behind a long triangle, so a corner or a ledge in front of a prop would lose to it. An overlay, lifted
    // by its layer on the same plane as its ground, wins against it at every pixel.
    float depth = v_depth;
    if (v_setback.x > 0.0) {
        // A map surface is written as if its plane lay v_setback.x deeper along its own normal: along this pixel's
        // ray that is z * setback / h farther, h the eye's distance to the plane. A view-depth margin of the same
        // size shrinks to nothing along a slanted ray, and a prop authored a hair inside its wall lost to the wall
        // there. Bounded, so a face seen edge-on is not thrown behind the room.
        vec3 n = cross(dFdx(v_viewpos), dFdy(v_viewpos));
        float len = length(n);
        float h = len > 0.0 ? abs(dot(n, v_viewpos)) / len : 0.0;
        float z = max(v_viewpos.z, 0.0);
        float slope = h > z * 0.125 ? z / h : 8.0;
        depth += v_setback.x * slope * v_setback.y;
    }
    gl_FragDepth = clamp(depth, 0.0, 1.0);
#endif
    int blend = int(u_mat.x + 0.5);
    // The water's texels are its picture (scene.h WaterPicture).
    bool water = SH_HAS(SH_WATER) && u_mat.y > 1.5;
    vec4 tex = water ? OriginalWaterTexel() : (u_mat.y > 0.5 || !SH_HAS(SH_MIXED) ? SampleTexture() : vec4(1.0));
#ifndef SH_SCENE_QUAD
    if (tex.a < 0.25) discard;
#endif
    // A semi-transparent material is split across the opaque and the blended pass by its texels' STP class.
    int matW = int(u_mat.w + 0.5);
    bool isolated = matW >= 4;
    int texels = isolated ? matW - 4 : matW;
#ifdef SH_SCENE_QUAD
    if (!SH_HAS(SH_MIXED)) {
        blend = 0;
        isolated = false;
        texels = 0;
    }
#endif
    // A see-through multiplayer ghost leaves out the share u_rt.w of its pixels in an ordered 8x8 pattern: the
    // passes stay opaque, so its depth and order are those of the solid thing.
    bool ghostOut = SH_HAS(SH_MIXED) && u_rt.w > 0.0 && ScreenDoorThreshold() < u_rt.w;
#ifdef SH_SCENE_QUAD
    // The quad's pixels share their light below, so a cut-out pixel stays until the end unless its whole quad goes.
    bool killed = ghostOut || tex.a < 0.25 || (texels == 1 && tex.a < 0.75) || (texels == 2 && tex.a >= 0.75);
#ifdef SH_SCENE_QUAD_DERIV
    // The GPUs this variant is for keep such a pixel as a helper of its quad, and carrying it to the end costs them.
    if (killed) discard;
#else
    if (SH_HAS(SH_MIXED) && QuadSum(killed ? 1.0 : 0.0) > 3.5) discard;
#endif
#else
    if (ghostOut || (texels == 1 && tex.a < 0.75) || (texels == 2 && tex.a >= 0.75)) discard;
#endif
    bool stp = tex.a < 0.75 || texels == 3;
#if !defined(SH_SCENE_QUAD) || defined(SH_SCENE_CASTER)
    if (u_mat.z > 1.5) {
        // Transmittance pass of the shadow map: what this surface lets through, by its PS1 blend, and its distance
        // along the light (clip w). A halved texel passes half and a subtracted one what it does not take. An added
        // texel is glass or haze that only brightens what is behind it: the brighter it is, the denser the pane, so
        // it dims the beam a little instead of leaving no trace on the wall behind.
        vec3 through = vec3(0.0);
        float dense = max(tex.r, max(tex.g, tex.b));
        if (blend == 2) through = vec3(1.0 - tex.a);
        else if (stp && blend == 3) through = vec3(0.5);
        else if (stp && blend == 4) through = clamp(vec3(1.0) - tex.rgb, 0.0, 1.0);
        else if (stp) through = vec3(1.0 - ((blend == 5) ? 0.12 : 0.45) * dense);
        fragColor = vec4(through, clamp((1.0 / gl_FragCoord.w) / u_shadowQ.w, 0.0, 1.0));
        return;
    }
    if (u_mat.z > 0.5) {
        // Depth pass of the shadow map.
        fragColor = vec4(0.0);
        return;
    }
#endif
#ifndef SH_SCENE_CASTER
    // A semi-transparent surface blends only its STP texels; added and subtracted ones fade to black in fog like
    // the PS1's additive prims (they then change nothing), the clear ones are solid and fog as usual.
    bool toBlack = (blend == 1 || blend == 4 || blend == 5) && stp;

    vec3 albedo = tex.rgb;
    // The water's polygons have one colour of their own, unlit, and subtract their picture with a little more taken
    // off; under it the mirrored picture (u_mat2.w) is added first.
    vec3 rgb = water ? albedo * u_owInfo.w + u_owLook.y : min(albedo * v_color.rgb, vec3(1.0));
#ifndef SH_SCENE_QUAD
    // The player's own lamp on a character per pixel (lamp_per_pixel): the rule of its vertices at every pixel.
    if (u_charaEnv.w > 0.5 && CharaPixel(water))
        rgb = min(albedo * CharaLamp(v_anchor, normalize(v_lamp.xyz), u_lampPos.xyz, u_lampVec.xyz, u_lamp.z,
                                     u_lamp.w, u_charaEnv.rgb, u_lampTint.rgb, u_charaColor.rgb) / 128.0,
                  vec3(1.0));
#endif
    if (water && u_mat2.w > 0.5) {
        vec2 ndc = u_wProj.xy * (v_viewpos.xy / max(v_viewpos.z, 1.0)) + u_wProj.zw;
        rgb = Mirrored(ndc * 0.5 + 0.5) * u_wTint.rgb;
    }

    // The other beams' light where the player's own is off and the lit place has no fog: added past the fog, which in
    // a dark place stands for its darkness (the lit place, with his own on, has none).
    vec3 pastFog = vec3(0.0);
    // Without other beams the block is the one beam's as it always was, kept apart so its arithmetic stays the same
    // to the bit; with them, each beam's light as its own (OtherBeam). SH_SCENE_QUAD takes the block in every pixel of
    // the quad (its shadow is shared by them) and adds the light only where the other variants enter it.
#ifdef SH_SCENE_QUAD
    // The near plane has already cut what lies behind the eye.
    bool beamLit = !toBlack && (!SH_HAS(SH_WHOLE) || v_viewpos.z > 0.0);
#endif
    if (!SH_HAS(SH_BEAMS) || (SH_HAS(SH_ONE_BEAM) && u_bInfo.x < 0.5)) {
#ifdef SH_SCENE_QUAD
        if (SH_HAS(SH_FLASHLIGHT) && (!SH_HAS(SH_WHOLE) || u_flMode.x > 0.5) && !isolated)
            PhoneBeam(albedo, beamLit, water, rgb);
#else
        if (u_flMode.x > 0.5 && !toBlack && !isolated) {
            if (v_viewpos.z > 0.0) {
                vec3 p = v_viewpos;
                bool classic = ClassicBeam();
                // While the lamp is switched off or on the frame goes over to the one without the beam: nothing dimmed
                // there.
                float dim = mix(1.0, classic ? 0.72 : 0.15, u_flColor.w);
                vec3 L;
                float d;
                int others = int(u_bInfo.x + 0.5);
                // The normal is the surface's own for every beam of the frame; the Classic beam only turns by it on a
                // holder's body (all three are the draw's, so the derivatives stay defined).
                bool held = SH_HAS(SH_HOLDER) && u_mat2.w > 1.5 && !water;
                vec3 N = (classic && !held) ? vec3(0.0, 0.0, -1.0) : SurfaceNormal(p);
                float reach = BeamReach(p, N, u_flPos.xyz, u_flDir.xyz, u_flPos.w, u_flDir.w, u_flMode.w,
                                        held && u_mat2.w < 2.5, L, d);
                vec3 flAxis = dot(u_flDir.xyz, u_flDir.xyz) > 1e-12 ? normalize(u_flDir.xyz) : vec3(0.0, 0.0, 1.0);
                float inCone = smoothstep(u_flDir.w, u_flPos.w, dot(-L, flAxis));
                inCone *= 2.0 - inCone;
                // The console's light under the beam is the same lamp's: per pixel too, so nothing of it steps by
                // polygons. The lamp's share of that light is the beam's, so it stays inside the cone and under its
                // shadow: around and behind the holder it was a second, shadowless light that washed the beam's shadows
                // out. Outside the cone only the place's own light is left, which is one colour for the frame.
                vec3 lampOwn = vec3(0.0);
                if (u_lamp.x > 0.5 && v_lamp.w > 0.5 && !water) {
                    vec3 la = LampAmbient();
                    rgb = min(albedo * la, vec3(1.0));
                    if (inCone > 0.0)
                        lampOwn =
                            max(min(albedo * LampFull(p, v_lamp.xyz), vec3(1.0)) - rgb, vec3(0.0)) * (dim * inCone);
                }
                rgb *= dim;
                vec3 shadow = vec3(1.0);
                // The lamp's console light reaches past the beam's own range and takes the same shadow there.
                bool lampLit = max(lampOwn.r, max(lampOwn.g, lampOwn.b)) > 0.002;
                // The ray-traced shadow where it was traced for this surface; the shadow map elsewhere.
                vec4 rts = u_rt.x > 0.5 ? RtAt(s_rtShadow) : vec4(0.0);
                if (RtHere(rts))
                    shadow = rts.rgb;
                // Most of the frame lies outside the beam: the filter is only paid where its result can show (the
                // light left is under half an 8-bit step; the derivatives of the pixels on that border do not matter).
                else if (u_prog.w > 0.5 && (reach > 0.001 || lampLit))
                    shadow = FlashlightShadow(p, L, d);
                if (u_lInfo.w > 0.5 && u_sunMap.w > 0.5 && reach > 0.001)
                    shadow *= FlakeShadow(p, L, d, kLightRadius / max(d, 1.0));
                // The loop below never runs in this branch (no other beam); it stays because without it the compiler
                // arranges the one beam's arithmetic otherwise and the picture changes in the last bit.
                vec3 beam = u_flColor.rgb * reach * shadow;
                if (others > 0) {
                    float beams = 0.0;
                    for (int i = 0; i < others; ++i) {
                        vec3 bl;
                        float bd;
                        beams += BeamReach(p, N, u_bPos[i].xyz, u_bDir[i].xyz, u_bInfo.y, u_bInfo.z, u_bInfo.w,
                                           abs(u_mat2.w - u_bPos[i].w) < 0.5 && !water, bl, bd);
                    }
                    beam += u_bColor.rgb * beams;
                }
                beam *= albedo * (1.0 - clamp(v_color.a, 0.0, 1.0));
                beam += lampOwn * shadow;
                rgb += beam;
                if (u_flMode.z > 0.5) {
                    float pk = max(rgb.r, max(rgb.g, rgb.b));
                    if (pk > 0.85) rgb *= (0.85 + 0.15 * (1.0 - exp((0.85 - pk) / 0.15))) / pk;
                }
            }
        }
#endif
    } else {
        int others = int(u_bInfo.x + 0.5);
#ifdef SH_SCENE_QUAD
        if ((u_flMode.x > 0.5 || others > 0) && !isolated) {
            {
#else
        if ((u_flMode.x > 0.5 || others > 0) && !toBlack && !isolated) {
            const bool beamLit = true;
            if (v_viewpos.z > 0.0) {
#endif
                vec3 p = v_viewpos;
                bool classic = ClassicBeam();
                // The normal is the surface's own for every beam of the frame; the Classic beam only turns by it on a
                // holder's body (all three are the draw's, so the derivatives stay defined).
                bool held = SH_HAS(SH_HOLDER) && u_mat2.w > 1.5 && !water;
                vec3 N = (classic && !held) ? vec3(0.0, 0.0, -1.0) : SurfaceNormal(p);
                // What the beams add, each its own light: summed as they are while one beam lights the pixel, in linear
                // light where more do. The player's own is added first, as it always was.
                vec3 base = rgb;
                vec3 beam = vec3(0.0);
                if (SH_HAS(SH_FLASHLIGHT) && u_flMode.x > 0.5) {
                // While the lamp is switched off or on the frame goes over to the one without the beam: nothing dimmed
                // there.
                float dim = mix(1.0, classic ? 0.72 : 0.15, u_flColor.w);
                vec3 L;
                float d;
                float reach = BeamReach(p, N, u_flPos.xyz, u_flDir.xyz, u_flPos.w, u_flDir.w, u_flMode.w,
                                        held && u_mat2.w < 2.5, L, d);
                vec3 flAxis = dot(u_flDir.xyz, u_flDir.xyz) > 1e-12 ? normalize(u_flDir.xyz) : vec3(0.0, 0.0, 1.0);
                float inCone = smoothstep(u_flDir.w, u_flPos.w, dot(-L, flAxis));
                inCone *= 2.0 - inCone;
                // The console's light under the beam is the same lamp's: per pixel too, so nothing of it steps by
                // polygons. The lamp's share of that light is the beam's, so it stays inside the cone and under its
                // shadow: around and behind the holder it was a second, shadowless light that washed the beam's shadows
                // out. Outside the cone only the place's own light is left, which is one colour for the frame.
                vec3 lampOwn = vec3(0.0);
                if (SH_HAS(SH_LAMP) && beamLit && u_lamp.x > 0.5 && v_lamp.w > 0.5 && !water) {
                    vec3 la = LampAmbient();
                    rgb = min(albedo * la, vec3(1.0));
                    if (inCone > 0.0)
                        lampOwn =
                            max(min(albedo * LampFull(p, v_lamp.xyz), vec3(1.0)) - rgb, vec3(0.0)) * (dim * inCone);
                }
                if (beamLit) rgb *= dim;
                vec3 shadow = vec3(1.0);
                // The lamp's console light reaches past the beam's own range and takes the same shadow there.
                bool lampLit = max(lampOwn.r, max(lampOwn.g, lampOwn.b)) > 0.002;
                // The ray-traced shadow where it was traced for this surface; the shadow map elsewhere.
                vec4 rts = SH_HAS(SH_RT) && u_rt.x > 0.5 ? RtAt(s_rtShadow) : vec4(0.0);
#ifdef SH_SCENE_QUAD
                bool rtHere = RtHere(rts);
                if (SH_HAS(SH_SHADOW) && u_prog.w > 0.5 && QuadAny(beamLit && !rtHere && (reach > 0.001 || lampLit))) {
                    vec3 s = FlashlightShadowPhone(p, L, d);
                    if (!rtHere) shadow = s;
                }
                if (rtHere) shadow = rts.rgb;
#else
                if (RtHere(rts))
                    shadow = rts.rgb;
                // Most of the frame lies outside the beam: the filter is only paid where its result can show (the
                // light left is under half an 8-bit step; the derivatives of the pixels on that border do not matter).
                else if (u_prog.w > 0.5 && (reach > 0.001 || lampLit))
                    shadow = FlashlightShadow(p, L, d);
#endif
                if (SH_HAS(SH_FLAKES) && u_lInfo.w > 0.5 && u_sunMap.w > 0.5 && reach > 0.001)
                    shadow *= FlakeShadow(p, L, d, kLightRadius / max(d, 1.0));
                beam = u_flColor.rgb * reach * shadow;
                beam *= albedo * (1.0 - clamp(v_color.a, 0.0, 1.0));
                beam += lampOwn * shadow;
                base = rgb;
                }
#ifdef SH_SCENE_QUAD
                if (beamLit) rgb += beam;
#else
                rgb += beam;
#endif
                // The other flashlights of the frame (the partners' in multiplayer, a light a script gave a character):
                // each the same light as the player's, with its own share of the lamp and its own shadow layer, whether
                // his own light is on or off. The frame is dimmed by his own beam only.
                // While his own is off where the lit place has no fog, the others light the place as it is seen through
                // its fog (the darkness of the unlit place), and their light is added past it.
                bool overFog = others > 0 && u_flMode.x < 0.5 && u_bColor.w < 0.5;
                vec3 unfogged = base;
                if (overFog) {
                    base = mix(base, u_fog.rgb, SurfaceFog());
                    rgb = base;
                }
                if (others > 0) {
                    vec3 one = rgb - base;
                    int lit = max(one.r, max(one.g, one.b)) > 0.0 ? 1 : 0;
                    bool own = lit == 1;
                    vec3 linBase = vec3(0.0), linSum = vec3(0.0);
#ifdef SH_SCENE_QUAD
                    BeamShadowFirst(p, N, water, beamLit);
#endif
                    for (int i = 0; i < others; ++i) {
                        vec3 c = OtherBeam(i, p, N, albedo, base, water, beamLit, classic);
                        if (max(c.r, max(c.g, c.b)) <= 0.0) continue;
                        if (lit == 0) {
                            one = c;
                        } else {
                            if (lit == 1) {
                                linBase = Linear(base);
                                linSum = Linear(base + one) - linBase;
                            }
                            linSum += Linear(base + c) - linBase;
                        }
                        ++lit;
                    }
                    if (lit > 1)
                        rgb = Gamma(linBase + linSum);
                    else if (lit == 1 && !own)
                        rgb = base + one;
                }
#ifdef SH_SCENE_QUAD
                if (SH_HAS(SH_SOFT_TOP) && beamLit && u_flMode.z > 0.5) {
#else
                if (u_flMode.z > 0.5) {
#endif
                    float pk = max(rgb.r, max(rgb.g, rgb.b));
                    if (pk > 0.85) rgb *= (0.85 + 0.15 * (1.0 - exp((0.85 - pk) / 0.15))) / pk;
                }
                if (overFog) {
                    pastFog = rgb - base;
                    rgb = unfogged;
                }
            }
        }
    }

    // The map's lights and the sun without ray tracing, times the albedo; only ever added, like the ray-traced light.
#ifdef SH_SCENE_QUAD
    if (((SH_HAS(SH_LIGHTS) && u_lInfo.x > 0.5) || (SH_HAS(SH_SUN) && u_lInfo.y > 0.5)) && !isolated &&
        QuadAny(beamLit)) {
        vec3 N = SurfaceNormal(v_viewpos);
        vec3 ml = MapLightsQuad(v_viewpos, N, beamLit);
        if (beamLit) rgb += albedo * ml * (1.0 - clamp(v_color.a, 0.0, 1.0));
    }
#else
    if ((u_lInfo.x > 0.5 || u_lInfo.y > 0.5) && !isolated && !toBlack && v_viewpos.z > 0.0) {
        vec3 N = SurfaceNormal(v_viewpos);
        rgb += albedo * MapLights(v_viewpos, N) * (1.0 - clamp(v_color.a, 0.0, 1.0));
    }
#endif

    // The beam's bounce off the surfaces this one faces and the map lights' light (ray traced), times its albedo.
    // It is only ever added, so where no lit surface and no light is in sight the darkness is the original's.
    if (SH_HAS(SH_RT) && u_rt.z > 0.5 && !isolated && !toBlack) {
        vec4 rg = RtAt(s_rtGi);
        if (RtHere(rg)) rgb += albedo * rg.rgb * (1.0 - clamp(v_color.a, 0.0, 1.0));
    }

    // The ray-traced reflection, already weighed by the surface's material and Fresnel term and fogged along its
    // own path; blended texels and isolated models take none.
    if (SH_HAS(SH_RT) && u_rt.y > 0.5 && !isolated && blend == 0 && !water) {
        vec4 rr = RtAt(s_rtReflect);
        if (RtHere(rr)) rgb += rr.rgb;
    }


    bool softFog = SH_HAS(SH_SOFT_FOG) && u_modes.y > 0.5;
    float fogSrc = v_fog;
    if (softFog && u_fogRampP.x > 0.5 && v_viewpos.z > 0.0) fogSrc = FogAmountAtZ(v_viewpos.z);
    float fogLin = fogSrc * u_fog.a;
    float fogAmt = clamp(fogLin, 0.0, 1.0);
    if (softFog && fogLin > 0.85) {
        float kt = clamp((fogLin - 0.85) / 0.15, 0.0, 1.0);
        fogAmt = 0.85 + 0.15 * (kt - kt * kt + kt * kt * kt);
    }
    if (softFog && u_fogRampP.x > 0.5 && u_fogRampP.w > 0.0 && v_viewpos.z > 0.0)
        fogAmt = max(fogAmt, smoothstep(u_fogRampP.w * 0.85, u_fogRampP.w, v_viewpos.z));
    if (isolated)
        fogAmt = 0.0;
    if (toBlack)
        rgb *= (1.0 - fogAmt);
    else
        rgb = mix(rgb, u_fog.rgb, fogAmt);
    if (SH_HAS(SH_BEAMS) && u_bInfo.x > 0.5) rgb += pastFog;
    else if (SH_HAS(SH_PAST_FOG) && v_lamp.w < -0.5 && !isolated) rgb += albedo * v_lamp.xyz;

    if (SH_HAS(SH_DEBAND) && u_dither.z > 0.5) {
        float ign = fract(52.9829189 * fract(dot(fragCoordGL(), vec2(0.06711056, 0.00583715))));
        rgb += vec3((ign - 0.5) * (0.98 / 255.0));
    }

    // Additive pipeline: dst * alpha + src, so an STP texel adds and a clear one is drawn solid. PS1 average:
    // src * alpha + dst * (1 - alpha). Add a quarter: src * alpha + dst (its pass holds STP texels only).
    float a = 1.0;
    if (blend == 1) a = stp ? 1.0 : 0.0;
    else if (blend == 2) a = tex.a;
    else if (blend == 3) a = stp ? 0.5 : 1.0;
    else if (blend == 5) a = 0.25;
#ifdef SH_SCENE_QUAD
    if (killed) discard;
#endif
    fragColor = vec4(rgb, a);
#endif
}
