// ---------------------------------------------------------------------------
// The picture a soft drop shows, on Direct3D 8: the frame blurred over a patch,
// with the lamps and the sky of the patch outweighing its shade.
//
// The renderers of Direct3D 9 and above mix the patch in light, before the frame
// is tone mapped, which a target of a byte a channel cannot hold. The spread of
// the patch stands in for it: the average of the squares less the square of the
// average is nothing where the patch is the same all over and large where there
// is a lamp in the dark, so the average is lifted by it.
//
//   TEXCOORD0  the frame averaged over the patch
//   TEXCOORD1  the squares of the frame averaged over the same patch
// ---------------------------------------------------------------------------
sampler averageSampler : register(s0);
sampler squareSampler  : register(s1);

float4 main(float4 average : TEXCOORD0, float4 square : TEXCOORD1) : COLOR
{
    float4 value = tex2D(averageSampler, average.xy);
    float4 spread = tex2D(squareSampler, square.xy) - value * value;
    return value + 2 * spread;
}
