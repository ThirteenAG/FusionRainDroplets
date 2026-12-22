// ---------------------------------------------------------------------------
// A drop of the rain on Direct3D 8, where the shaders of Direct3D 9 and above
// cannot be used: the shape of the drop out of the atlas, the copy of the frame
// behind it, and the light that drop gathered out of the frame around it, in one
// pass of a shader of model 1.
//
// It is the maths of source/shaders/d3d9/drops.hlsl, written for a shader
// that has four texture coordinate registers, eight arithmetic instructions and
// no branches at all. The light is not found per pixel here - a shader of model
// 1 cannot afford the taps that needs - it is gathered into a field an eighth of
// the target in each direction before the drops are drawn (see lightPS8.hlsl and
// blurPS8.hlsl) and this shader reads that field with one tap.
//
//   COLOR0     the colour and the alpha of the drop
//   COLOR1.w   how much of the light around it the drop takes: 1 for a lens,
//              0 for a drop that is not one, a half for a flake of snow
//   COLOR1.rgb the milk of a flake of snow, which lifts it towards white; none
//              for a drop of water
//   TEXCOORD0  the shape of the drop in the atlas of shapes
//   TEXCOORD1  where in the copy of the frame behind the drop it samples
//   TEXCOORD2  where on the screen the drop is, which is where its light is
//   c0.x       how much of the brightest light of the frame a drop does not take
//   c0.w, c1.w how much steeper the edge of a drop is and what that moves it by:
//              none for a soft drop, which fades out from its middle, and an edge
//              for a clear one
// ---------------------------------------------------------------------------
sampler maskSampler  : register(s0);
sampler sceneSampler : register(s1);
sampler lightSampler : register(s2);
float4 params : register(c0);
float4 edge : register(c1);

float4 main(float4 color : COLOR0, float4 lens : COLOR1, float4 atlas : TEXCOORD0,
    float4 scene : TEXCOORD1, float4 screen : TEXCOORD2) : COLOR
{
    float4 mask = tex2D(maskSampler, atlas.xy);
    float3 frame = tex2D(sceneSampler, scene.xy).rgb;
    float3 light = tex2D(lightSampler, screen.xy).rgb * lens.w + lens.rgb;

    // How much of the light of the frame a drop of clear water takes: twice a faint
    // one, and less and less of a brighter one, so that a drop next to a bright light
    // keeps some of the picture it shows and does not turn into a white disc.
    light = 2 * light * (1 - light * params.x);

    // What the drop shows of the frame behind it is lifted by the light, and by
    // the part of it the frame is missing: a drop in a frame that is already
    // bright does not turn white, and the colour of a lamp still comes through
    // where the frame around the drop is dark. The same thing the renderers of
    // Direct3D 10 and above do with backdrop + light * (1 - backdrop).
    color.a *= saturate(mask.a + mask.a * params.w + edge.w);
    color.rgb *= mask.rgb * (frame + light * (1 - frame));
    return color;
}
