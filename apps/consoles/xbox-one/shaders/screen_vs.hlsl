// A rectangle over the whole viewport, drawn as a strip of four corners. The
// viewport says where on the screen it goes.
struct Corner {
  float4 at : SV_Position;
  float2 uv : TEXCOORD;
};

Corner main(uint id : SV_VertexID) {
  Corner c;
  c.uv = float2(id & 1, id >> 1);
  c.at = float4(c.uv.x * 2 - 1, 1 - c.uv.y * 2, 0, 1);
  return c;
}
