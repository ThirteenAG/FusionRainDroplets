
sampler2D maskSampler : register(s0);
sampler2D sceneSampler : register(s1);
sampler2D lightSampler : register(s2);
float4 frame : register(c0); // inverse width/height, scene sampling, the frost of a flake of snow
// how the drop is drawn, see the shader of Direct3D 10: unused, the blur, the
// shapes along a side of the atlas and the scale of the refraction
float4 drop : register(c1);
// the crop of the copy of the frame: scale and offset
float4 crop : register(c2);
// the size of a texel of the atlas
float4 atlasTexel : register(c3);

// ---------------------------------------------------------------------------
// The drop of water on the lens.
//
// The atlas holds the shapes of the drops, and the alpha of a shape is the
// square root of the height of the dome of water it is. The slope of that dome
// is the normal of the surface of the drop, and the frame is refracted through
// it the way light goes into water: with an index of 0.8, the bent ray read the
// given scale of the frame away (7 for rain, about all of the picture across a
// drop, so a drop shows the picture turned round both ways). What the drop
// shows covers the frame behind it with the remaining life of the drop as its
// opacity. Nothing is added: no rim, no highlight, no shading.
//
// The drop is worked out at every pixel, with the softness of a drop worked
// out at a quarter of the resolution of the picture (a cell of four pixels of
// 1080 lines) and stretched over it, which comes from three things:
//
//   - the dome is blurred over a cell, so the edge of a drop and its normals
//     are soft,
//   - a soft drop holds all of the picture in a few of its cells, so what
//     it shows is the picture blurred down to those few cells: the frame is
//     read at the level of its chain that the refraction sweeps over a cell,
//   - the drops are mixed into the frame before the frame is tone mapped, in
//     light, so the sky and the lamps a drop shows outweigh the shade it shows:
//     four reads of the frame are turned back into light and averaged.
//
// A blur of zero is a cell of one pixel, the crisp drop.
// ---------------------------------------------------------------------------

float HeightAt(float2 at, float2 lo, float2 hi)
{
    float inside = all(at >= lo) && all(at <= hi) ? 1 : 0;
    float a = tex2Dlod(maskSampler, float4(clamp(at, lo, hi), 0, 0)).a;
    return a * a * inside;
}

// the height of the dome blurred over a footprint and its slope, see the
// shader of Direct3D 10
float3 SoftHeight(float2 at, float2 rx, float2 ry, float r, float2 lo, float2 hi)
{
    float h00 = HeightAt(at - rx - ry, lo, hi), h10 = HeightAt(at - ry, lo, hi), h20 = HeightAt(at + rx - ry, lo, hi);
    float h01 = HeightAt(at - rx, lo, hi), h11 = HeightAt(at, lo, hi), h21 = HeightAt(at + rx, lo, hi);
    float h02 = HeightAt(at - rx + ry, lo, hi), h12 = HeightAt(at + ry, lo, hi), h22 = HeightAt(at + rx + ry, lo, hi);
    float h = (4 * h11 + 2 * (h10 + h01 + h21 + h12) + h00 + h20 + h02 + h22) / 16;
    float gx = ((h20 + 2 * h21 + h22) - (h00 + 2 * h01 + h02)) / (8 * r);
    float gy = ((h02 + 2 * h12 + h22) - (h00 + 2 * h10 + h20)) / (8 * r);
    return float3(h, gx, gy);
}

float3 ToLight(float3 c) { c = min(c, 0.96); return c / (1 - c); }
float3 ToValue(float3 l) { return l / (1 + l); }

// ---------------------------------------------------------------------------
// A flake of snow on the lens: a cluster of little specks of clear ice, each of them a
// lens that shows the frame from close to it, with edges that glint with the light of
// what is further off. See the shader of Direct3D 10 for how it is worked out and
// source/resources/lenssnowmap.png for the ice.
// ---------------------------------------------------------------------------

// how far a speck bends what it shows, of the reach of a lens
static const float FlakeBend = 0.16;
// how far from the speck its edge finds what it reflects, in heights of the frame
static const float FlakeReach = 0.12;
// How much of what it finds an edge reflects, how much more of it than the frame
// shows, which holds no more than white however bright the light is, and how much
// brighter than the light around the flake the side that faces up is.
static const float FlakeEdge = 0.85;
static const float FlakeGlint = 2.0;
static const float FlakeShine = 1.6;
// how much of the light behind a speck is left on its darkest side
static const float FlakeShade = 0.6;

// the light of the ice at a point of a flake, times how much of the point it covers
float4 FlakeAt(float2 at, float2 lo, float2 hi, float2 axisX, float2 axisY, float2 uv, float2 reach, float near, float far, float3 around, float3 behind)
{
    float4 ice = tex2Dlod(maskSampler, float4(clamp(at, lo, hi), 0, 0));

    // the normal of the speck, turned the way the flake is, on the screen
    float2 n = ice.rg * 2.0 - 1.0;
    n = float2(dot(n, axisX), dot(n, axisY));
    float nz = sqrt(saturate(1.0 - dot(n, n)));
    float2 bend = -(sqrt(1.0 - 0.64 * (1.0 - nz * nz)) - 0.8 * nz) * n * drop.w * FlakeBend;

    float3 through = ToLight(tex2Dlod(sceneSampler, float4(uv + bend * crop.xy, 0, near)).rgb);
    float3 facing = max(ToLight(tex2Dlod(sceneSampler, float4(uv + n * reach, 0, far)).rgb),
        ToLight(tex2Dlod(sceneSampler, float4(uv + n * reach * 3.0, 0, far + 1.0)).rgb));

    // a bend across an outline takes a speck no further down than the side of a clear
    // lens is dark
    through = max(through, behind * FlakeShade);

    float edge = saturate(1.0 - ice.b);
    edge = lerp(0.25, 1.0, edge * edge);
    float up = saturate(-n.y * 1.5);
    float3 light = lerp(through, max(facing * FlakeGlint - behind * (FlakeGlint - 1.0), through), edge * FlakeEdge);
    light += around * (edge * FlakeShine * up * up + frame.w * ice.b * ice.b);

    return float4(light, 1.0) * ice.a;
}

// a flake of snow, see the shader of Direct3D 10
float4 Flake(float4 color, float2 atlas, float2 pixel, float2 lo, float2 hi)
{
    float2 dx = ddx(atlas);
    float2 dy = ddy(atlas);
    float2 axisX = dx / max(length(dx), 1e-8);
    float2 axisY = dy / max(length(dy), 1e-8);

    float lines = 1 / frame.y;
    float2 uv = (pixel + 0.5) * frame.xy * crop.xy + crop.zw;
    float near = log2(max(lines / 540, 1));
    float far = log2(max(lines / 90, 1));
    float2 reach = FlakeReach * float2(frame.x / frame.y, 1) * crop.xy;
    float3 around = ToLight(tex2Dlod(sceneSampler, float4(uv, 0, log2(max(lines / 12, 1)))).rgb);
    float3 behind = ToLight(tex2Dlod(sceneSampler, float4(uv, 0, near)).rgb);

    // four points of the pixel, so the edge of a speck is as fine as the picture
    float4 sum = 0;
    [loop] for (int i = 0; i < 4; ++i)
    {
        float2 o = float2(i < 2 ? -0.25 : 0.25, i % 2 == 0 ? -0.25 : 0.25);
        sum += FlakeAt(atlas + dx * o.x + dy * o.y, lo, hi, axisX, axisY, uv + o * frame.xy * crop.xy, reach, near, far, around, behind);
    }

    float alpha = sum.a * 0.25 * color.a;
    clip(alpha - 1.0 / 255);
    return float4(ToValue(sum.rgb / max(sum.a, 1e-4)), alpha);
}

// The frame past its own edges, which is the frame turned round there. A drop near an
// edge shows more of the picture than there is on that side of it, and the last row or
// column of the frame drawn out over it would be stripes.
float2 Mirrored(float2 at)
{
    return 1.0f - abs(1.0f - abs(at));
}

float4 PSMain(float4 color : COLOR0, float2 atlas : TEXCOORD0, float2 scene : TEXCOORD1,
    float2 pixel : VPOS) : COLOR0
{
    // the water a drop leaves is marked in v and drawn as a film, a drop that
    // gathers the lights around it is marked in u, see the shader of Direct3D 10
    bool trace = atlas.y < 0;
    if (trace) atlas.y += 2;
    bool lens = atlas.x < 0;
    if (lens) atlas.x += 2;

    float2 tile = 1 / max(drop.z, 1);
    float2 base = floor(atlas / tile) * tile;
    float2 lo = base + atlasTexel.xy;
    float2 hi = base + tile - atlasTexel.xy;

    // a flake of snow, which refracts by the 3 of the snow and not by the 7 of
    // the rain, see the shader of Direct3D 10
    if (drop.w < 4 && frame.z > 0.5)
        return Flake(color, atlas, pixel, lo, hi);

    float2 dx = ddx(atlas);
    float2 dy = ddy(atlas);
    float2 perPixel = float2(length(dx), length(dy)) / (tile * 0.6);

    float lines = 1 / frame.y;
    float blur = saturate(drop.y);
    float cell = max(1, blur * 4 * lines / 1080);

    float3 soft = SoftHeight(atlas, dx * cell, dy * cell, cell, lo, hi);
    float h = soft.x;
    float2 slope = soft.yz / perPixel;
    float cover = cell > 1.01 ? smoothstep(0, 0.45, h) : smoothstep(0.01, 0.2, h);

    float2 normal = -0.168 * slope;
    normal *= min(1, 0.5 / max(length(normal), 1e-6));

    // the water a drop leaves is a band along its path, the water of the drop
    // drawn out and shaded as the drops are, see the shader of Direct3D 10
    float2 strip = (atlas - base) / tile;
    float stripLength = 1 / max(length(float2(ddx(strip.x), ddy(strip.x))), 1e-5);
    float stripWidth = 1 / max(length(float2(ddx(strip.y), ddy(strip.y))), 1e-5);
    float halfWidth = 0.5 * stripWidth;
    float beyond = max(abs(strip.x - 0.5) * stripLength - max(0.5 * stripLength - halfWidth, 0), 0);
    float rim = length(float2(beyond, (strip.y - 0.5) * stripWidth)) / max(halfWidth, 1e-3);
    float ridge = saturate(1 - rim * rim);
    float2 acrossScreen = float2(ddx(strip.y), ddy(strip.y));
    acrossScreen /= max(length(acrossScreen), 1e-6);
    float2 stripNormal = acrossScreen * (strip.y * 2 - 1);
    normal = trace ? stripNormal * 0.5 : normal;
    cover = trace ? (cell > 1.01 ? smoothstep(0, 0.45, ridge) : smoothstep(0.01, 0.2, ridge)) : cover;

    float nz = sqrt(saturate(1 - dot(normal, normal)));
    float k = 1 - 0.64 * (1 - nz * nz);
    float2 bend = -(sqrt(max(k, 0)) - 0.8 * nz) * normal * drop.w;
    float2 uv = (pixel + 0.5) * frame.xy * crop.xy + crop.zw + bend * crop.xy;

    // how much of the frame one cell of the drop shows, see the shader of
    // Direct3D 10
    float2 size = 1 / frame.xy;
    float dropPixels = 1 / max(max(perPixel.x, perPixel.y), 1e-4);
    float2 shown = size * (cell / dropPixels) * blur;
    float2 sx = cell > 1.01 ? float2(shown.x, 0) : ddx(uv) * size;
    float2 sy = cell > 1.01 ? float2(0, shown.y) : ddy(uv) * size;
    float l = max(log2(max(max(length(sx), length(sy)), 1)) - 1, 0);

    clip(cover - 0.001);

    // what the drop shows, in light, see the shader of Direct3D 10
    float3 backdrop = 1;
    if (frame.z > 0.5)
    {
        if (cell > 1.01)
        {
            // the picture round the drop, mirrored, see the shader of Direct3D 10
            float2 at = scene;
            float2 reach = float2(frame.x / frame.y, 1) * (0.05 * blur) * crop.xy;
            float patch = log2(max(0.05 * blur * size.y * 0.75, 1));
            float3 light = 2 * ToLight(tex2Dlod(sceneSampler, float4(Mirrored(at), 0, patch)).rgb);
            [unroll] for (int r = 0; r < 8; ++r)
            {
                float angle = r * 0.78539816 + 0.3927;
                float2 way = float2(cos(angle), sin(angle));
                light += ToLight(tex2Dlod(sceneSampler, float4(Mirrored(at + way * reach), 0, patch)).rgb);
                light += ToLight(tex2Dlod(sceneSampler, float4(Mirrored(at + way.yx * reach * 0.5), 0, patch)).rgb);
            }
            backdrop = ToValue(light / 18);
        }
        else
            backdrop = tex2Dlod(sceneSampler, float4(Mirrored(uv), 0, l)).rgb;
    }

    // the lights around the drop, out of the field the backend gathers them
    // into, see the shader of Direct3D 10
    float3 lightOut = 0;
    if (lens && frame.z > 0.5)
    {
        float3 excess = tex2D(lightSampler, (pixel + 0.5) * frame.xy).rgb;
        float grey = dot(excess, float3(0.2126, 0.7152, 0.0722));
        float3 light = max(grey + (excess - grey) * 2.5, 0);
        float lightPeak = max(light.r, max(light.g, light.b));
        lightOut = light * smoothstep(0.03, 0.20, lightPeak);
    }
    float peak = max(lightOut.r, max(lightOut.g, lightOut.b)) * 1.6;
    float3 tint = lightOut * (1.6 * 0.8 / (0.8 + peak));
    backdrop += tint * (1 - backdrop);
    cover = max(cover, cover * saturate(peak * 0.5 + 0.6));

    return float4(backdrop * color.rgb, color.a * cover);
}
