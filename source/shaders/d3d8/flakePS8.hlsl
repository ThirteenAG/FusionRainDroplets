// ---------------------------------------------------------------------------
// A flake of snow on Direct3D 8, clear ice as far as a shader of model 1 goes: see
// source/shaders/d3d10/drops.hlsl for the whole of it. The atlas is a map of the ice of
// a flake: its normal (rg), how thick it is (b), and where there is ice at all (a).
//
//   - a speck shows the frame from close to it, bent by its normal: the bend of an index
//     of 0.8 is near enough a line in the normal here. Half of it is what is behind
//     it, so a speck next to something dark is not a dark spot,
//   - the edges that face up are brighter than the frame they are in front of, and those
//     that face a light glint in a pass of their own, see glintPS8.hlsl,
//   - between the specks is the frame and nothing else.
//
// There is no room to turn the frame into light and back. A shader of model 1.1 cannot
// read a texture where another one says, so its flakes have their bright edges only.
//
//   COLOR0     the life of the flake, in its alpha
//   TEXCOORD0  the flake in the atlas
//   TEXCOORD1  where the pixel is in the copy of the frame
//   c0.xy      how far a normal of one bends, twice over, the texture holds half of it
//   s2         the copy of the frame once more, a stage reads a texture once
// ---------------------------------------------------------------------------
sampler maskSampler  : register(s0);
sampler sceneSampler : register(s1);
sampler behindSampler : register(s2);
float4 params : register(c0);

#ifndef XRD_REFRACT
#define XRD_REFRACT 1
#endif

float4 main(float4 color : COLOR0, float4 atlas : TEXCOORD0, float4 scene : TEXCOORD1) : COLOR
{
    float4 ice = tex2D(maskSampler, atlas.xy);

#if XRD_REFRACT
    float2 normal = ice.rg - 0.5;
    float3 behind = tex2D(behindSampler, scene.xy).rgb;
    float3 bent = tex2D(sceneSampler, scene.xy + normal * params.xy).rgb;
    float3 light = lerp(bent, behind, 0.5);
#else
    float3 light = tex2D(sceneSampler, scene.xy).rgb;
#endif

    float3 up = saturate(0.5 - ice.g) * (1 - ice.b);
    return float4(light * (1 + 2 * up), color.a * ice.a);
}
