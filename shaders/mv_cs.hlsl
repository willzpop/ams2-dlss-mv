// AMS2 camera motion vectors + full-width depth, one thread per back-buffer pixel.
//
// AMS2 renders each screen of a triple setup on its own, into the same depth
// buffer. The add-on copies that depth after each screen's pass (D0 = left,
// D1 = centre, D2 = right) and passes each screen's camera here. This pass
// builds what DLSS needs at back-buffer size (7680x1440 = three 2560 thirds):
//   OutDepth  the screen's hardware depth (0 near .. 1 sky, not reversed)
//   OutMV     motion vector in back-buffer UV, pointing to where the pixel
//             was last frame: prev_uv = uv + mv
// Matrices are DirectX row-major with row vectors: clip = world * ViewProj.

cbuffer C : register(b0)
{
	float4 M[24];      // third t: rows t*8+0..3 = inverse ViewProj (this frame), rows t*8+4..7 = ViewProj (last frame)
	float4 ValidNear;  // xyz: 1 if that third has both cameras, w: near plane distance
	float4 Params;     // x: cockpit distance (m), y: out width, z: out height, w: 1 = motion vectors off (zero)
	float4 SrcSize[3]; // each screen's area in its depth copy: xy size, zw top-left corner
};

Texture2D<float> D0 : register(t0);
Texture2D<float> D1 : register(t1);
Texture2D<float> D2 : register(t2);
RWTexture2D<float2> OutMV : register(u0);
RWTexture2D<float> OutDepth : register(u1);

float4 RowMul(float4 v, uint b)
{
	return v.x * M[b] + v.y * M[b + 1] + v.z * M[b + 2] + v.w * M[b + 3];
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= (uint)Params.y || id.y >= (uint)Params.z)
		return;

	const float2 uv = (float2(id.xy) + 0.5) / Params.yz;
	const uint k = min((uint)(uv.x * 3.0), 2u);
	const float2 luv = float2(uv.x * 3.0 - k, uv.y);
	const int3 p = int3(int2(SrcSize[k].zw) + min(int2(luv * SrcSize[k].xy), int2(SrcSize[k].xy) - 1), 0);

	float d, valid;
	if (k == 0)      { d = D0.Load(p); valid = ValidNear.x; }
	else if (k == 1) { d = D1.Load(p); valid = ValidNear.y; }
	else             { d = D2.Load(p); valid = ValidNear.z; }
	OutDepth[id.xy] = d;

	float2 mv = 0;
	if (valid > 0.5 && Params.w < 0.5)
	{
		// view-space distance: AMS2's projection stores 1 - near/z
		const float zview = ValidNear.w / max(1.0 - d, 1e-7);
		// the cockpit moves with the camera, so it stays where it is on screen
		if (zview >= Params.x)
		{
			const float4 world = RowMul(float4(luv.x * 2.0 - 1.0, 1.0 - luv.y * 2.0, d, 1.0), k * 8);
			const float4 prev = RowMul(world, k * 8 + 4);
			if (prev.w > 1e-6)
			{
				const float2 pl = float2(prev.x / prev.w * 0.5 + 0.5, 0.5 - prev.y / prev.w * 0.5);
				mv = float2((k + pl.x) / 3.0, pl.y) - uv;
			}
		}
	}
	OutMV[id.xy] = mv;
}
