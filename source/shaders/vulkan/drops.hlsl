// ---------------------------------------------------------------------------
// The shader of the Vulkan backend.
//
// This is the basic atlas/backdrop modulation path. The descriptor bindings
// match VulkanBackend's pipeline layout.
//
//     binding 0  the constants (projection, scene texture coordinates, mode)
//     binding 1  the copy of the frame behind the drops
//     binding 2  the atlas of the drop shapes
//     binding 3  the sampler both textures use
//
// The vertex layout is the Xrd::Vertex of the renderer:
//     location 0  float3 position
//     location 1  float4 color      (B8G8R8A8_UNORM in memory)
//     location 2  float2 atlas      (into the drop shapes)
//     location 3  float2 scene      (into the copy of the frame)
//
// tools/BuildShaders.ps1 uses Vulkan SDK DXC when this source changes. Verified
// bytecode in source/shaders/generated/vulkan/spirv.h ships with the repository,
// so ordinary builds do not require the Vulkan SDK.
// ---------------------------------------------------------------------------

struct VSInput
{
    float3 position : POSITION;
    float4 color : COLOR;
    float2 atlas : TEXCOORD0;
    float2 scene : TEXCOORD1;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float4 color : COLOR;
    float2 atlas : TEXCOORD0;
    float2 scene : TEXCOORD1;
};

[[vk::binding(0, 0)]] cbuffer XrdConstants : register(b0)
{
    float4x4 projection;
    float4 uvOffset;
    float4 uvScale;
    float4 sceneMode;
};

[[vk::binding(1, 0)]] Texture2D sceneTexture : register(t0);
[[vk::binding(2, 0)]] Texture2D maskTexture : register(t1);
[[vk::binding(3, 0)]] SamplerState linearClamp : register(s0);

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.position = mul(projection, float4(input.position, 1.0f));
    output.color = input.color;
    output.atlas = input.atlas;
    output.scene = input.scene * uvScale.xy + uvOffset.xy;
    return output;
}

// The frame turned into light, the way an exposure would see it, and back.
float3 ToLight(float3 c) { c = min(c, (float3)0.96f); return c / (1.0f - c); }

// The frame past its own edges, which is the frame turned round there. A drop near an
// edge shows more of the picture than there is on that side of it, and the last row or
// column of the frame drawn out over it would be stripes.
float2 Mirrored(float2 at)
{
    return 1.0f - abs(1.0f - abs(at));
}

// What a drop shows, see source/shaders/d3d10/drops.hlsl: the frame round a point, mixed
// in light over a patch, so that the lamps and the sky in it outweigh its shade.
float3 LensLight(float2 at, float2 reach)
{
    // the level of the copy of the frame whose texels fill the gaps between the reads
    float width, height, levels;
    sceneTexture.GetDimensions(0, width, height, levels);
    float patch = log2(max(reach.y * height * 0.75f, 1.0f));

    float3 light = 2.0f * ToLight(sceneTexture.SampleLevel(linearClamp, Mirrored(at), patch).rgb);
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float turn = (float(i) + 0.5f) * 0.785398f;
        float2 way = float2(cos(turn), sin(turn)) * reach;
        light += ToLight(sceneTexture.SampleLevel(linearClamp, Mirrored(at + way), patch).rgb);
        light += ToLight(sceneTexture.SampleLevel(linearClamp, Mirrored(at + way.yx * 0.5f), patch).rgb);
    }
    light /= 18.0f;
    return light / (1.0f + light);
}

// The light of a speck of ice of a flake of snow, see source/shaders/d3d10/drops.hlsl:
// it shows the frame from close to it, bent by its normal, and its edge glints with the
// light of what is further off on the side it faces. n is its normal in the copy of the
// frame, up how much it faces up, height how thick it is (none at its edge), frost how
// much light the thickest ice scatters.
float3 FlakeLight(float2 at, float2 n, float up, float height, float frost, float2 reach)
{
    float nz = sqrt(max(1.0f - dot(n, n), 0.0f));
    float2 bend = -(sqrt(1.0f - 0.64f * (1.0f - nz * nz)) - 0.8f * nz) * n * 0.48f;

    float3 behind = ToLight(sceneTexture.SampleLevel(linearClamp, at, 0).rgb);
    float3 through = max(ToLight(sceneTexture.SampleLevel(linearClamp, at + bend, 0).rgb), behind * 0.6f);

    // the light around the flake
    float3 around = (float3)0.0f;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float turn = (float(i) + 0.5f) * 0.785398f;
        around += ToLight(sceneTexture.SampleLevel(linearClamp, at + float2(cos(turn), sin(turn)) * (0.02f + 0.025f * float(i % 2)), 0).rgb);
    }
    around *= 0.125f;

    // what its edge finds, of a part of the frame and not of a point of it
    float2 side = float2(-n.y, n.x) * reach * 0.15f;
    float3 facing = (float3)0.0f;
    [unroll] for (int j = 1; j <= 3; ++j)
    {
        float2 far = at + n * reach * float(j);
        facing = max(facing, 0.5f * (ToLight(sceneTexture.SampleLevel(linearClamp, far + side * float(j), 0).rgb) + ToLight(sceneTexture.SampleLevel(linearClamp, far - side * float(j), 0).rgb)));
    }

    float edge = clamp(1.0f - height, 0.0f, 1.0f);
    edge = lerp(0.25f, 1.0f, edge * edge);
    up = clamp(up * 1.5f, 0.0f, 1.0f);

    float3 light = lerp(through, max(facing * 2.0f - behind, through), edge * 0.85f);
    light += around * (edge * 1.6f * up * up + frost * height * height);
    return light / (1.0f + light);
}

float4 PSMain(VSOutput input) : SV_TARGET
{
    float4 mask = maskTexture.Sample(linearClamp, input.atlas);
    float2 lens = max(0.05f * sceneMode.z * float2(sceneMode.w, 1.0f), 0.5f * fwidth(input.scene));

    float4 color = input.color * mask;

    // sceneMode.x is the frost of a flake of snow, .y turns the sampling off,
    // .z is how blurred a drop is and .w the height of the frame over its width
    float3 backdrop = 1.0f;
    if (sceneMode.y > 0.5f)
        backdrop = LensLight(input.scene, lens);

    // A flake of snow: clear ice where the atlas has any, and the frame between its
    // specks. The normals of the atlas (rg) are turned the way the flake lies.
    [branch] if (sceneMode.x > 0.0f)
    {
        float2 right = ddx(input.atlas);
        float2 down = ddy(input.atlas);
        float2 scale = float2(ddx(input.scene.x), ddy(input.scene.y));
        if (mask.a < 0.004f)
            discard;

        // along the screen, the way the frame goes
        float2 normal = mask.rg * 2.0f - 1.0f;
        normal = float2(dot(normal, right / max(length(right), 1e-8f)), dot(normal, down / max(length(down), 1e-8f)));
        float up = -normal.y;
        normal *= sign(scale);
        float2 reach = 0.12f * float2(abs(scale.x / max(abs(scale.y), 1e-8f)), 1.0f);
        color.rgb = input.color.rgb * FlakeLight(input.scene, normal, up, mask.b, sceneMode.x, reach);
    }
    else
        color.rgb *= backdrop;
    return color;
}
