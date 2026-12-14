// ---------------------------------------------------------------------------
// The glints of a flake of snow on Direct3D 8, drawn over the flakes in a pass of their
// own: the edge of a speck of ice shows the light that is further off on the side it
// faces, see source/shaders/d3d10/drops.hlsl. flakePS8.hlsl draws the clear ice itself
// and has no instruction left for it.
//
// The light is looked for at three distances, in the small copy of the frame the light
// of the rain is found in too (see D3D8Backend::RenderFrameField): a lamp is as wide as a
// texel or two there, so an edge finds it without having to point at it exactly. Only
// what is brighter than the frame behind the flake is a glint, so a flake in an even
// frame has none and nothing glows by itself.
//
// Built for a shader of model 1.4 alone: model 1.1 cannot read a texture where another
// one says.
//
//   COLOR0     the life of the flake, in its alpha
//   TEXCOORD0  the flake in the atlas
//   TEXCOORD2  where on the screen the pixel is
//   c0.xy/.zw  how far off the light is looked for, for half a normal,
//   c1.xy      and the furthest of the three
// ---------------------------------------------------------------------------
sampler maskSampler   : register(s0);
sampler behindSampler : register(s1);
sampler nearSampler   : register(s2);
sampler middleSampler : register(s3);
sampler farSampler    : register(s4);
float4 reach : register(c0);
float4 furthest : register(c1);

float4 main(float4 color : COLOR0, float4 atlas : TEXCOORD0, float4 scene : TEXCOORD1, float4 screen : TEXCOORD2) : COLOR
{
    float4 ice = tex2D(maskSampler, atlas.xy);
    float2 normal = ice.rg - 0.5;

    float3 behind = tex2D(behindSampler, screen.xy).rgb;
    float3 facing = max(max(tex2D(nearSampler, screen.xy + normal * reach.xy).rgb,
        tex2D(middleSampler, screen.xy + normal * reach.zw).rgb),
        tex2D(farSampler, screen.xy + normal * furthest.xy).rgb);

    float edge = 1 - ice.b;
    return float4(saturate(facing - behind) * edge * 2, color.a * ice.a);
}
