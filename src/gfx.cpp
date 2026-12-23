#include "gfx.h"
#include "fractal_hlsl.h"
#include <d3dcompiler.h>
#include <d3d11_1.h>
#include <wincodec.h>
#include <cmath>

static const char* kHlsl = R"(
cbuffer C : register(b0) { float2 vp; uint hiExt; float dimAmt; float4 clip; };
struct R { float4 rc; float4 cu; uint col; uint ext; uint node; uint pad; };
StructuredBuffer<R> rs : register(t0);
struct VR { float4 pos : SV_Position; float2 lp : LP; nointerpolation float4 cu : CU; nointerpolation float4 col : COL; };
float3 unpack(uint c) { return float3((c >> 16) & 255, (c >> 8) & 255, c & 255) / 255.0; }
VR vsRect(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    R r = rs[iid];
    float2 t = float2(vid & 1, vid >> 1);
    float2 p = lerp(r.rc.xy, r.rc.zw, t);
    VR o;
    o.pos = float4(p.x / vp.x * 2 - 1, 1 - p.y / vp.y * 2, 0, 1);
    o.lp = p - r.rc.xy;
    o.cu = r.cu;
    o.col = float4(unpack(r.col), (hiExt != 0xFFFFFFFF && r.ext != hiExt) ? 1 : 0);
    return o;
}
float4 psRect(VR i) : SV_Target {
    float nx = -(2 * i.cu.y * i.lp.x + i.cu.x);
    float ny = -(2 * i.cu.w * i.lp.y + i.cu.z);
    float3 L = normalize(float3(-0.09759, -0.19518, 0.9759));
    float c = (nx * L.x + ny * L.y + L.z) / sqrt(nx * nx + ny * ny + 1);
    float I = 0.12 + 0.95 * max(0, c);
    float3 col = i.col.rgb * I;
    if (i.col.a > 0.5) col = lerp(col, dot(col, float3(0.3, 0.5, 0.2)) * 0.25, dimAmt);
    return float4(col, 1);
}

struct Ci { float4 c; uint col; uint kind; uint ext; float fade; };
StructuredBuffer<Ci> cs : register(t1);
struct VC { float4 pos : SV_Position; float2 p : P; nointerpolation float4 c : CC; nointerpolation float4 col : COL; nointerpolation uint kind : KIND; };
VC vsCirc(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    Ci c = cs[iid];
    float2 t = float2(vid & 1, vid >> 1) * 2 - 1;
    float2 p = c.c.xy + t * (c.c.z + 1.5);
    VC o;
    o.pos = float4(p.x / vp.x * 2 - 1, 1 - p.y / vp.y * 2, 0, 1);
    o.p = p; o.c = c.c;
    float dim = (hiExt != 0xFFFFFFFF && c.ext != hiExt && ((c.kind & 15) == 1 || (c.kind & 15) == 5 || (c.kind & 15) == 9)) ? 1 : 0;
    o.col = float4(unpack(c.col), c.fade + dim * 10);
    o.kind = c.kind;
    return o;
}
float4 psCirc(VC i) : SV_Target {
    float2 d2 = i.pos.xy - i.c.xy;
    float d = length(d2);
    float r = i.c.z;
    float edge = r - d;
    float cover = saturate(edge + 0.5);
    if (cover <= 0) discard;
    uint k = i.kind & 15;
    float3 col = i.col.rgb;
    float fade = i.col.a;
    bool dimmed = fade >= 9;
    if (dimmed) fade -= 10;
    float a;
    float q = saturate(d / max(r, 0.001));
    if (k == 3) {           // soft light, added to what is behind it
        float s = (1 - q) * (1 - q) * fade;
        return float4(col * s, 0);
    }
    if (k == 8) {           // galaxy: two log-spiral arms (rim = turn), dust along them
        float ang = atan2(d2.y, d2.x) - i.c.w;
        float lr = log(q + 0.04);
        float arm = 0.5 + 0.5 * cos(2 * ang - 5.0 * lr);
        float dust = 0.5 + 0.5 * sin(ang * 7 + lr * 9) * sin(ang * 4 - lr * 17 + 1.7);
        float s = (1 - q) * (1 - q) * (0.16 + 0.84 * arm * arm * (0.65 + 0.35 * dust)) * saturate(q * 5) * fade;
        float3 c8 = lerp(col, float3(1.0, 0.86, 0.66), 0.45 * saturate(1 - q * 2.4));
        c8 = lerp(c8, float3(0.45, 0.55, 1.0), 0.30 * q);
        return float4(c8 * s, 0);
    }
    if (k == 4) {           // thin circle
        float w = i.c.w;
        float s = saturate(1 - abs(edge - w * 0.5 - 0.5) / (w * 0.5 + 0.5)) * fade;
        return float4(col * s, s);
    }
    if (k == 9) {           // flat dot with a lighter rim
        float w9 = clamp(r * 0.10, 0.8, 4);
        float3 c9 = col * (0.86 + 0.22 * (1 - q)) + 0.10 * saturate(1 - abs(edge - w9) / w9);
        if (dimmed) c9 = dot(col, float3(0.3, 0.5, 0.2)) * 0.22;
        return float4(c9 * cover, cover);
    }
    if (k == 6) {           // star: hot core, corona around it
        float core = 1 / 2.4;
        float disc = saturate((core - q) * r + 0.5);
        float cor = saturate(1 - (q - core) / (1 - core));
        float3 hot = lerp(col, float3(1, 1, 1), 0.75 * saturate(1 - q / core * 0.9));
        float3 c6 = lerp(col * cor * cor * cor * 0.75, hot, disc);
        if (i.kind & 48) c6 += disc * 0.12;
        return float4(c6, disc);
    }
    if (k == 7) {           // asteroid belt
        if (q < i.c.w) discard;
        float2 cell = float2((atan2(d2.y, d2.x) / 6.2831853 + 0.5) * 260, (q - i.c.w) / (1 - i.c.w) * 3);
        float2 id = floor(cell);
        float2 h = frac(sin(float2(dot(id, float2(127.1, 311.7)), dot(id, float2(269.5, 183.3)))) * 43758.5453);
        float2 px = (frac(cell) - 0.25 - h * 0.5) * float2(6.2831853 * d / 260, r * (1 - i.c.w) / 3);
        float s = saturate((0.4 + h.x * 0.9) * clamp(r / 160, 0.5, 5) - length(px) + 0.5) * fade * (0.4 + 0.6 * h.y);
        return float4(col * s, s);
    }
    if (k == 5) {           // planet: day side towards its star
        float2 n2 = d2 / max(r, 0.001);
        float3 n = float3(n2, sqrt(saturate(1 - dot(n2, n2))));
        float3 L = normalize(float3(cos(i.c.w), sin(i.c.w), 0.55));
        float day = saturate(dot(n, L) * 1.1 + 0.05);
        float spec = pow(saturate(dot(reflect(-L, n), float3(0, 0, 1))), 24) * 0.30 * (r > 4 ? 1 : 0);
        float air = pow(1 - n.z, 3) * (0.15 + 0.6 * day);
        col = col * (0.34 + 0.80 * day) + spec + air * lerp(col, float3(1, 1, 1), 0.5) * 0.6;
        if (dimmed) col = dot(col, float3(0.3, 0.5, 0.2)) * 0.22;
        a = cover;
    } else if (k == 1) {
        float2 n2 = d2 / max(r, 0.001);
        float z = sqrt(saturate(1 - dot(n2, n2)));
        float3 n = float3(n2, z);
        float3 L = normalize(float3(-0.45, -0.6, 0.75));
        float diff = saturate(dot(n, L));
        float spec = pow(saturate(dot(reflect(-L, n), float3(0, 0, 1))), 28) * 0.45;
        col = col * (0.32 + 0.78 * diff) + spec * (r > 4 ? 1 : 0);
        if (dimmed) col = dot(col, float3(0.3, 0.5, 0.2)) * 0.22;
        a = cover;
    } else {
        float rim = max(i.c.w, 1);
        float rimA = saturate(1 - abs(edge - rim * 0.5) / (rim * 0.5 + 0.6));
        float t = saturate(d / max(r, 1));
        float fill = (k == 2 ? 0.30 : 0.10) + 0.22 * pow(t, 6);
        float3 rc = col * 1.25 + 0.06;
        // soft inner highlight top-left, like a soap bubble
        float2 hl = d2 / max(r, 1) - float2(-0.42, -0.48);
        float gloss = saturate(1 - length(hl) * 3.2) * 0.10;
        a = max(fill * (1 - fade * 0.5), rimA * 0.85) * cover;
        col = lerp(col, rc, rimA) + gloss;
        a = saturate(a + gloss * cover);
    }
    if (i.kind & 16) { float s = saturate(1 - abs(edge - 1.5) / 1.6); col = lerp(col, float3(1, 1, 1), s); a = max(a, s * cover); }
    else if (i.kind & 32) { float s = saturate(1 - abs(edge - 1.0) / 1.3) * 0.8; col = lerp(col, float3(1, 1, 0.85), s); a = max(a, s * cover); }
    return float4(col * a, a);
}
struct Ai { float4 box; float4 cr; float2 ang; uint col; uint flags; };
StructuredBuffer<Ai> as_ : register(t2);
struct VA { float4 pos : SV_Position; float2 p : P; nointerpolation float4 cr : CR; nointerpolation float2 ang : ANG; nointerpolation float3 col : COL; nointerpolation uint flags : FL; };
VA vsArc(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    Ai a = as_[iid];
    float2 t = float2(vid & 1, vid >> 1);
    float2 p = lerp(a.box.xy - 1, a.box.zw + 1, t);
    VA o;
    o.pos = float4(p.x / vp.x * 2 - 1, 1 - p.y / vp.y * 2, 0, 1);
    o.p = p; o.cr = a.cr; o.ang = a.ang; o.col = unpack(a.col); o.flags = a.flags;
    return o;
}
float4 psArc(VA i) : SV_Target {
    float2 d = i.p - i.cr.xy;
    float r = length(d);
    float ang = atan2(d.x, -d.y);
    if (ang < 0) ang += 6.2831853;
    float r0 = i.cr.z, r1 = i.cr.w;
    float er = min(r - r0, r1 - r);
    float span = i.ang.y - i.ang.x;
    float ea = span >= 6.28 ? 1e5 : min(ang - i.ang.x, i.ang.y - ang) * r;
    float edge = min(er, ea);
    float cover = saturate(edge + 0.5);
    if (cover <= 0) discard;
    float t = saturate((r - r0) / max(1, r1 - r0));
    float3 col = i.col;
    // soft radial light: brighter towards the outer edge, a gentle sheen in the middle of the ring
    float sheen = 1 - abs(t - 0.45) * 1.6;
    col = col * (0.72 + 0.30 * t) + 0.10 * saturate(sheen);
    if (i.flags & 64) col *= 0.85;
    float gap = saturate(1.3 - edge);  // dark hairline between neighbours
    col = lerp(col, col * 0.25, gap * 0.85);
    if (i.flags & 16) { float s = saturate(2.4 - edge); col = lerp(col, float3(1, 1, 1), s * 0.9); col += 0.10; }
    else if (i.flags & 32) { col = col * 1.18 + 0.06; }
    return float4(col * cover, cover);
}
cbuffer C3 : register(b1) { row_major float4x4 vpm; float4 eye; float4 fogc; float4 fogd; int4 hl; };
struct Bx { float3 p0; float3 p1; uint col; uint flags; };
StructuredBuffer<Bx> bs : register(t3);
// 5 faces (no bottom), 4 corners each, as 0/1 per axis
static const float3 kC[20] = {
    float3(0,0,1), float3(1,0,1), float3(1,1,1), float3(0,1,1),   // +Z
    float3(1,0,0), float3(1,1,0), float3(1,1,1), float3(1,0,1),   // +X
    float3(0,0,0), float3(0,0,1), float3(0,1,1), float3(0,1,0),   // -X
    float3(0,1,0), float3(0,1,1), float3(1,1,1), float3(1,1,0),   // +Y
    float3(0,0,0), float3(1,0,0), float3(1,0,1), float3(0,0,1) }; // -Y
static const float3 kN[5] = { float3(0,0,1), float3(1,0,0), float3(-1,0,0), float3(0,1,0), float3(0,-1,0) };
static const uint kT[6] = { 0, 1, 2, 0, 2, 3 };
struct VB { float4 pos : SV_Position; float3 w : W; nointerpolation float3 n : N; nointerpolation float3 p0 : P0; nointerpolation float3 p1 : P1; nointerpolation float3 col : COL; nointerpolation uint flags : FL; };
VB vsBox(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    Bx b = bs[iid];
    uint f = vid / 6, k = kT[vid % 6];
    float3 c = kC[f * 4 + k];
    float3 w = lerp(b.p0, b.p1, c);
    VB o;
    o.pos = mul(float4(w, 1), vpm);
    uint fl = b.flags;
    if ((int)iid == hl.x && hl.z) fl |= 16; else if ((int)iid == hl.y && hl.z) fl |= 32;
    o.w = w; o.n = kN[f]; o.p0 = b.p0; o.p1 = b.p1; o.col = unpack(b.col); o.flags = fl;
    return o;
}
float4 psBox(VB i) : SV_Target {
    float3 n = i.n;
    float3 L = normalize(float3(-0.45, -0.30, 0.85));
    float diff = saturate(dot(n, L));
    float3 col = i.col;
    float3 sz = max(i.p1 - i.p0, 1e-4);
    float3 loc = saturate((i.w - i.p0) / sz);
    float shade = 0.40 + 0.70 * diff;
    if (n.z < 0.5) shade *= lerp(0.62, 1.0, loc.z);  // contact shadow at the foot of every wall
    col *= shade;
    // crisp dark edges: distance to the face border in pixels
    float2 du, dist;
    if (abs(n.z) > 0.5) { dist = min(loc.xy, 1 - loc.xy) * sz.xy; du = fwidth(i.w.xy); }
    else if (abs(n.x) > 0.5) { dist = min(loc.yz, 1 - loc.yz) * sz.yz; du = fwidth(i.w.yz); }
    else { dist = min(loc.xz, 1 - loc.xz) * sz.xz; du = fwidth(i.w.xz); }
    float px = min(dist.x / max(du.x, 1e-5), dist.y / max(du.y, 1e-5));
    float edge = saturate(1.6 - px);
    col = lerp(col, col * 0.30, edge * ((i.flags & 64) ? 0.55 : 0.75));
    if (i.flags & 16) col = lerp(col, float3(1, 1, 1), 0.35 + 0.65 * edge);
    else if (i.flags & 32) col = col * 1.25 + 0.08 + edge * 0.4;
    float d = length(i.w - eye.xyz);
    float fg = saturate((d - fogd.x) / max(1, fogd.y - fogd.x)) * 0.75;
    col = lerp(col, fogc.rgb, fg);
    return float4(col, 1);
}
// ---- GPU-driven city: packed boxes, compute culling, indirect draw, 3 camera-facing faces ----
StructuredBuffer<uint4> pb : register(t4);
StructuredBuffer<uint> visList : register(t5);
cbuffer CC : register(b2) { float4 planes[6]; float4 cullInfo; /* minPx, projScale*halfH, count, 0 */ };
void unpackBox(uint4 v, out float3 p0, out float3 p1) {
    p0 = float3(v.x & 0xFFFF, v.x >> 16, v.z & 0xFFFF) / 16.0;
    p1 = float3(v.y & 0xFFFF, v.y >> 16, v.z >> 16) / 16.0;
}
AppendStructuredBuffer<uint> visOut : register(u0);
[numthreads(256, 1, 1)]
void csCull(uint3 id : SV_DispatchThreadID) {
    if (id.x >= (uint)cullInfo.z) return;
    float3 p0, p1;
    unpackBox(pb[id.x], p0, p1);
    [unroll] for (int i = 0; i < 6; i++) {
        float3 n = planes[i].xyz;
        float3 pv = float3(n.x >= 0 ? p1.x : p0.x, n.y >= 0 ? p1.y : p0.y, n.z >= 0 ? p1.z : p0.z);
        if (dot(n, pv) + planes[i].w < 0) return;
    }
    // screen-size cull: a box smaller than a fraction of a pixel adds nothing
    float3 c = (p0 + p1) * 0.5;
    float r = length(p1 - p0) * 0.5;
    float w = dot(float4(c, 1), float4(vpm._m03, vpm._m13, vpm._m23, vpm._m33));
    if (w > r && r / w * cullInfo.y < cullInfo.x) return;
    visOut.Append(id.x);
}
static const uint kFaceX[2] = { 1, 2 };  // +X, -X in kC/kN order
static const uint kFaceY[2] = { 3, 4 };  // +Y, -Y
VB vsBoxP(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    uint idx = visList[iid];
    uint4 v = pb[idx];
    float3 p0, p1;
    unpackBox(v, p0, p1);
    float3 cen = (p0 + p1) * 0.5;
    uint slot = vid / 6, k = kT[vid % 6];
    uint f = slot == 0 ? 0 : (slot == 1 ? kFaceX[eye.x > cen.x ? 0 : 1] : kFaceY[eye.y > cen.y ? 0 : 1]);
    float3 cc = kC[f * 4 + k];
    float3 w = lerp(p0, p1, cc);
    uint fl = v.w >> 24;
    if ((int)idx == hl.x) fl |= 16; else if ((int)idx == hl.y) fl |= 32;
    VB o;
    o.pos = mul(float4(w, 1), vpm);
    o.w = w; o.n = kN[f]; o.p0 = p0; o.p1 = p1; o.col = unpack(v.w & 0xFFFFFF); o.flags = fl;
    return o;
}
struct Sg { float4 ab; float2 rr; uint col; uint flags; };
StructuredBuffer<Sg> sgs : register(t6);
struct VS2 { float4 pos : SV_Position; float2 p : P; nointerpolation float4 ab : AB; nointerpolation float2 rr : RR; nointerpolation float3 col : COL; nointerpolation uint flags : FL; };
VS2 vsSeg(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    Sg s = sgs[iid];
    float2 a = s.ab.xy, b = s.ab.zw;
    float2 d = b - a; float l = length(d);
    float2 u = l > 1e-4 ? d / l : float2(0, -1);
    float2 nrm = float2(-u.y, u.x);
    float R = max(s.rr.x, s.rr.y) + 1.5;
    float2 t = float2(vid & 1, vid >> 1);
    float2 p = lerp(a - u * R, b + u * R, t.y) + nrm * R * (t.x * 2 - 1);
    VS2 o;
    o.pos = float4(p.x / vp.x * 2 - 1, 1 - p.y / vp.y * 2, 0, 1);
    o.p = p; o.ab = s.ab; o.rr = s.rr; o.col = unpack(s.col); o.flags = s.flags;
    return o;
}
float4 psSeg(VS2 i) : SV_Target {
    float2 a = i.ab.xy, b = i.ab.zw, ba = b - a;
    float h = saturate(dot(i.p - a, ba) / max(dot(ba, ba), 1e-6));
    float r = lerp(i.rr.x, i.rr.y, h);
    float2 q = i.p - (a + ba * h);
    float dist = length(q);
    float cover = saturate(r - dist + 0.5);
    if (cover <= 0) discard;
    if (i.flags & 128) { float al = cover * ((i.flags >> 8) & 255) / 255.0; return float4(i.col * al, al); }
    // a round branch, light from the upper left whatever way it grows
    float2 u = normalize(ba + 1e-6);
    float side = dot(q, float2(-u.y, u.x)) / max(r, 0.5);
    float2 across = float2(-u.y, u.x) * side;
    float3 n = float3(across, sqrt(saturate(1 - side * side)));
    float light = 0.34 + 0.80 * saturate(dot(n, normalize(float3(-0.50, -0.55, 0.70))));
    // bark: streaks that run along the branch, so they never crawl or turn into rings
    float bark = r > 5 ? 1 - 0.10 * saturate((r - 5) / 8) * (0.5 + 0.5 * sin(asin(clamp(side, -1, 1)) * 9 + 1.3)) : 1;
    float3 col = i.col * light * bark;
    if (i.flags & 16) col = float3(0.62, 0.78, 1.0) * (light * 0.95 + 0.12) * bark;
    else if (i.flags & 32) col = col * 1.35 + 0.05;
    return float4(col * cover, cover);
}
)"
R"(
struct Tr { float2 a; float2 b; float2 c; float h; float size; uint col; uint flags; uint ext; };
StructuredBuffer<Tr> trs : register(t7);
struct VT { float4 pos : SV_Position; float e : E; float2 rel : REL; nointerpolation float2 n : N; nointerpolation float size : SZ; nointerpolation float4 col : COL; nointerpolation uint flags : FL; };
VT vsTri(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    Tr t = trs[iid];
    float2 p = vid == 0 ? t.a : (vid == 1 ? t.b : t.c);
    float2 d = t.c - t.b;
    float2 n = normalize(float2(d.y, -d.x) + 1e-9);
    if (dot(n, t.b - t.a) < 0) n = -n;
    VT o;
    o.pos = float4(p.x / vp.x * 2 - 1, 1 - p.y / vp.y * 2, 0, 1);
    o.e = vid == 0 ? t.h : 0; o.rel = (p - t.a) / max(t.size, 1); o.n = n; o.size = t.size;
    o.col = float4(unpack(t.col), (hiExt != 0xFFFFFFFF && t.ext != hiExt && !(t.flags & 64)) ? 1 : 0);
    o.flags = t.flags;
    return o;
}
float4 psTri(VT i) : SV_Target {
    float3 col = i.col.rgb;
    float gap = i.size > 5 ? 0.8 : 0.25;
    float cover = saturate(i.e - gap + 0.5);
    if (i.flags & 64) {   // folder: dark pane with a lit frame
        float w = clamp(i.size * 0.02, 1.2, 3.5);
        float rim = saturate(w + gap - i.e + 0.5);
        float glow = saturate(1 - i.e / max(i.size * 0.22, 1));
        col = col * (0.10 + 0.20 * glow * glow) + col * rim * (0.70 + 0.35 * dot(i.n, float2(-0.6, -0.8)));
    } else {              // cut glass: bevelled facets around a flat table
        float b = clamp(i.size * 0.30, 0.8, 46);
        float3 L = normalize(float3(-0.45, -0.60, 0.66));
        float table = saturate(i.e - b + 0.5);
        float facet = 0.42 + 0.85 * saturate(dot(normalize(float3(i.n * 0.8, 0.62)), L));
        float flat_ = 0.80 - 0.13 * dot(i.rel, float2(0.6, 0.8));
        float line_ = saturate(1 - abs(i.e - b) / 1.1) * saturate((i.size - 8) / 14);
        col = col * lerp(facet, flat_, table) + line_ * 0.16;
        if (i.col.a > 0.5) col = dot(col, float3(0.3, 0.5, 0.2)) * 0.25;
    }
    if (i.flags & 16) col = lerp(col, float3(1, 1, 1), saturate(4.0 - i.e) * 0.95);
    else if (i.flags & 32) col = lerp(col * 1.15 + 0.03, float3(1, 1, 0.85), saturate(2.8 - i.e) * 0.8);
    return float4(col * cover, cover);
}
)";

bool Gfx::Init(HWND h, bool software) {
    hwnd = h;
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, fl, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr) && software) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, fl, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) return false;
    ComPtr<IDXGIDevice> dxd; dev.As(&dxd);
    ComPtr<IDXGIAdapter> ad; dxd->GetAdapter(&ad);
    ComPtr<IDXGIFactory2> fac; ad->GetParent(IID_PPV_ARGS(&fac));
    RECT rc; GetClientRect(hwnd, &rc);
    width = std::max<LONG>(1, rc.right - rc.left); height = std::max<LONG>(1, rc.bottom - rc.top);
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = width; sd.Height = height; sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (FAILED(fac->CreateSwapChainForHwnd(dev.Get(), hwnd, &sd, nullptr, nullptr, &swap))) return false;
    fac->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

    auto compile = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& out) {
        ComPtr<ID3DBlob> err;
        HRESULT r = D3DCompile(kHlsl, strlen(kHlsl), "warp.hlsl", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out, &err);
        if (FAILED(r) && err) OutputDebugStringA((const char*)err->GetBufferPointer());
        return SUCCEEDED(r);
    };
    ComPtr<ID3DBlob> b1, b2, b3, b4;
    if (!compile("vsRect", "vs_5_0", b1) || !compile("psRect", "ps_5_0", b2) || !compile("vsCirc", "vs_5_0", b3) || !compile("psCirc", "ps_5_0", b4)) return false;
    ComPtr<ID3DBlob> b5, b6;
    if (!compile("vsArc", "vs_5_0", b5) || !compile("psArc", "ps_5_0", b6)) return false;
    dev->CreateVertexShader(b5->GetBufferPointer(), b5->GetBufferSize(), nullptr, &vsArc);
    dev->CreatePixelShader(b6->GetBufferPointer(), b6->GetBufferSize(), nullptr, &psArc);
    ComPtr<ID3DBlob> b7, b8;
    if (!compile("vsBox", "vs_5_0", b7) || !compile("psBox", "ps_5_0", b8)) return false;
    dev->CreateVertexShader(b7->GetBufferPointer(), b7->GetBufferSize(), nullptr, &vsBox);
    dev->CreatePixelShader(b8->GetBufferPointer(), b8->GetBufferSize(), nullptr, &psBox);
    ComPtr<ID3DBlob> b9, b10;
    if (!compile("vsBoxP", "vs_5_0", b9) || !compile("csCull", "cs_5_0", b10)) return false;
    dev->CreateVertexShader(b9->GetBufferPointer(), b9->GetBufferSize(), nullptr, &vsBoxP);
    dev->CreateComputeShader(b10->GetBufferPointer(), b10->GetBufferSize(), nullptr, &csCull);
    ComPtr<ID3DBlob> b11, b12;
    if (!compile("vsSeg", "vs_5_0", b11) || !compile("psSeg", "ps_5_0", b12)) return false;
    ComPtr<ID3DBlob> b13, b14;
    if (!compile("vsTri", "vs_5_0", b13) || !compile("psTri", "ps_5_0", b14)) return false;
    dev->CreateVertexShader(b13->GetBufferPointer(), b13->GetBufferSize(), nullptr, &vsTri);
    dev->CreatePixelShader(b14->GetBufferPointer(), b14->GetBufferSize(), nullptr, &psTri);
    dev->CreateVertexShader(b11->GetBufferPointer(), b11->GetBufferSize(), nullptr, &vsSeg);
    dev->CreatePixelShader(b12->GetBufferPointer(), b12->GetBufferSize(), nullptr, &psSeg);
    {
        D3D11_BUFFER_DESC cd{}; cd.ByteWidth = 112; cd.Usage = D3D11_USAGE_DYNAMIC; cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; cd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&cd, nullptr, &cbCull);
        D3D11_BUFFER_DESC ad{}; ad.ByteWidth = 16; ad.Usage = D3D11_USAGE_DEFAULT; ad.BindFlags = 0; ad.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
        UINT init[4] = {18, 0, 0, 0};
        D3D11_SUBRESOURCE_DATA sd{init};
        dev->CreateBuffer(&ad, &sd, &argsBuf);
        D3D11_BUFFER_DESC st{}; st.ByteWidth = 16; st.Usage = D3D11_USAGE_STAGING; st.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        dev->CreateBuffer(&st, nullptr, &countStage);
        for (auto& q : tq) {
            D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}; dev->CreateQuery(&qd, &q.dis);
            qd.Query = D3D11_QUERY_TIMESTAMP; dev->CreateQuery(&qd, &q.t0); dev->CreateQuery(&qd, &q.t1);
        }
    }
    {
        D3D11_BUFFER_DESC cd{}; cd.ByteWidth = 128; cd.Usage = D3D11_USAGE_DYNAMIC; cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; cd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&cd, nullptr, &cb3);
        D3D11_DEPTH_STENCIL_DESC dd{}; dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc = D3D11_COMPARISON_LESS;
        dev->CreateDepthStencilState(&dd, &dsLess);
        D3D11_RASTERIZER_DESC rb{}; rb.FillMode = D3D11_FILL_SOLID; rb.CullMode = D3D11_CULL_NONE; rb.ScissorEnable = TRUE; rb.DepthClipEnable = TRUE;
        dev->CreateRasterizerState(&rb, &rsBox);
    }
    dev->CreateVertexShader(b1->GetBufferPointer(), b1->GetBufferSize(), nullptr, &vsRect);
    dev->CreatePixelShader(b2->GetBufferPointer(), b2->GetBufferSize(), nullptr, &psRect);
    dev->CreateVertexShader(b3->GetBufferPointer(), b3->GetBufferSize(), nullptr, &vsCirc);
    dev->CreatePixelShader(b4->GetBufferPointer(), b4->GetBufferSize(), nullptr, &psCirc);
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 32; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    dev->CreateBuffer(&bd, nullptr, &cb);
    D3D11_BLEND_DESC bl{};
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA; bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = 15;
    dev->CreateBlendState(&bl, &blendPre);
    D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.ScissorEnable = TRUE; rd.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rd, &rsScissor);

    D2D1_FACTORY_OPTIONS fo{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, (void**)d2f.GetAddressOf()))) return false;
    if (FAILED(d2f->CreateDevice(dxd.Get(), &d2dev))) return false;
    d2dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dc);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dwf.GetAddressOf());
    d2dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
    return CreateTargets();
}

// Lets go of the window, so that a new device can take it.
void Gfx::Drop() {
    if (d2dc) d2dc->SetTarget(nullptr);
    d2target.Reset(); rtv.Reset(); brush.Reset(); d2dc.Reset(); d2dev.Reset();
    swap.Reset();
    if (ctx) { ctx->ClearState(); ctx->Flush(); }
}

bool Gfx::CreateTargets() {
    ComPtr<ID3D11Texture2D> bb;
    if (FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&bb)))) return false;
    dev->CreateRenderTargetView(bb.Get(), nullptr, &rtv);
    ComPtr<IDXGISurface> surf; bb.As(&surf);
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
    if (FAILED(d2dc->CreateBitmapFromDxgiSurface(surf.Get(), &bp, &d2target))) return false;
    d2dc->SetTarget(d2target.Get());
    d2dc->SetDpi(96, 96);
    return true;
}

void Gfx::Resize(UINT w, UINT h) {
    if (!swap || !d2dc) return;  // WM_SIZE can arrive before Init (SetWindowPos during creation)
    w = std::max(1u, w); h = std::max(1u, h);
    if (w == width && h == height) return;
    width = w; height = h;
    d2dc->SetTarget(nullptr);
    d2target.Reset(); rtv.Reset(); dsv.Reset(); depthTex.Reset(); depthW = depthH = 0;
    ctx->ClearState(); ctx->Flush();
    swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
    CreateTargets();
}

ID2D1SolidColorBrush* Gfx::Brush(uint32_t rgb, float a) {
    brush->SetColor(D2D1::ColorF(((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, a));
    return brush.Get();
}

bool Gfx::BeginFrame(uint32_t bg) {
    float c[4] = {((bg >> 16) & 255) / 255.f, ((bg >> 8) & 255) / 255.f, (bg & 255) / 255.f, 1};
    ctx->ClearRenderTargetView(rtv.Get(), c);
    return true;
}

void Gfx::ClearRect(D2D1_RECT_F r, uint32_t bg) {
    ComPtr<ID3D11DeviceContext1> c1;
    if (FAILED(ctx.As(&c1))) return;
    float col[4] = {((bg >> 16) & 255) / 255.f, ((bg >> 8) & 255) / 255.f, (bg & 255) / 255.f, 1};
    D3D11_RECT rc{(LONG)r.left, (LONG)r.top, (LONG)r.right, (LONG)r.bottom};
    c1->ClearView(rtv.Get(), col, &rc, 1);
}

void Gfx::Upload(ComPtr<ID3D11Buffer>& buf, ComPtr<ID3D11ShaderResourceView>& srv, UINT& cap, const void* data, size_t bytes, UINT stride) {
    UINT need = (UINT)(bytes / stride);
    if (need > cap || !buf) {
        UINT nc = std::max<UINT>(4096, need + need / 2);
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = nc * stride; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = stride;
        buf.Reset(); srv.Reset();
        if (FAILED(dev->CreateBuffer(&bd, nullptr, &buf))) { cap = 0; return; }
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_UNKNOWN; sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; sv.Buffer.NumElements = nc;
        dev->CreateShaderResourceView(buf.Get(), &sv, &srv);
        cap = nc;
    }
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx->Map(buf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        memcpy(m.pData, data, bytes);
        ctx->Unmap(buf.Get(), 0);
    }
}

void Gfx::SetCommon(D2D1_RECT_F clip, uint32_t hiExt, float dim) {
    struct { float vp[2]; uint32_t hi; float dim; float clip[4]; } c{{(float)width, (float)height}, hiExt, dim, {clip.left, clip.top, clip.right, clip.bottom}};
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx->Map(cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, &c, sizeof(c)); ctx->Unmap(cb.Get(), 0); }
    D3D11_VIEWPORT vp{0, 0, (float)width, (float)height, 0, 1};
    ctx->RSSetViewports(1, &vp);
    D3D11_RECT sc{(LONG)clip.left, (LONG)clip.top, (LONG)clip.right, (LONG)clip.bottom};
    ctx->RSSetScissorRects(1, &sc);
    ctx->RSSetState(rsScissor.Get());
    ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->IASetInputLayout(nullptr);
    ctx->VSSetConstantBuffers(0, 1, cb.GetAddressOf());
    ctx->PSSetConstantBuffers(0, 1, cb.GetAddressOf());
}

void Gfx::DrawRects(const RectInst* r, size_t n, D2D1_RECT_F clip, uint32_t hiExt, float dim) {
    if (!n) return;
    Upload(rectBuf, rectSrv, rectCap, r, n * sizeof(RectInst), sizeof(RectInst));
    if (!rectSrv) return;
    SetCommon(clip, hiExt, dim);
    ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    ctx->VSSetShader(vsRect.Get(), nullptr, 0);
    ctx->PSSetShader(psRect.Get(), nullptr, 0);
    ctx->VSSetShaderResources(0, 1, rectSrv.GetAddressOf());
    ctx->DrawInstanced(4, (UINT)n, 0, 0);
}

void Gfx::DrawCircles(const CircleInst* c, size_t n, D2D1_RECT_F clip, uint32_t hiExt) {
    if (!n) return;
    Upload(circBuf, circSrv, circCap, c, n * sizeof(CircleInst), sizeof(CircleInst));
    if (!circSrv) return;
    SetCommon(clip, hiExt, 0.8f);
    ctx->OMSetBlendState(blendPre.Get(), nullptr, 0xFFFFFFFF);
    ctx->VSSetShader(vsCirc.Get(), nullptr, 0);
    ctx->PSSetShader(psCirc.Get(), nullptr, 0);
    ctx->VSSetShaderResources(1, 1, circSrv.GetAddressOf());
    ctx->DrawInstanced(4, (UINT)n, 0, 0);
}

void Gfx::DrawSegs(const SegInst* sgv, size_t n, D2D1_RECT_F clip) {
    if (!n) return;
    Upload(segBuf, segSrv, segCap, sgv, n * sizeof(SegInst), sizeof(SegInst));
    if (!segSrv) return;
    SetCommon(clip, 0xFFFFFFFF, 0);
    ctx->OMSetBlendState(blendPre.Get(), nullptr, 0xFFFFFFFF);
    ctx->VSSetShader(vsSeg.Get(), nullptr, 0);
    ctx->PSSetShader(psSeg.Get(), nullptr, 0);
    ctx->VSSetShaderResources(6, 1, segSrv.GetAddressOf());
    ctx->DrawInstanced(4, (UINT)n, 0, 0);
}

void Gfx::DrawTris(const TriInst* t, size_t n, D2D1_RECT_F clip, uint32_t hiExt) {
    if (!n) return;
    Upload(triBuf, triSrv, triCap, t, n * sizeof(TriInst), sizeof(TriInst));
    if (!triSrv) return;
    SetCommon(clip, hiExt, 0.8f);
    ctx->OMSetBlendState(blendPre.Get(), nullptr, 0xFFFFFFFF);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vsTri.Get(), nullptr, 0);
    ctx->PSSetShader(psTri.Get(), nullptr, 0);
    ctx->VSSetShaderResources(7, 1, triSrv.GetAddressOf());
    ctx->DrawInstanced(3, (UINT)n, 0, 0);
}

void Gfx::DrawArcs(const ArcInst* a, size_t n, D2D1_RECT_F clip) {
    if (!n) return;
    Upload(arcBuf, arcSrv, arcCap, a, n * sizeof(ArcInst), sizeof(ArcInst));
    if (!arcSrv) return;
    SetCommon(clip, 0xFFFFFFFF, 0);
    ctx->OMSetBlendState(blendPre.Get(), nullptr, 0xFFFFFFFF);
    ctx->VSSetShader(vsArc.Get(), nullptr, 0);
    ctx->PSSetShader(psArc.Get(), nullptr, 0);
    ctx->VSSetShaderResources(2, 1, arcSrv.GetAddressOf());
    ctx->DrawInstanced(4, (UINT)n, 0, 0);
}

void Gfx::BindBoxPipeline(D2D1_RECT_F vp, const float* viewProj, const float* eye, float fogNear, float fogFar, uint32_t bg, int selIdx, int hoverIdx) {
    if (!dsv || depthW != width || depthH != height) {
        dsv.Reset(); depthTex.Reset();
        D3D11_TEXTURE2D_DESC td{}; td.Width = width; td.Height = height; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_D32_FLOAT; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &depthTex))) return;
        dev->CreateDepthStencilView(depthTex.Get(), nullptr, &dsv);
        depthW = width; depthH = height;
    }
    struct { float m[16]; float eye[4]; float fog[4]; float fogd[4]; int hl[4]; } c;
    memcpy(c.m, viewProj, 64);
    c.eye[0] = eye[0]; c.eye[1] = eye[1]; c.eye[2] = eye[2]; c.eye[3] = 0;
    c.fog[0] = ((bg >> 16) & 255) / 255.f; c.fog[1] = ((bg >> 8) & 255) / 255.f; c.fog[2] = (bg & 255) / 255.f; c.fog[3] = 1;
    c.fogd[0] = fogNear; c.fogd[1] = fogFar; c.fogd[2] = c.fogd[3] = 0;
    c.hl[0] = selIdx; c.hl[1] = hoverIdx; c.hl[2] = 1; c.hl[3] = 0;
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx->Map(cb3.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, &c, sizeof(c)); ctx->Unmap(cb3.Get(), 0); }
    SetCommon(vp, 0xFFFFFFFF, 0);
    D3D11_VIEWPORT v{vp.left, vp.top, vp.right - vp.left, vp.bottom - vp.top, 0, 1};
    ctx->RSSetViewports(1, &v);
    ctx->RSSetState(rsBox.Get());
    ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1.f, 0);
    ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());
    ctx->OMSetDepthStencilState(dsLess.Get(), 0);
    ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vsBox.Get(), nullptr, 0);
    ctx->PSSetShader(psBox.Get(), nullptr, 0);
    ctx->VSSetConstantBuffers(1, 1, cb3.GetAddressOf());
    ctx->PSSetConstantBuffers(1, 1, cb3.GetAddressOf());
}

void Gfx::DrawBoxes(const BoxInst* b, size_t n, D2D1_RECT_F vp, const float* viewProj, const float* eye, float fogNear, float fogFar, uint32_t bg) {
    if (!n) return;
    Upload(boxBuf, boxSrv, boxCap, b, n * sizeof(BoxInst), sizeof(BoxInst));
    if (!boxSrv) return;
    BindBoxPipeline(vp, viewProj, eye, fogNear, fogFar, bg, -1, -1);
    ctx->VSSetShaderResources(3, 1, boxSrv.GetAddressOf());
    ctx->DrawInstanced(30, (UINT)n, 0, 0);
    ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    ctx->OMSetDepthStencilState(nullptr, 0);
}

void Gfx::SetStaticBoxes(const BoxInst* b, size_t n) {
    staticBuf.Reset(); staticSrv.Reset(); staticN = 0;
    visBuf.Reset(); visUav.Reset(); visSrv.Reset(); visCap = 0;
    if (!n) return;
    std::vector<PackedBox> pk(n);
    for (size_t i = 0; i < n; i++) pk[i] = PackBox(b[i]);
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = (UINT)(n * sizeof(PackedBox)); bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = sizeof(PackedBox);
    D3D11_SUBRESOURCE_DATA sd{pk.data()};
    if (FAILED(dev->CreateBuffer(&bd, &sd, &staticBuf))) return;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_UNKNOWN; sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; sv.Buffer.NumElements = (UINT)n;
    dev->CreateShaderResourceView(staticBuf.Get(), &sv, &staticSrv);
    D3D11_BUFFER_DESC vd{};
    vd.ByteWidth = (UINT)(n * 4); vd.Usage = D3D11_USAGE_DEFAULT; vd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    vd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; vd.StructureByteStride = 4;
    if (FAILED(dev->CreateBuffer(&vd, nullptr, &visBuf))) return;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_UNKNOWN; ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER; ud.Buffer.NumElements = (UINT)n; ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_APPEND;
    dev->CreateUnorderedAccessView(visBuf.Get(), &ud, &visUav);
    dev->CreateShaderResourceView(visBuf.Get(), &sv, &visSrv);
    staticN = (UINT)n; visCap = (UINT)n;
}

void Gfx::UpdateStaticBox(size_t i, const BoxInst& b) {
    if (!staticBuf || i >= staticN) return;
    PackedBox p = PackBox(b);
    D3D11_BOX box{(UINT)(i * sizeof(PackedBox)), 0, 0, (UINT)((i + 1) * sizeof(PackedBox)), 1, 1};
    ctx->UpdateSubresource(staticBuf.Get(), 0, &box, &p, 0, 0);
}

void Gfx::GpuTimerBegin() {
    // read the oldest finished slot, then start a new one
    TQ& q = tq[tqi];
    if (q.used) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj; UINT64 a = 0, b = 0;
        if (ctx->GetData(q.dis.Get(), &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ctx->GetData(q.t0.Get(), &a, 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ctx->GetData(q.t1.Get(), &b, 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && !dj.Disjoint && dj.Frequency)
            gpuMs = (double)(b - a) * 1000.0 / (double)dj.Frequency;
    }
    ctx->Begin(q.dis.Get());
    ctx->End(q.t0.Get());
}

void Gfx::GpuTimerEnd() {
    TQ& q = tq[tqi];
    ctx->End(q.t1.Get());
    ctx->End(q.dis.Get());
    q.used = true;
    tqi = (tqi + 1) % 4;
}

void Gfx::DrawCity(D2D1_RECT_F vp, const float* viewProj, const float* eye, float fogNear, float fogFar, uint32_t bg,
                   int selIdx, int hoverIdx, const BoxInst* dyn, size_t nDyn) {
    if (!staticSrv && !nDyn) return;
    if (staticSrv && visUav) {
        // 1) compute: frustum + sub-pixel culling straight into an append buffer
        const float* m = viewProj;
        auto col = [&](int j, float* out) { out[0] = m[0 * 4 + j]; out[1] = m[1 * 4 + j]; out[2] = m[2 * 4 + j]; out[3] = m[3 * 4 + j]; };
        float c0[4], c1[4], c2[4], c3[4];
        col(0, c0); col(1, c1); col(2, c2); col(3, c3);
        struct { float pl[6][4]; float info[4]; } cc;
        for (int k = 0; k < 4; k++) {
            cc.pl[0][k] = c3[k] + c0[k]; cc.pl[1][k] = c3[k] - c0[k];
            cc.pl[2][k] = c3[k] + c1[k]; cc.pl[3][k] = c3[k] - c1[k];
            cc.pl[4][k] = c2[k];         cc.pl[5][k] = c3[k] - c2[k];
        }
        float halfH = (vp.bottom - vp.top) * 0.5f;
        cc.info[0] = 0.35f;                 // min projected radius in pixels
        cc.info[1] = m[1 * 4 + 1] * halfH;  // P[1][1] (scaled by view) * half height: world radius / w -> pixels
        cc.info[2] = (float)staticN; cc.info[3] = 0;
        // the view matrix part scales m[5]; derive the pure projection scale from the column length instead
        float sx = std::sqrt(c1[0] * c1[0] + c1[1] * c1[1] + c1[2] * c1[2]);
        cc.info[1] = sx * halfH;
        D3D11_MAPPED_SUBRESOURCE mm;
        if (SUCCEEDED(ctx->Map(cbCull.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mm))) { memcpy(mm.pData, &cc, sizeof(cc)); ctx->Unmap(cbCull.Get(), 0); }
        // cb3 (view-projection) is needed by the cull shader for w
        struct { float m[16]; float eye[4]; float fog[4]; float fogd[4]; int hl[4]; } c3b{};
        memcpy(c3b.m, viewProj, 64);
        c3b.eye[0] = eye[0]; c3b.eye[1] = eye[1]; c3b.eye[2] = eye[2];
        if (SUCCEEDED(ctx->Map(cb3.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mm))) { memcpy(mm.pData, &c3b, sizeof(c3b)); ctx->Unmap(cb3.Get(), 0); }
        ID3D11ShaderResourceView* nulls[6] = {};
        ctx->VSSetShaderResources(0, 6, nulls);
        ctx->CSSetShader(csCull.Get(), nullptr, 0);
        ctx->CSSetConstantBuffers(1, 1, cb3.GetAddressOf());
        ctx->CSSetConstantBuffers(2, 1, cbCull.GetAddressOf());
        ctx->CSSetShaderResources(4, 1, staticSrv.GetAddressOf());
        UINT zero = 0;
        ctx->CSSetUnorderedAccessViews(0, 1, visUav.GetAddressOf(), &zero);
        ctx->Dispatch((staticN + 255) / 256, 1, 1);
        ID3D11UnorderedAccessView* nu = nullptr;
        ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
        ID3D11ShaderResourceView* ns = nullptr;
        ctx->CSSetShaderResources(4, 1, &ns);
        ctx->CopyStructureCount(argsBuf.Get(), 4, visUav.Get());
        if (readVisible) {
            ctx->CopyResource(countStage.Get(), argsBuf.Get());
            D3D11_MAPPED_SUBRESOURCE rm;
            if (SUCCEEDED(ctx->Map(countStage.Get(), 0, D3D11_MAP_READ, 0, &rm))) { lastVisible = ((UINT*)rm.pData)[1]; ctx->Unmap(countStage.Get(), 0); }
        }
    }
    // 2) draw: indirect, only the survivors, 3 faces each
    BindBoxPipeline(vp, viewProj, eye, fogNear, fogFar, bg, selIdx, hoverIdx);
    if (staticSrv && visSrv) {
        ctx->VSSetShader(vsBoxP.Get(), nullptr, 0);
        ID3D11ShaderResourceView* srvs[2] = {staticSrv.Get(), visSrv.Get()};
        ctx->VSSetShaderResources(4, 2, srvs);
        ctx->DrawInstancedIndirect(argsBuf.Get(), 0);
        ID3D11ShaderResourceView* nulls[2] = {};
        ctx->VSSetShaderResources(4, 2, nulls);
        ctx->VSSetShader(vsBox.Get(), nullptr, 0);
    }
    if (nDyn) {
        Upload(boxBuf, boxSrv, boxCap, dyn, nDyn * sizeof(BoxInst), sizeof(BoxInst));
        if (boxSrv) {
            struct { float m[16]; float eye[4]; float fog[4]; float fogd[4]; int hl[4]; } c;
            memcpy(c.m, viewProj, 64);
            c.eye[0] = eye[0]; c.eye[1] = eye[1]; c.eye[2] = eye[2]; c.eye[3] = 0;
            c.fog[0] = ((bg >> 16) & 255) / 255.f; c.fog[1] = ((bg >> 8) & 255) / 255.f; c.fog[2] = (bg & 255) / 255.f; c.fog[3] = 1;
            c.fogd[0] = fogNear; c.fogd[1] = fogFar; c.fogd[2] = c.fogd[3] = 0;
            c.hl[0] = -1; c.hl[1] = -1; c.hl[2] = 0; c.hl[3] = 0;
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(ctx->Map(cb3.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, &c, sizeof(c)); ctx->Unmap(cb3.Get(), 0); }
            ctx->VSSetShaderResources(3, 1, boxSrv.GetAddressOf());
            ctx->DrawInstanced(30, (UINT)nDyn, 0, 0);
        }
    }
    ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    ctx->OMSetDepthStencilState(nullptr, 0);
}

// ---- fractal: ray marched into its own target; at rest the passes are averaged into a clean picture ----
// The compiler needs half a second for it: it works on another thread, long before the view is opened.
void Gfx::WarmFractal() {
    if (fracCode.valid()) return;
    fracCode = std::async(std::launch::async, [] {
        std::array<ComPtr<ID3DBlob>, 4> out;
        const char* entry[4] = {"vsFull", "psFractal", "psCopy", "psStar"}; const char* target[4] = {"vs_5_0", "ps_5_0", "ps_5_0", "ps_5_0"};
        for (int i = 0; i < 4; i++) {
            ComPtr<ID3DBlob> err;
            const HRESULT r = D3DCompile(kFractalHlsl, strlen(kFractalHlsl), "fractal.hlsl", nullptr, nullptr, entry[i], target[i], i == 3 ? D3DCOMPILE_OPTIMIZATION_LEVEL1 : D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out[i], &err);
            if (FAILED(r)) { out[i].Reset(); if (err) { OutputDebugStringA((const char*)err->GetBufferPointer()); fprintf(stderr, "%s", (const char*)err->GetBufferPointer()); } }
        }
        return out;
    }).share();
}

bool Gfx::InitFractal() {
    if (psCopy) return true;
    if (fracFailed) return false;
    fracFailed = true;
    const double t0 = NowSec();
    WarmFractal();
    const std::array<ComPtr<ID3DBlob>, 4> code = fracCode.get();
    const auto &a = code[0], &b = code[1], &c = code[2];
    if (!a || !b || !c) return false;
    if (code[3]) dev->CreatePixelShader(code[3]->GetBufferPointer(), code[3]->GetBufferSize(), nullptr, &psStar);
    dev->CreateVertexShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &vsFull);
    dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &psFractal);
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth = sizeof(FracView) + 32; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &cbFrac))) return false;
    D3D11_BLEND_DESC bl{};
    auto& r = bl.RenderTarget[0];
    r.BlendEnable = TRUE; r.SrcBlend = r.SrcBlendAlpha = D3D11_BLEND_BLEND_FACTOR; r.DestBlend = r.DestBlendAlpha = D3D11_BLEND_INV_BLEND_FACTOR;
    r.BlendOp = r.BlendOpAlpha = D3D11_BLEND_OP_ADD; r.RenderTargetWriteMask = 15;
    dev->CreateBlendState(&bl, &blendMean);
    D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_ANISOTROPIC; sd.MaxAnisotropy = 8; sd.MaxLOD = D3D11_FLOAT32_MAX;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP; sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    dev->CreateSamplerState(&sd, &smpMap);
    sd.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT; sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxAnisotropy = 1;
    dev->CreateSamplerState(&sd, &smpLin);
    dev->CreatePixelShader(c->GetBufferPointer(), c->GetBufferSize(), nullptr, &psCopy);
    fracFailed = !psCopy || !psFractal || !vsFull || !blendMean || !smpMap || !smpLin;
    if (fracFailed) psCopy.Reset();
    fracCompileMs = (NowSec() - t0) * 1000;
    return !fracFailed;
}

void Gfx::SetFractalNear(const FracTile* t, size_t n, const uint32_t* ids, int w, int h) {
    fracFresh = true;
    if (!n) return;
    Upload(nearBuf, nearSrv, nearCap, t, n * sizeof(FracTile), sizeof(FracTile));
    if (!nearTex) {
        D3D11_TEXTURE2D_DESC td{}; td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R32_UINT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &nearTex)) || FAILED(dev->CreateShaderResourceView(nearTex.Get(), nullptr, &nearIds))) { nearTex.Reset(); return; }
    }
    ctx->UpdateSubresource(nearTex.Get(), 0, nullptr, ids, w * 4, 0);
}

void Gfx::SetFractal(const FracTile* t, size_t n, const uint32_t* ids, const uint32_t* colors, int w, int h) {
    fracIds.Reset(); fracFar.Reset(); fracFresh = true;
    if (!n) return;
    Upload(fracBuf, fracSrv, fracCap, t, n * sizeof(FracTile), sizeof(FracTile));
    D3D11_TEXTURE2D_DESC td{}; td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_R32_UINT; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{ids, (UINT)w * 4, 0};
    ComPtr<ID3D11Texture2D> tx;
    if (SUCCEEDED(dev->CreateTexture2D(&td, &sd, &tx))) dev->CreateShaderResourceView(tx.Get(), nullptr, &fracIds);
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.Usage = D3D11_USAGE_DEFAULT; td.MipLevels = 0;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    tx.Reset();
    if (SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &tx)) && SUCCEEDED(dev->CreateShaderResourceView(tx.Get(), nullptr, &fracFar))) {
        ctx->UpdateSubresource(tx.Get(), 0, nullptr, colors, w * 4, 0);
        ctx->GenerateMips(fracFar.Get());
    }
}

bool Gfx::DrawFractal(D2D1_RECT_F clip, const FracView& v, uint32_t bg) {
    const UINT w = (UINT)std::max(1.f, clip.right - clip.left), h = (UINT)std::max(1.f, clip.bottom - clip.top);
    if (!InitFractal() || !fracIds || !fracFar || !fracSrv || (v.shape[0] > 8 && !psStar)) return false;
    if (!fracAcc || fracW != w || fracH != h) {
        fracAcc.Reset(); fracRtv.Reset(); fracAccSrv.Reset(); fracW = w; fracH = h; fracFresh = true;
        D3D11_TEXTURE2D_DESC td{}; td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &fracAcc)) || FAILED(dev->CreateRenderTargetView(fracAcc.Get(), nullptr, &fracRtv)) || FAILED(dev->CreateShaderResourceView(fracAcc.Get(), nullptr, &fracAccSrv))) { fracAcc.Reset(); return false; }
    }
    const int PASSES = 24, SOFT = 14;
    const bool moved = memcmp(&v, &fracLast, offsetof(FracView, hover)) != 0 || v.iterations != fracLast.iterations || v.star != fracLast.star;
    const bool marked = memcmp(&v, &fracLast, sizeof(v)) != 0;
    fracLast = v;
    float scale = 1, weight = 1;
    if (moved) {
        // a slow GPU draws fewer pixels while things move, and all of them once they stop
        if (fracPass < 0 && gpuMs > 0.1) fracScale = std::clamp(fracScale * std::clamp((float)std::sqrt(11.0 / gpuMs), 0.85f, 1.05f), 0.35f, 1.f);
        scale = fracScale; fracPass = -1; fracSoft = 0; fracFresh = false;
    } else if (fracFresh || fracPass < 0) { fracPass = 1; fracSoft = 0; fracFresh = false; }
    else {
        if (marked) { fracSoft = SOFT; fracPass = std::min(fracPass, 6); }  // only the marks changed: they fade in over the clean picture
        if (fracSoft > 0) { weight = 0.25f; fracSoft--; }
        else if (fracPass < PASSES) weight = 1.f / ++fracPass;
        else weight = 0;
    }
    if (!moved && fracScale < 0.55f) scale = fracScale * 1.6f;  // a slow GPU: the clean picture is lighter too
    const UINT rw = std::max(1u, (UINT)(w * scale)), rh = std::max(1u, (UINT)(h * scale));
    struct { FracView v; float size[4], bg[4]; } c{v, {(float)rw, (float)rh, 0, 0}, {((bg >> 16) & 255) / 255.f, ((bg >> 8) & 255) / 255.f, (bg & 255) / 255.f, 1}};
    c.v.moving = moved;
    auto halton = [](int i, int b) { float f = 1, r = 0; for (; i > 0; i /= b) { f /= b; r += f * (i % b); } return r; };
    if (!moved) { const int i = fracSoft + std::max(0, fracPass); c.size[2] = halton(i, 2) - 0.5f; c.size[3] = halton(i, 3) - 0.5f; }
    auto constants = [&] {
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map(cbFrac.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, &c, sizeof(c)); ctx->Unmap(cbFrac.Get(), 0); }
    };
    ID3D11ShaderResourceView* none[4] = {};
    ID3D11SamplerState* ss[2] = {smpMap.Get(), smpLin.Get()};
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetInputLayout(nullptr);
    ctx->VSSetShader(vsFull.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, cbFrac.GetAddressOf());
    ctx->PSSetSamplers(0, 2, ss);
    ctx->RSSetState(rsScissor.Get());
    if (weight > 0) {
        constants();
        ctx->PSSetShaderResources(0, 4, none);
        ctx->OMSetRenderTargets(1, fracRtv.GetAddressOf(), nullptr);
        const float f[4] = {weight, weight, weight, weight};
        ctx->OMSetBlendState(blendMean.Get(), f, 0xFFFFFFFF);
        D3D11_VIEWPORT vp{0, 0, (float)rw, (float)rh, 0, 1}; D3D11_RECT sc{0, 0, (LONG)rw, (LONG)rh};
        ctx->RSSetViewports(1, &vp); ctx->RSSetScissorRects(1, &sc);
        ID3D11ShaderResourceView* in[3] = {fracIds.Get(), fracSrv.Get(), fracFar.Get()};
        ctx->PSSetShaderResources(0, 3, in);
        ID3D11ShaderResourceView* closeUp[2] = {nearSrv.Get(), nearIds.Get()};
        ctx->PSSetShaderResources(4, 2, closeUp);
        ctx->PSSetShader(v.shape[0] > 8 ? psStar.Get() : psFractal.Get(), nullptr, 0);
        ctx->Draw(3, 0);
    }
    // onto the window
    c.size[0] = (float)(LONG)clip.left; c.size[1] = (float)(LONG)clip.top; c.size[2] = 1.f / w; c.size[3] = 1.f / h;
    c.v.hover[0] = (float)rw / w; c.v.hover[1] = (float)rh / h;
    constants();
    ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    D3D11_VIEWPORT vp{0, 0, (float)width, (float)height, 0, 1}; D3D11_RECT sc{(LONG)clip.left, (LONG)clip.top, (LONG)clip.right, (LONG)clip.bottom};
    ctx->RSSetViewports(1, &vp); ctx->RSSetScissorRects(1, &sc);
    ctx->PSSetShaderResources(0, 3, none);
    ctx->PSSetShaderResources(3, 1, fracAccSrv.GetAddressOf());
    ctx->PSSetShader(psCopy.Get(), nullptr, 0);
    ctx->Draw(3, 0);
    ctx->PSSetShaderResources(0, 4, none);
    return moved || fracSoft > 0 || fracPass < PASSES;
}

void Gfx::BeginUI() {
    ID3D11ShaderResourceView* nul[8] = {};
    ctx->VSSetShaderResources(0, 8, nul);
    d2dc->BeginDraw();
    d2dc->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    uiOpen = true;
}

void Gfx::EndUIOnly() {
    if (uiOpen) { if (d2dc->EndDraw() == D2DERR_RECREATE_TARGET) lost = true; uiOpen = false; }
}

void Gfx::EndFrame(bool vsync) {
    EndUIOnly();
    const HRESULT hr = swap->Present(vsync ? 1 : 0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) lost = true;
    occluded = hr == DXGI_STATUS_OCCLUDED;
}

bool Gfx::ReadPixels(std::vector<uint8_t>& out) {
    EndUIOnly();
    ComPtr<ID3D11Texture2D> bb;
    swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    D3D11_TEXTURE2D_DESC td; bb->GetDesc(&td);
    if (readStage) { D3D11_TEXTURE2D_DESC sd; readStage->GetDesc(&sd); if (sd.Width != td.Width || sd.Height != td.Height) readStage.Reset(); }
    if (!readStage) {
        td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &readStage))) return false;
    }
    ctx->CopyResource(readStage.Get(), bb.Get());
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(readStage.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    out.resize((size_t)width * height * 4);
    for (UINT y = 0; y < height; y++) memcpy(out.data() + (size_t)y * width * 4, (uint8_t*)m.pData + (size_t)y * m.RowPitch, (size_t)width * 4);
    ctx->Unmap(readStage.Get(), 0);
    return true;
}

bool Gfx::Snapshot(const wchar_t* path) {
    EndUIOnly();
    ComPtr<ID3D11Texture2D> bb;
    swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    D3D11_TEXTURE2D_DESC td; bb->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> st;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &st))) return false;
    ctx->CopyResource(st.Get(), bb.Get());
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    ComPtr<IWICImagingFactory> wic;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        ComPtr<IWICStream> stream; wic->CreateStream(&stream);
        if (SUCCEEDED(stream->InitializeFromFilename(path, GENERIC_WRITE))) {
            ComPtr<IWICBitmapEncoder> enc; wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc);
            enc->Initialize(stream.Get(), WICBitmapEncoderNoCache);
            ComPtr<IWICBitmapFrameEncode> fr; enc->CreateNewFrame(&fr, nullptr);
            fr->Initialize(nullptr);
            fr->SetSize(td.Width, td.Height);
            WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
            fr->SetPixelFormat(&pf);
            // force opaque alpha
            std::vector<uint8_t> px((size_t)td.Width * td.Height * 4);
            for (UINT y = 0; y < td.Height; y++) {
                memcpy(px.data() + (size_t)y * td.Width * 4, (uint8_t*)m.pData + (size_t)y * m.RowPitch, td.Width * 4);
                for (UINT x = 0; x < td.Width; x++) px[((size_t)y * td.Width + x) * 4 + 3] = 255;
            }
            fr->WritePixels(td.Height, td.Width * 4, (UINT)px.size(), px.data());
            fr->Commit(); enc->Commit();
            ok = true;
        }
    }
    ctx->Unmap(st.Get(), 0);
    return ok;
}
