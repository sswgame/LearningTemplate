/**
 * @file strand_hair_depth.hlsl
 * @brief 가닥 머리카락의 깊이만 그리기 — 깊이 프리패스와 그림자 맵(C++ StrandHairRenderer::makeDepthPSODesc 가 픽셀 단계를 뺀다).
 * @details g_SwDrawWeight 가 0 이면 카메라(색 패스와 같은 정점), 0 보다 크면 그림자 타일이다: 행렬은 g_SwDrawMatrix 이고 값은 타일 텍셀 하나의 NDC 폭이다.
 *          그림자에서는 사각형이 빛 광선을 마주 보고, 굵기는 텍셀 하나보다 가늘어지지 않는다(가는 가닥은 그림자 맵의 텍셀 중심을 비껴 가 깜박인다).
 *          shortcut: 텍셀 폭의 불투명 가닥이라 실제 머리보다 짙다. 성긴 머리의 옅은 그림자가 필요해지면 덮임을 누적하는 딥 오패시티 맵(언리얼 Groom)으로 바꾼다.
 */
#include "surface/strand_hair_geometry.hlsli"

float4 VSMain( uint vertexID : SV_VertexID, uint strandIndex : SV_InstanceID )
    : SV_POSITION
{
    const StrandHairPoint strandPoint    = StrandHairPoint::load( vertexID, strandIndex );
    const float           shadowTexelNdc = SW_ROOT( g_SwDrawWeight );
    float4                position;
    if ( shadowTexelNdc > 0.0f )
    {
        const float4x4 viewProj = SW_ROOT( g_SwDrawMatrix );
        const float4   clip     = mul( float4( strandPoint._position, 1.0f ), viewProj );
        const float    w        = max( abs( clip.w ), 1e-6f );
        const float2   ndc      = clip.xy / w;
        // 월드 좌표에 대한 NDC xy 의 기울기. 두 기울기의 외적이 NDC 가 안 바뀌는 방향(빛 광선)이다 — 직교(해) · 원근(점 · 스폿) 둘 다 맞다.
        const float4 alongX    = mul( float4( 1.0f, 0.0f, 0.0f, 0.0f ), viewProj );
        const float4 alongY    = mul( float4( 0.0f, 1.0f, 0.0f, 0.0f ), viewProj );
        const float4 alongZ    = mul( float4( 0.0f, 0.0f, 1.0f, 0.0f ), viewProj );
        const float3 gradientX = float3( alongX.x - ndc.x * alongX.w, alongY.x - ndc.x * alongY.w, alongZ.x - ndc.x * alongZ.w ) / w;
        const float3 gradientY = float3( alongX.y - ndc.y * alongX.w, alongY.y - ndc.y * alongY.w, alongZ.y - ndc.y * alongZ.w ) / w;
        const float  halfTexel = 0.5f * shadowTexelNdc / max( length( gradientX ), 1e-6f );
        const float3 offset    = strandPoint.computeOffset( normalize( cross( gradientX, gradientY ) ), max( strandPoint._halfWidth, halfTexel ) );
        position               = mul( float4( strandPoint._position + offset, 1.0f ), viewProj );
    }
    else
    {
        precise float3 worldPosition = strandPoint._position + strandPoint.computeOffset( View::computeToView( strandPoint._position ), strandPoint._halfWidth );
        position                     = Transform::computeClipPosition( float4( worldPosition, 1.0f ), g_ViewProj );
    }
    return position;
}

// 그리기에는 쓰지 않는다. 쿠커가 기본 VS · PS 짝을 굽는다.
void PSMain()
{
}
