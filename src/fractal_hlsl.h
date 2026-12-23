#pragma once
// The fractal is found by walking along the ray through every pixel; the formula matches Fractal::Distance.
static const char* kFractalHlsl = R"(
cbuffer F : register(b0) {
    float3 eye; float tanv;
    float4 q;
    float4 shape;        // k, j
    float4 hov, sel, grp;  // areas on the map, u0 v0 u1 v1; grp: the large folder that holds hov
    float iterations; uint hiExt; uint moving; float star;
    float4 win;          // the close-up, u0 v0 u1 v1
    float4 mid;          // cos and sin of the longitude u = mid.z, height of the tallest plate
    float4 size;         // width, height, jitter
    float4 bg;
};
struct Tile { float4 r; uint color, edges, ext, kind; };
Texture2D<uint> ids : register(t0);
StructuredBuffer<Tile> tiles : register(t1);
Texture2D<float4> mips : register(t2);
Texture2D<float4> src : register(t3);
StructuredBuffer<Tile> tiles2 : register(t4);
Texture2D<uint> ids2 : register(t5);
SamplerState smp : register(s0);
SamplerState lin : register(s1);
static const float PI = 3.14159265;
static const float2 DIM = float2(4096, 1304);

float4 vsFull(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); }

float3 turn(float3 v) { float3 t = 2 * cross(q.xyz, v); return v + q.w * t + cross(q.xyz, t); }

float de(float3 p, out float4 trap) {
    float3 w = p, c = p * shape.x + shape.yzw;
    float m = dot(w, w), dz = 1;
    trap = float4(abs(w), m);
    [loop] for (int i = 0; i < (int)iterations; i++) {
        dz = 8 * m * m * m * sqrt(m) * dz + shape.x;
        float x = w.x, y = w.y, z = w.z, x2 = x * x, y2 = y * y, z2 = z * z, x4 = x2 * x2, y4 = y2 * y2, z4 = z2 * z2;
        float k3 = max(x2 + z2, 1e-5), k2 = 1 / (k3 * k3 * k3 * sqrt(k3));
        float k1 = x4 + y4 + z4 - 6 * y2 * z2 - 6 * x2 * y2 + 2 * z2 * x2, k4 = x2 - y2 + z2;
        w = c + float3(64 * x * y * z * (x2 - z2) * k4 * (x4 - 6 * x2 * z2 + z4) * k1 * k2,
                       -16 * y2 * k3 * k4 * k4 + k1 * k1,
                       -8 * y * k4 * (x4 * x4 - 28 * x4 * x2 * z2 + 70 * x4 * z4 - 28 * x2 * z2 * z4 + z4 * z4) * k1 * k2);
        m = dot(w, w);
        trap = min(trap, float4(abs(w), m));
        if (m > 256 || (m < 1e-3 && shape.x + abs(shape.y) + abs(shape.z) + abs(shape.w) < 0.4)) break;
    }
    m = max(m, 1e-20);
    return clamp(0.25 * log(m) * sqrt(m) / max(dz, 1e-30), -0.02, 10);
}

float3 rgb(uint c) { return pow(abs(float3((c >> 16) & 255, (c >> 8) & 255, c & 255) / 255.0), 2.2); }
bool inside(float2 uv, float4 r) { return all(uv >= r.xy) && all(uv <= r.zw); }

float2 uvOf(float3 d) { return float2(frac(mid.z + atan2(d.z * mid.x - d.x * mid.y, d.x * mid.x + d.z * mid.y) / (2 * PI)), 0.5 - 0.5 * d.y); }

static const uint BLOCK = 254;   // a folder: the ground its files stand on

// a block lies under all its files: near an edge the file wins, and the inner block over the outer one
Tile tileAt(float2 uv) {
    float2 wu = float2(uv.x + round(mid.z - uv.x), uv.y);   // the close-up may reach over the seam of the map
    Tile r = (Tile)0; bool done = false;
    if (win.z > win.x && inside(wu, win)) {
        int2 c = clamp((int2)((wu - win.xy) / (win.zw - win.xy) * float2(4096, 1024)), 0, int2(4095, 1023));
        uint j = ids2.Load(int3(c, 0)), under = 0xFFFFFFFF;
        if (j != 0xFFFFFFFF) { r = tiles2[j]; done = true; if (inside(uv, r.r)) { if ((r.kind & 255) != BLOCK) return r; under = j; } }
        [loop] for (int k = 0; k < 9; k++) {
            uint o = ids2.Load(int3(clamp(c + int2(k % 3 - 1, k / 3 - 1), 0, int2(4095, 1023)), 0));
            if (o == 0xFFFFFFFF || o == under) continue;
            Tile q = tiles2[o];
            if (!inside(uv, q.r)) continue;
            if ((q.kind & 255) != BLOCK) return q;
            if (under == 0xFFFFFFFF || o > under) { under = o; r = q; done = true; }
        }
        if (done) return r;
    }
    int2 at = min((int2)(uv * DIM), (int2)DIM - 1);
    uint i = ids.Load(int3(at, 0)), low = 0xFFFFFFFF;
    r = tiles[i];
    if (inside(uv, r.r)) { if ((r.kind & 255) != BLOCK) return r; low = i; }
    [loop] for (int n = 0; n < 9; n++) {
        int2 b = at + int2(n % 3 - 1, n / 3 - 1);
        b = int2((b.x + (int)DIM.x) % (int)DIM.x, clamp(b.y, 0, (int)DIM.y - 1));
        uint o = ids.Load(int3(b, 0));
        if (o == low) continue;
        Tile q = tiles[o];
        if (!inside(uv, q.r)) continue;
        if ((q.kind & 255) != BLOCK) return q;
        if (low == 0xFFFFFFFF || o > low) { low = o; r = q; }
    }
    return r;
}

// distance along the surface from uv to the four sides of an area
float4 sides(float2 uv, float4 r, float s, float len) {
    return float4((uv.x - r.x) * 2 * PI * s, (uv.y - r.y) * 2 / s, (r.z - uv.x) * 2 * PI * s, (r.w - uv.y) * 2 / s) * len;
}

float4 psFractal(float4 pos : SV_Position) : SV_Target {
    float2 sp = float2(pos.x + size.z - size.x * 0.5, size.y * 0.5 - pos.y - size.w) / size.y * 2 * tanv;
    float3 rd = turn(normalize(float3(sp, -1)));
    float px = 2 * tanv / size.y;
    float2 st = pos.xy / size.xy - 0.5;
    float3 back = bg.rgb * (1.15 - 0.9 * dot(st, st));
    const float R = 1.35;
    float b = dot(eye, rd), h = b * b - dot(eye, eye) + R * R;
    if (h < 0) return float4(back, 1);
    float t = max(0, -b - sqrt(h)), tEnd = -b + sqrt(h), close = 1;
    float4 trap = 1; bool hit = false; int steps = 0;
    [loop] for (; steps < 190 && t < tEnd; steps++) {
        float d = de(eye + rd * t, trap);
        close = min(close, d / t);
        if (d < max(px * t * 0.5, 1e-6)) { hit = true; break; }
        t += d;
    }
    if (!hit) return float4(back + float3(0.10, 0.20, 0.42) * exp(-close * 38) * 0.55 * smoothstep(0, 0.5, h), 1);

    float3 p = eye + rd * t;
    float len = length(p), foot = px * t, e = max(foot * 0.6, 2e-6);
    float4 no; const float2 o = float2(1, -1);
    float3 n = (o.xyy * de(p + o.xyy * e, no) + o.yyx * de(p + o.yyx * e, no) + o.yxy * de(p + o.yxy * e, no) + o.xxx * de(p + o.xxx * e, no) + 1e-20);

    n = dot(n, n) > 1e-24 ? normalize(n) : -rd;               // deep in a fold there is no slope to measure
    if (dot(n, rd) > 0) n = normalize(n - rd * dot(n, rd) * 1.05);
    if (shape.x == 0 && !any(shape.yzw)) n = p / len;         // the plain sphere

    // which file is it?
    float3 dir = p / len;
    float2 uv = uvOf(dir);
    float s = max(sqrt(saturate(1 - dir.y * dir.y)), 0.004);
    Tile tl = tileAt(uv);
    float3 col = rgb(tl.color);
    if (hiExt != 0xFFFFFFFF && tl.ext != hiExt) col = dot(col, float3(0.3, 0.5, 0.2)) * 0.10;
    float4 ds = sides(uv, tl.r, s, len);
    float4 lv = float4(tl.edges & 255, (tl.edges >> 8) & 255, (tl.edges >> 16) & 255, tl.edges >> 24);
    float4 wide = lv < 1.5 ? min(0.012, foot * 3.6) : lv < 2.5 ? min(0.0060, foot * 2.2) : lv < 3.5 ? min(0.003, foot * 1.5) : min(0.0016, foot * 1.1);
    float4 wall4 = saturate((wide - ds) / max(foot, 1e-6) + 0.5) * saturate(wide / foot);
    float wall = max(max(wall4.x, wall4.y), max(wall4.z, wall4.w));
    float4 outer = lv < 1.5 ? wall4 : 0;
    float seam = max(max(outer.x, outer.y), max(outer.z, outer.w));
    float bevel = min(min(ds.x, ds.z) / max(ds.x + ds.z, 1e-6), min(ds.y, ds.w) / max(ds.y + ds.w, 1e-6)) * 2;
    col *= 0.70 + 0.42 * smoothstep(0, 0.7, bevel);           // every file is a cushion
    col = lerp(col, col * 0.10, wall);
    if (moving) {   // one pass per frame: far away the averaged colours keep it from sparkling
        float2 gx = float2(foot / (2 * PI * s * len), 0), gy = float2(0, foot * s / (2 * len));
        float3 mip = pow(abs(mips.SampleGrad(smp, uv, gx * 0.8, gy * 0.8).rgb), 2.2);
        col = lerp(col, mip, smoothstep(0.7, 1.5, foot / (2 * PI / DIM.x * len)));
    }

    // light
    float occ = saturate(pow(saturate(trap.w * 1.25), 1.2)) * saturate(1.15 - steps / 160.0);
    col = lerp(col * 0.55, col * 1.10, smoothstep(0.25, 0.95, trap.w));
    float3 L = normalize(turn(float3(-0.55, 0.62, 0.62)));   // the lamp moves with the viewer: no dark side
    float3 L2 = normalize(turn(float3(0.85, -0.25, 0.10)));
    float dif = saturate(dot(n, L)), sh = 1;
    if (dif > 0) {
        float ts = foot * 3 + 1e-5;
        [loop] for (int i = 0; i < 28 && ts < 1.2; i++) {
            float4 tr; float d = de(p + n * foot * 1.5 + L * ts, tr);
            sh = min(sh, 10 * d / ts);
            if (sh < 0.01) break;
            ts += clamp(d, foot, 0.2);
        }
        sh = saturate(sh); sh = sh * sh * (3 - 2 * sh);
    }
    float fre = pow(saturate(1 + dot(n, rd)), 3);
    float spec = pow(saturate(dot(n, normalize(L - rd))), 48) * dif * sh;
    float3 light = float3(1.0, 0.93, 0.84) * 2.5 * dif * (0.12 + 0.88 * sh) + float3(0.42, 0.55, 0.85) * (0.42 + 0.30 * n.y) * (0.25 + 0.75 * occ)
                 + float3(0.85, 0.42, 0.75) * 0.40 * saturate(dot(n, L2)) * occ;
    light *= 0.18 + 0.82 * occ;
    float3 c = col * light + spec * 0.35 * occ + fre * float3(0.30, 0.45, 0.85) * 0.35 * occ;
    c = lerp(c, float3(0.95, 0.97, 1.0) * (0.35 + 0.65 * occ), seam * 0.85);   // borders between the large folders
    if (hov.x >= 0 && !inside(uv, hov)) c *= inside(uv, grp) ? 0.62 : 0.20;    // the rest steps back

    // what is under the cursor or selected
    float line_ = foot * 2.6;
    if (inside(uv, hov)) {
        float4 g = sides(uv, hov, s, len); float m = min(min(g.x, g.y), min(g.z, g.w));
        c = lerp(c * 1.15 + 0.02, float3(1, 0.93, 0.60), saturate((line_ - m) / foot + 0.5) * 0.9);
    }
    if (inside(uv, sel)) {
        float4 g = sides(uv, sel, s, len); float m = min(min(g.x, g.y), min(g.z, g.w));
        c = lerp(c, float3(1.4, 1.4, 1.4), saturate((line_ * 1.3 - m) / foot + 0.5));
    }
    c = 1 - exp(-c * 1.15);
    return float4(pow(abs(c), 1 / 2.2), 1);
}

)" R"(
// ======================= Death Star =======================
// One plate of the hull is one file, folders are the blocks the plates stand on, with streets between them. shape.yzw: where the dish looks. star: 0 a smooth ball .. 1 finished.
float hash1(uint x) { x = (x ^ 61) ^ (x >> 16); x *= 9; x ^= x >> 4; x *= 0x27d4eb2d; x ^= x >> 15; return (x & 0xFFFFFF) / 16777216.0; }

float dishAt(float3 p) { return lerp(0.327, 0.5, star) - length(p - shape.yzw * 1.327); }
float hull(float3 p) {
    float r = length(p), b = max(r - 1, dishAt(p));
    return max(b, -max(abs(p.y) - 0.015, 1 - 0.035 * star - r));
}

struct Brick { Tile t; float2 uv; float4 d; float s, small, e, low, top, gap, ramp; uint seed, kind; bool block; };  // d: to the four sides, e: to the edge of the plate

Brick brickAt(float3 dir) {
    Brick b;
    b.uv = uvOf(dir); b.t = tileAt(b.uv);
    b.s = max(sqrt(saturate(1 - dir.y * dir.y)), 0.004);
    b.d = sides(b.uv, b.t.r, b.s, 1);
    b.small = min(b.d.x + b.d.z, b.d.y + b.d.w);
    b.kind = b.t.kind & 255; b.block = b.kind == BLOCK;
    b.low = ((b.t.kind >> 8) & 4095) / 2047.5 * mid.w;
    b.seed = (asuint(b.t.r.x) * 73856093) ^ (asuint(b.t.r.y) * 19349663);
    float x = min(b.d.x, b.d.z), y = min(b.d.y, b.d.w);
    if (b.block) {
        b.gap = 0; b.e = min(x, y); b.top = (b.t.kind >> 20) / 2047.5 * mid.w - b.low;
        b.ramp = min(0.3 * b.top, 0.01 * b.small);
    } else {
        b.gap = min(0.0012 * mid.w / 0.014, 0.05 * b.small); x -= b.gap; y -= b.gap;
        b.e = min(min(x, y), (x + y - min(0.2 * b.small, 0.06)) * 0.7071);
        b.top = min(mid.w, 0.16 * b.small) * (0.45 + 0.55 * hash1(b.seed));
        b.ramp = min(0.045 * b.small, mid.w * 0.5);
    }
    return b;
}
float calm(float3 p) { return saturate((abs(p.y) - 0.022) / 0.006) * saturate(abs(dishAt(p)) / 0.012); }
float rise(float3 p) {
    Brick b = brickAt(normalize(p));
    return calm(p) * (b.low + b.top * saturate(b.e / max(1e-9, b.ramp)));
}

// The pattern on a plate says what the file is. q: from the middle, in short sides; h: half of the plate; a: a pixel.
float ink(uint kind, float2 q, float2 h, float a, uint seed) {
    float r = length(q), m = 1; float2 k = h - abs(q), g; float rim = min(k.x, k.y);
    [branch] switch (kind) {
    case 1: g = abs(frac(q * 5) - 0.5) / 5; m = max(min(0.1 - g.x, 0.1 - g.y) - 0.012, 0.12 - rim); break;                      // pictures: solar cells
    case 2: m = max(abs(k.y - 0.15) - 0.05, abs(frac(q.x * 6) - 0.5) / 6 - 0.045); break;                                       // video: film
    case 3: m = max(abs(frac(r * 9) - 0.5) / 9 - 0.016, r - 0.36); break;                                                       // sound: a speaker
    case 4: m = abs(min(abs(q.x), abs(q.y)) - 0.07) - 0.012; break;                                                             // archives: a crate with belts
    case 5: m = max(max(abs(frac(q.y * 8) - 0.5) / 8 - 0.018, 0.14 - rim), (q.x + h.x) - (0.25 + 1.5 * h.x * hash1(seed + (uint)(int)(floor(q.y * 8) + 50)))); break;  // code: lines
    case 6: m = min(abs(r - 0.30) - 0.022, r - 0.07); break;                                                                    // programs: a hatch
    case 7: m = length(abs(q) - (h - 0.17)) - 0.055; break;                                                                     // libraries: bolts
    case 8: m = max(abs(frac(q.y * 7) - 0.5) / 7 - 0.012, 0.16 - rim); break;                                                   // documents
    case 9: m = max(abs(frac((q.x + abs(q.y)) * 3) - 0.5) / 3 - 0.035, 0.12 - rim); break;                                      // games: chevrons
    case 10: g = abs(frac(float2(q.x + q.y, q.x - q.y) * 3) - 0.5) / 3; m = max(min(g.x, g.y) - 0.010, 0.12 - rim); break;      // 3D models: a lattice
    case 11: g = (frac(q * 6) - 0.5) / 6; m = max(length(g) - 0.035, 0.13 - rim); break;                                        // AI models: dots
    case 14: m = min(abs(r - 0.38) - 0.016, abs(r - 0.12) - 0.016); break;                                                      // disk images: a disc
    case 255: g = abs(frac(q * 9) - 0.5) / 9; m = min(0.0555 - g.x, 0.0555 - g.y) - 0.010; break;                               // files too small to be told apart from here
    default: m = abs(rim - 0.12) - 0.008; break;                                                                                // the rest: a frame
    }
    return saturate(0.5 - m / a);
}

)" R"(
float4 psStar(float4 pos : SV_Position) : SV_Target {
    float2 sp = float2(pos.x + size.z - size.x * 0.5, size.y * 0.5 - pos.y - size.w) / size.y * 2 * tanv;
    float3 rd = turn(normalize(float3(sp, -1)));
    float px = 2 * tanv / size.y, plate = mid.w, top = mid.w * 3;   // top: nothing stands higher
    float2 st = pos.xy / size.xy - 0.5;
    // space
    float3 back = bg.rgb * (0.75 - 0.6 * dot(st, st));
    {
        float3 a = abs(rd), g = a.x > a.y && a.x > a.z ? rd.yzx : a.y > a.z ? rd.zxy : rd;
        float2 q = g.xy / g.z * 70; float2 c = floor(q);
        uint k = (uint)(int)(c.x + 500) * 1973 + (uint)(int)(c.y + 500) * 9277 + (a.x > a.y && a.x > a.z ? 1 : a.y > a.z ? 2 : 3) * 26699 + (g.z > 0 ? 7 : 0);
        float2 o = float2(hash1(k), hash1(k + 17)) * 0.8 + 0.1; float b = hash1(k + 5);
        if (b > 0.72) back += lerp(float3(0.6, 0.75, 1), float3(1, 0.85, 0.65), hash1(k + 9)) * (b - 0.72) * 2.6 * saturate(1.3 - length(q - c - o) / (70 * px) * 0.9);
    }
    float R = 1 + top, b = dot(eye, rd), away = length(eye), h = b * b - (away - R) * (away + R);
    float rim = exp(-max(0, sqrt(max(0, dot(eye, eye) - b * b)) - 1) * 26);
    if (h < 0) return float4(back + float3(0.16, 0.24, 0.42) * rim * 0.30, 1);
    float t = max(0, -b - sqrt(h)), tEnd = -b + sqrt(h); bool hit = false;
    [loop] for (int i = 0; i < 220 && t < tEnd; i++) {
        float3 p = eye + rd * t; float d = hull(p), eps = px * t * 0.4;
        if (d > top) { t += max(d - top, eps); continue; }
        d -= rise(p);
        if (d < eps) { hit = true; break; }
        t += max(min(d * 0.6, plate * 0.3), eps);
    }
    if (!hit) return float4(back + float3(0.16, 0.24, 0.42) * rim * 0.30, 1);

    float3 p = eye + rd * t; float len = length(p), foot = px * t, e = max(foot * 0.7, 5e-7);
    float3 n = 0;
    [loop] for (int c4 = 0; c4 < 4; c4++) {
        float3 o = 0.5773 * (2 * float3((((c4 + 3) >> 1) & 1), ((c4 >> 1) & 1), (c4 & 1)) - 1), at = p + o * e;
        n += o * (hull(at) - rise(at));
    }
    n = dot(n, n) > 1e-24 ? normalize(n) : p / len;

    Brick x = brickAt(p / len);
    bool trench = abs(p.y) < 0.0152 && len < 1 - 0.004 * star; float dd = dishAt(p); bool bowl = dd > -0.003 && star > 0;
    float h0 = hash1(x.seed + 1), across = x.small / foot, fine = saturate(across / 16 - 0.5);

    // painted metal: the colour of the folder, a shade for every file
    float3 tint = rgb(x.t.color);
    if (hiExt != 0xFFFFFFFF && x.t.ext != hiExt) tint = dot(tint, float3(0.3, 0.5, 0.2)) * 0.10;
    float3 metal = float3(0.33, 0.35, 0.38) * (0.70 + 0.55 * h0);
    float3 col = lerp(metal, tint * (0.55 + 0.5 * tint), 0.66) * (0.80 + 0.25 * hash1(x.seed + 4));
    float2 hs = float2(x.d.x + x.d.z, x.d.y + x.d.w) * 0.5 / x.small, q2 = float2(x.d.x - x.d.z, x.d.y - x.d.w) * 0.5 / x.small;
    if (x.block) col *= 0.42;                                  // the ground: streets and the rims of the blocks
    if (fine > 0 && x.e > 0 && !x.block) col *= 1 - 0.42 * fine * ink(x.kind, q2, hs, 1 / across, x.seed);
    float groove = saturate(0.5 - x.e / foot) * (x.block ? 0 : saturate(x.gap * 2 / foot));
    col *= 1 - 0.78 * groove;

    float3 L = normalize(turn(float3(-0.78, 0.46, 0.42))), L2 = normalize(turn(float3(0.9, -0.3, 0.05)));
    float dif = saturate(dot(n, L)), sh = 1;
    if (dif > 0) {
        float ts = foot * 2 + top * 1.2;
        [loop] for (int j = 0; j < 20 && ts < 0.9; j++) { float d = hull(p + n * top + L * ts); sh = min(sh, 14 * d / ts); if (sh < 0.01) break; ts += clamp(d, 0.012, 0.15); }
        sh = saturate(sh);
    }
    float occ = (trench ? 0.45 : 1) * (1 - 0.5 * groove);
    float fre = pow(saturate(1 + dot(n, rd)), 4), spec = pow(saturate(dot(n, normalize(L - rd))), 40) * dif * sh;
    float3 c = col * (float3(1, 0.96, 0.90) * 2.7 * dif * (0.04 + 0.96 * sh) + float3(0.30, 0.38, 0.58) * 0.50 * occ + float3(0.5, 0.6, 1.0) * 0.45 * saturate(dot(n, L2)) * occ)
             + spec * 0.30 * (1 - groove) + fre * float3(0.30, 0.42, 0.75) * 0.30;

    // light: in the grooves round the large folders, a lamp on some plates, the trench, the dish
    float3 glow = 0;
    if (x.block && x.t.edges > 0 && !trench && !bowl) {
        // a line of light round the foot of every block, brighter for the large folders, and lamps along the rim
        float k = 1.0 / (1 << min(x.t.edges - 1, 5)), w1 = 0.0030 * k * plate / 0.014;
        float3 lamp = x.t.edges == 1 ? float3(1.0, 0.97, 0.92) * 1.7 : x.t.edges == 2 ? tint * 1.5 + 0.12 : tint * 0.7;
        float thin = saturate(w1 / foot * 1.5 + (x.t.edges == 1 ? 1 : x.t.edges == 2 ? 0.35 : 0));
        glow += lamp * star * thin * saturate((max(w1, foot * 0.8) - x.e) / foot + 0.5);
        float along = (min(x.d.x, x.d.z) < min(x.d.y, x.d.w) ? x.d.y : x.d.x) / (0.010 * max(k, 0.25)), cell = floor(along);
        float2 off = float2((frac(along) - 0.5) * 0.010 * max(k, 0.25), x.e - x.ramp - 0.0012 * k);
        if (hash1(x.seed + (uint)(int)cell * 31) > 0.5) glow += float3(1, 0.80, 0.45) * 1.8 * star * saturate(1.2 - length(off) / (0.0007 * k)) * saturate(0.0014 * k / foot);
    }
    if (!trench && !x.block && fine > 0 && h0 > 0.55) {
        float2 a = (hs - 0.11) * float2(hash1(x.seed + 7) > 0.5 ? 1 : -1, hash1(x.seed + 8) > 0.5 ? 1 : -1);
        float s = max(0.020, 0.6 / across);
        glow += lerp(float3(1, 0.80, 0.45), float3(0.65, 0.85, 1), step(0.75, hash1(x.seed + 9))) * 1.6 * saturate(1.5 - length(q2 - a) / s) * (0.020 / s) * fine;
    }
    if (trench) {
        float lon = (atan2(p.z, p.x) / (2 * PI) + 0.5) * 420, k = floor(lon), f = abs(frac(lon) - 0.5);
        c *= 0.55 + 0.35 * step(0.42, f);
        if (hash1((uint)k + 77) > 0.45) glow += float3(1, 0.78, 0.42) * 1.1 * saturate((0.22 - f) * 0.015 / foot + 0.5) * smoothstep(0.013, 0.002, abs(abs(p.y) - 0.006));
    }
    if (bowl) {
        float a = acos(clamp(dot(p / len, shape.yzw), -1, 1)) / 0.33, ring = abs(frac(a * 5 + 0.5) - 0.5) / 5 * 0.33;
        c *= lerp(1, 0.55, saturate((0.0018 - ring) / foot + 0.5));
        glow += float3(0.18, 1.0, 0.35) * star * (0.9 * exp(-a * a * 60) * 2.2 + 0.16 * exp(-a * a * 6));
    }
    // what is under the cursor or selected
    if (hov.x >= 0) {
        if (inside(x.uv, hov)) {
            float4 g = sides(x.uv, hov, x.s, 1); float m = min(min(g.x, g.y), min(g.z, g.w));
            c = c * 1.3 + tint * 0.12;
            glow = max(glow, float3(1, 0.93, 0.60) * 2 * saturate((foot * 2.4 - m) / foot + 0.5));
        } else { float k = inside(x.uv, grp) ? 0.60 : 0.22; c *= k; glow *= k; }
    }
    if (inside(x.uv, sel)) {
        float4 g = sides(x.uv, sel, x.s, 1); float m = min(min(g.x, g.y), min(g.z, g.w));
        glow = max(glow, 2.4 * saturate((foot * 3 - m) / foot + 0.5));
    }
    c = 1 - exp(-(c + glow) * 1.15);
    return float4(pow(abs(c), 1 / 2.2), 1);
}

float4 psCopy(float4 pos : SV_Position) : SV_Target { return float4(src.SampleLevel(lin, (pos.xy - size.xy) * size.zw * hov.xy, 0).rgb, 1); }
)";
