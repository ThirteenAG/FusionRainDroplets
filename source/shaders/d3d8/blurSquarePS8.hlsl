// ---------------------------------------------------------------------------
// The same four taps as blurPS8.hlsl, averaged after each of them is squared: how
// much light a patch of the frame holds, next to how bright it is on average. The
// two together are what softPS8.hlsl makes the picture of a soft drop of.
//
//   c0.x  the weight of one tap, a quarter for the average of the four
// ---------------------------------------------------------------------------
sampler tap0 : register(s0);
sampler tap1 : register(s1);
sampler tap2 : register(s2);
sampler tap3 : register(s3);
float4 params : register(c0);

float4 main(float4 right : TEXCOORD0, float4 left : TEXCOORD1,
    float4 up : TEXCOORD2, float4 down : TEXCOORD3) : COLOR
{
    float4 a = tex2D(tap0, right.xy);
    float4 b = tex2D(tap1, left.xy);
    float4 c = tex2D(tap2, up.xy);
    float4 d = tex2D(tap3, down.xy);
    return params.x * (a * a + b * b + c * c + d * d);
}
