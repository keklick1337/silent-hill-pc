#version 450
// Scene vertex shader (RENDER.md section 6): map cells and posed meshes in the PS1 view space.
// Build modes as the RHI's other shaders: SDL3 GPU gets -DSH_RHI_VULKAN -DSH_RHI_CLIP_Z01 (SPIR-V), the GL backend
// replaces the #version line and defines nothing.
//
// Lighting of map cells follows the rules the map data was authored for (section 11.3): a flat tint, a point light
// whose intensity per vertex comes from the spot term, the facing term and the distance falloff, or a directional
// light; the intensity scales the world tint, 128 = unmodulated. Posed meshes arrive lit (a_color).
// Projection: the PS1 screen mapping screen = centre + H * xy / z, then the frame's 2D projection; clip W is the view
// depth. Every scene fragment writes its own window depth z / szMax (v_depth), the depth the PS1 prims drawn around
// the scene test against.

//
// Model upscaling (RENDER.md section 7.11) builds this file in two more ways: with SH_SCENE_PN the vertex stage of
// the tessellation path also hands the PN-triangle inputs on (scene_pn.tesc); with SH_SCENE_LIB it is a library of
// the stages after it (scene_pn.tese, scene_pn.mesh include it through scene_lib.glsl), with no inputs, outputs or
// main.

#ifdef SH_RHI_VULKAN
#define SH_UBO(slot) layout(std140, set = 1, binding = slot)
#define SH_VARYING(n) layout(location = n)
#else
#define SH_UBO(slot) layout(std140)
#define SH_VARYING(n)
#endif

#ifndef SH_SCENE_LIB
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in vec4 a_color;
layout(location = 4) in vec4 a_box;  // the triangle's UV box (normalised), hi < lo = none
#endif

SH_UBO(0) uniform SceneVs {
    mat4 u_modelView;   // vertex space to view space (rotation and translation)
    mat4 u_ortho;       // screen units to clip space
    vec4 u_proj;        // x: H, yz: screen centre (with the draw-area offset), w: szMax
    vec4 u_light;       // x: mode (0 flat, 1 point, 2 directional, 3 prelit), y: ambient, z: max intensity, w: falloff
    vec4 u_tint;        // rgb: tint 0..255, w: fog on
    vec4 u_farColor;    // rgb: far colour 0..255
    vec4 u_lightVec;    // view axes, direction times intensity (Q12)
    vec4 u_lightPos;    // view space
    vec4 u_misc;        // x: near plane, y: map setback (view units), z: shadow caster pass, w: overlay lift (view units)
    mat4 u_casterMatrix; // view space to the flashlight's clip space
    vec4 u_seam;        // xy: NDC shift of this seam-line pass (0 for triangles), z: normal scale (0 = 1),
                        // w: late seams' depth offset (view units), -1 for the other seam lines, 0 for triangles
    vec4 u_flat;        // x > 0: the view depth every vertex is sorted at (the water surface, scene.h kWaterItem)
    // The other beams by the point light rule while the flashlight is not per pixel (the original preset): x count,
    // y ambient, z max intensity, w falloff of the lit place's lamp; rgb its tint, w fog; each beam's position and
    // axis times intensity (view space); u_vbPast.x 1: their light goes past the fog (scene.frag, v_lamp).
    vec4 u_vbLight;
    vec4 u_vbTint;
    vec4 u_vbPos[4];
    vec4 u_vbVec[4];
    vec4 u_vbPast;
    // The characters' rule of those beams per vertex (SceneCharaBeams), also where the map takes them per pixel: the
    // lit place's light of the characters without the lamp (rgb 0..255, w 1: on) and the lamp's colour (rgb Q12, w: how
    // many beams).
    vec4 u_vbCharaEnv;
    vec4 u_vbCharaColor;
};

SH_UBO(1) uniform WorldFog {
    vec4 u_fogRampP;    // x: fog on, y: 128 / 2^depthShift, z: intensity (Q12), w: cull distance
    vec4 u_fogRamp[32];
};

#ifndef SH_SCENE_LIB
// centroid: under MSAA an edge sample outside the triangle would extrapolate the UV into the next atlas cell.
SH_VARYING(0) centroid out vec2 v_uv;
SH_VARYING(1) out vec4 v_color;    // rgb: modulation (1 = 128), a: fade
SH_VARYING(2) out vec3 v_viewpos;
SH_VARYING(3) out float v_fog;     // per-vertex fog amount 0..1
SH_VARYING(4) flat out vec4 v_box;
// The vertex's window depth, interpolated over the surface. gl_Position's depth is interpolated along the screen,
// which for a depth that is linear in view z is not the surface's own: on a long floor or wall triangle it lies far
// behind it (SH_SCENE_EXACT_DEPTH of scene.frag).
SH_VARYING(5) out float v_depth;
// x: how far behind its own plane, along the normal, the surface is written (view units; 0 for everything but the
// map), y: 1 / szMax (scene.frag).
SH_VARYING(6) flat out vec2 v_setback;
// A seam line (u_seam.w != 0, 6.5): xyz the normal of the face its edge belongs to (view space), w 1; 0 elsewhere. A
// line has no width to take the normal from its derivatives, as a triangle's pixel does (scene.frag SurfaceNormal).
SH_VARYING(10) flat out vec4 v_seam;
// The point light's rule again per pixel (scene.frag LampColor): xyz the normal the rule takes (view space), w 1 where
// the colour came by that rule, 0 elsewhere.
SH_VARYING(11) out vec4 v_lamp;
// A character's vertex: the place of its bone (view space), where the characters' rule takes the lamp's distance and
// way from (CharaRule); elsewhere the vertex itself.
SH_VARYING(12) out vec3 v_anchor;
#endif

#ifdef SH_SCENE_PN
// The PN-triangle inputs (scene_pn.glsl): the view-space position and the patch normal, w = 1 on a crease. A map
// surface (u_pnLevel.y > 0) has two entries per vertex instead: the offsets to its edges' control points
// (scene/model_upscale.h PnSurface), turned into view space; v_pnNormal.w keeps the straight-edge mark.
layout(std430, set = 4, binding = 0) readonly buffer ScenePnNormals { vec4 pn_normal[]; };
SH_UBO(2) uniform ScenePn {
    vec4 u_pnLevel;
    uvec4 u_pnDraw;
};
SH_VARYING(7) out vec3 v_pnPos;
SH_VARYING(8) out vec4 v_pnNormal;
SH_VARYING(9) out vec3 v_pnEdge;
#endif

float FogRampAt(int i) {
    vec4 r = u_fogRamp[i / 4];
    int c = i - (i / 4) * 4;
    return (c == 0) ? r.x : ((c == 1) ? r.y : ((c == 2) ? r.z : r.w));
}

float FogByteAtZ(float z) {
    float fi = floor(z * u_fogRampP.y);
    float fb = (fi < 128.0) ? FogRampAt(int(max(fi, 0.0))) : 255.0;
    float fa = clamp(fb * 16.0 + u_fogRampP.z, 0.0, 4096.0);
    return floor((fa * 127.0 + 2048.0) / 4096.0);
}

// Distance quotient of the light rules: 16 / (|d|^2 / 4096) in 16.16, saturating like the authored data expects.
float LightQuotient(float sz) {
    if (sz * 2.0 <= 16.0) return 131071.0;
    return min(floor((16.0 * 131072.0 / sz + 1.0) * 0.5), 131071.0);
}

float LightTerm(float ir, float q) {
    return clamp(floor(-1024.0 + ir * q / 65536.0), -1024.0, 1023.0) + 1024.0;
}

// A colour of the lit place's lamp at intensity inten, as the point light rule turns it into one.
vec3 BeamRuleColor(float inten) {
    if (u_vbTint.w > 0.5) return min(floor(u_vbTint.rgb * inten / 128.0), vec3(255.0));
    return (inten >= 8.0) ? floor(mix(u_farColor.rgb, u_vbTint.rgb, inten * 32.0 / 4096.0)) : vec3(0.0);
}

// Colour col with the other beams at v by the point light rule, each as the player's own lamp lights it from its
// place: their light above the lit place's ambient is added, and where they reach a vertex darker than that ambient
// (the player's own light is off) it is brought up to it, as his own lamp would.
vec3 SceneOtherBeams(vec3 v, vec3 n, int beams, vec3 col) {
    vec3 sum = vec3(0.0);
    vec3 dark = BeamRuleColor(min(floor(u_vbLight.y / 32.0), u_vbLight.z));
    for (int i = 0; i < beams; ++i) {
        vec3 d = v - u_vbPos[i].xyz;
        float ir1 = clamp(floor(dot(u_vbVec[i].xyz, d) / 4096.0), -32768.0, 32767.0);
        float ir2 = clamp(floor(dot(n, d)), -32768.0, 32767.0);
        float sz = clamp(floor(dot(d, d) / 4096.0), 0.0, 65535.0);
        float q = LightQuotient(sz);
        float sx = LightTerm(ir1, q);
        float sy = LightTerm(ir2, q);
        float dp = clamp(floor(u_vbLight.w * q / 4096.0), 0.0, 4096.0);
        float a1 = max(floor((sx * sy + sy * floor(dp / 16.0)) / 32.0) - 16.0, 0.0);
        float a2 = min(floor(sx / 2.0) + floor(dp / 4.0), 48.0);
        float inten = min(a1 + floor(u_vbLight.y / 32.0) + a2, u_vbLight.z);
        sum += max(BeamRuleColor(inten) - dark, vec3(0.0));
    }
    float reach = clamp(max(sum.r, max(sum.g, sum.b)) / max(max(dark.r, max(dark.g, dark.b)), 1.0), 0.0, 1.0);
    return mix(col, max(col, dark), reach) + sum;
}

// A character's vertex carries the place of its bone in its UV box (scene_renderer.cpp kAnchorMark), and has none.
bool SceneAnchored(vec4 box) { return box.w < -60000.0; }

// The vertex's bone place (SceneVertexColor's characters' rule): set before it is called.
vec3 g_anchor = vec3(0.0);

// The console's light of a character from a lamp at lampPos along lampVec (direction times intensity), at view
// bone place `at` with the inward unit normal n (the light's convention): the rule its bones take
// (engine/world/mesh_prep.cpp chara_light). The level by the point light rule with the way from the lamp as the normal and
// without the place's ambient, halved; the colour the place's light of characters (env) and its tint by the level,
// plus the lamp's colour (Q12) by how the normal faces the lamp. 0..255.
vec3 CharaRule(vec3 at, vec3 n, vec3 lampPos, vec3 lampVec, float maxIntensity, float falloff, vec3 env, vec3 tint,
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
    // The source's components saturate at Q12 1.4 as the bone's do.
    vec3 source = clamp(d / len * (32.0 * dim), vec3(-5734.0), vec3(5734.0));
    float ir = clamp(dot(source, n), 0.0, 32767.0);
    return clamp(env + tint * mixed / 128.0 + color * ir / 65536.0, vec3(0.0), vec3(255.0));
}

// A character's colour col (0..255) with the other beams' lamps by the characters' rule at its bone place `at`: what
// each brings above col is added.
vec3 SceneCharaBeams(vec3 at, vec3 n, int beams, vec3 col) {
    vec3 sum = vec3(0.0);
    for (int i = 0; i < beams; ++i) {
        vec3 c = CharaRule(at, n, u_vbPos[i].xyz, u_vbVec[i].xyz, u_vbLight.z, u_vbLight.w, u_vbCharaEnv.rgb,
                           u_vbTint.rgb, u_vbCharaColor.rgb);
        sum += max(c - col, vec3(0.0));
    }
    return min(col + sum, vec3(255.0));
}

// What the other beams add to the vertex SceneVertexColor coloured last, where it goes past the fog (u_vbPast):
// carried to scene.frag in v_lamp (SceneLampNormal), which the per-vertex light does not use otherwise.
vec3 g_beamsPast = vec3(0.0);

// The vertex's colour (rgb: modulation, 1 = 128; a: fade) by the frame's light rules, at view position v.
vec4 SceneVertexColor(vec3 v, vec3 normal, vec4 color) {
    vec4 outColor;
    vec3 col;
    int mode = int(u_light.x + 0.5);
    if (mode == 3) {
        col = floor(color.rgb * 255.0 + 0.5);
        outColor.a = color.a;
    } else {
        outColor.a = 0.0;
        if (mode == 0) {
            col = u_tint.rgb;
        } else {
            vec3 n = mat3(u_modelView) * normal;
            if (u_seam.z > 0.0) n *= u_seam.z;
            float inten;
            if (mode == 1) {
                vec3 d = v - u_lightPos.xyz;
                float ir1 = clamp(floor(dot(u_lightVec.xyz, d) / 4096.0), -32768.0, 32767.0);
                float ir2 = clamp(floor(dot(n, d)), -32768.0, 32767.0);
                float sz = clamp(floor(dot(d, d) / 4096.0), 0.0, 65535.0);
                float q = LightQuotient(sz);
                float sx = LightTerm(ir1, q);
                float sy = LightTerm(ir2, q);
                float dp = clamp(floor(u_light.w * q / 4096.0), 0.0, 4096.0);
                float a1 = max(floor((sx * sy + sy * floor(dp / 16.0)) / 32.0) - 16.0, 0.0);
                float a2 = min(floor(sx / 2.0) + floor(dp / 4.0), 48.0);
                inten = min(a1 + floor(u_light.y / 32.0) + a2, u_light.z);
            } else {
                float ir = max(floor(dot(u_lightVec.xyz, n)), 0.0);
                inten = min(floor((ir + u_light.y) / 32.0), 255.0);
            }
            if (u_tint.w > 0.5)
                col = min(floor(u_tint.rgb * inten / 128.0), vec3(255.0));
            else
                col = (inten >= 8.0) ? floor(mix(u_farColor.rgb, u_tint.rgb, inten * 32.0 / 4096.0)) : vec3(0.0);
        }
    }
    int beams = int(u_vbLight.x + 0.5);
    g_beamsPast = vec3(0.0);
    // A character (a prelit mesh with normals) takes them by its own rule.
    int charaBeams = int(u_vbCharaColor.w + 0.5);
    if (mode == 3 && charaBeams > 0 && u_vbCharaEnv.w > 0.5 && dot(normal, normal) > 0.5) {
        vec3 lit = SceneCharaBeams(g_anchor, mat3(u_modelView) * normal, charaBeams, col);
        if (u_vbPast.x > 0.5)
            g_beamsPast = (lit - col) / 128.0;
        else
            col = lit;
    }
    // A prelit mesh takes no beam, as it takes nothing of the player's own lamp.
    if (beams > 0 && mode != 3) {
        vec3 n = mat3(u_modelView) * normal;
        if (u_seam.z > 0.0) n *= u_seam.z;
        vec3 lit = min(SceneOtherBeams(v, n, beams, col), vec3(255.0));
        if (u_vbPast.x > 0.5)
            g_beamsPast = (lit - col) / 128.0;
        else
            col = lit;
    }
    outColor.rgb = col / 128.0;
    return outColor;
}

// v_lamp of a vertex with this normal: w 1 where v_color came by the point light rule; 0.25 elsewhere, where only
// the other beams' share of the lamp uses the normal (scene.frag OtherBeam); w -1 and the other beams' light past
// the fog (g_beamsPast) for the per-vertex light, after SceneVertexColor of the same vertex.
vec4 SceneLampNormal(vec3 normal) {
    if (u_vbPast.x > 0.5) return vec4(g_beamsPast, -1.0);
    vec3 n = mat3(u_modelView) * normal;
    if (u_seam.z > 0.0) n *= u_seam.z;
    return vec4(n, int(u_light.x + 0.5) == 1 ? 1.0 : 0.25);
}

float SceneVertexFog(vec3 v) {
    return (u_fogRampP.x > 0.5 && v.z > 0.0) ? clamp(FogByteAtZ(v.z) / 127.0, 0.0, 1.0) : 0.0;
}

// The clip position of view position v and its window depth (v_depth).
vec4 SceneProject(vec3 v, out float windowDepth) {
    // clip = ortho * (centre * z + H * xy, 0, z): the perspective screen mapping as one linear transform.
    vec4 c = u_ortho * vec4(u_proj.yz * v.z + u_proj.x * v.xy, 0.0, v.z);
    // The fragment writes v_depth (scene.frag): the view depth on the PS1 prims' own scale (window depth = z / szMax),
    // so a map surface and a prop or a character meet where they really are, minus an overlay's lift; the map's
    // setback (misc.y) is added per fragment, along the surface's normal. The rasterised depth only clips at the
    // near plane.
    float near = u_misc.x;
    windowDepth = (v.z - u_misc.w) / u_proj.w;
    float depth = 2.0 * (v.z - near) / max(u_proj.w - near, 1.0) - 1.0;
    if (u_flat.x > 0.0) depth = 2.0 * (u_flat.x - near) / max(u_proj.w - near, 1.0) - 1.0;
    vec4 pos = vec4(c.xy + u_seam.xy * v.z, depth * v.z, v.z);
    if (u_misc.z > 0.5) pos = u_casterMatrix * vec4(v, 1.0);
#ifdef SH_RHI_CLIP_Z01
    pos.z = (pos.z + pos.w) * 0.5;
    // Seams drawn after the surfaces with the rasterised depth (u_seam.w, scene_renderer.cpp late seams): the
    // window depth of the fragment shader's scale, as far behind as the map's setback puts a line.
    if (u_seam.w > 0.0) pos.z = (v.z + u_seam.w) / u_proj.w * pos.w;
#endif
    return pos;
}

vec2 SceneSetback() { return vec2(u_misc.y, 1.0 / u_proj.w); }

#ifndef SH_SCENE_LIB
void main() {
    vec4 vp = u_modelView * vec4(a_position, 1.0);
    vec3 v = vp.xyz;
    v_viewpos = v;
    v_uv = a_uv;
    bool anchored = SceneAnchored(a_box);
    v_box = anchored ? vec4(0.0, 0.0, -1.0, -1.0) : a_box;
    g_anchor = anchored ? a_box.xyz : v;
    v_anchor = g_anchor;
    v_color = SceneVertexColor(v, a_normal, a_color);
    v_lamp = SceneLampNormal(a_normal);
    v_fog = SceneVertexFog(v);
    v_setback = SceneSetback();
    vec3 seamNormal = mat3(u_modelView) * a_normal;
    v_seam = u_seam.w != 0.0 && dot(seamNormal, seamNormal) > 1e-12 ? vec4(normalize(seamNormal), 1.0) : vec4(0.0);
    gl_Position = SceneProject(v, v_depth);
#ifdef SH_SCENE_PN
    v_pnPos = v;
    if (u_pnLevel.y > 0.0) {
        vec4 next = pn_normal[gl_VertexIndex * 2];
        v_pnNormal = vec4(mat3(u_modelView) * next.xyz, next.w);
        v_pnEdge = mat3(u_modelView) * pn_normal[gl_VertexIndex * 2 + 1].xyz;
    } else {
        v_pnNormal = vec4(mat3(u_modelView) * pn_normal[gl_VertexIndex].xyz, pn_normal[gl_VertexIndex].w);
        v_pnEdge = vec3(0.0);
    }
#endif
}
#endif
