/*
    AMS2_CameraMV.fx - companion of ams2-camera-mv.addon64.

    The add-on computes AMS2's motion vectors (from each screen's camera and
    depth) and a full-width depth buffer, before any technique runs, and binds
    them to the semantics AMS2_MV and DEPTH. This file only gives them the
    names the DLSS 5 bridge looks for (texMotionVectors, ReShade's
    DepthBufferTex), and offers a debug view.

    Keep the technique enabled: it is what makes ReShade load these
    declarations. With "Debug view" at Off it draws nothing.
*/

#include "ReShade.fxh"

uniform int AMS2_Debug <
    ui_type = "combo";
    ui_label = "Debug view";
    ui_items = "Off\0Motion vectors\0Depth (what DLSS gets)\0Motion vectors over image\0";
> = 0;

uniform float AMS2_DebugScale <
    ui_type = "slider";
    ui_label = "Motion vector debug scale";
    ui_min = 1.0; ui_max = 200.0;
> = 40.0;

texture texMotionVectors : AMS2_MV;
sampler sAMS2MV { Texture = texMotionVectors; MagFilter = POINT; MinFilter = POINT; MipFilter = POINT; };

float3 MvColour(float2 mv)
{
    const float2 v = mv * AMS2_DebugScale;
    return saturate(float3(0.5 + v.x, 0.5 + v.y, 0.5 - 0.5 * length(v)));
}

float4 PS_Debug(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const float3 img = tex2D(ReShade::BackBuffer, uv).rgb;
    if (AMS2_Debug == 0)
        return float4(img, 1);
    const float2 mv = tex2D(sAMS2MV, uv).xy;
    if (AMS2_Debug == 1)
        return float4(MvColour(mv), 1);
    if (AMS2_Debug == 2)
    {
        // raw depth is 1 - near/z; show distance on a log scale (white = near, black = far)
        const float d = tex2Dlod(ReShade::DepthBuffer, float4(uv, 0, 0)).x;
        const float z = 0.1 / max(1.0 - d, 1e-6);
        return float4((1.0 - saturate(log2(max(z, 0.1) / 0.1) / 14.0)).xxx, 1);
    }
    return float4(lerp(img, MvColour(mv), saturate(length(mv) * AMS2_DebugScale)), 1);
}

technique AMS2_CameraMV <
    ui_tooltip = "Names the AMS2 camera motion vectors and depth for the DLSS 5 bridge. Keep enabled; Debug view shows them.";
>
{
    pass { VertexShader = PostProcessVS; PixelShader = PS_Debug; }
}
