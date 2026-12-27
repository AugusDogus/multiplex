// The interface, with holes where the video shows.
Texture2D<float4> pixels : register(t0);
SamplerState smooth : register(s0);

float4 main(float4 at : SV_Position, float2 uv : TEXCOORD) : SV_Target {
  return pixels.Sample(smooth, uv);
}
