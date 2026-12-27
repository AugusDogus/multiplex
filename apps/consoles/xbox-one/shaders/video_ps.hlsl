// A decoded YUV 4:2:0 picture.
Texture2D<float> luma : register(t0);
Texture2D<float> cb : register(t1);
Texture2D<float> cr : register(t2);
SamplerState smooth : register(s0);
cbuffer Colors : register(b0) {
  row_major float3x4 to_rgb;
};

float4 main(float4 at : SV_Position, float2 uv : TEXCOORD) : SV_Target {
  float4 yuv = float4(luma.Sample(smooth, uv), cb.Sample(smooth, uv),
                      cr.Sample(smooth, uv), 1);
  return float4(mul(to_rgb, yuv), 1);
}
