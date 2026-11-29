/**
 * fullscreen.hlsli — 전체 화면 패스의 정점 단계. 정점 버퍼 없이 큰 삼각형 하나(정점 3)로 화면을 덮는다.
 * 사각형(삼각형 둘)과 달리 대각선 위 픽셀을 두 번 칠하지 않는다. `_uv` 는 DX 규약(위가 0)의 뷰포트 안 좌표다.
 * 화면 회전(pre-rotation)은 시작 정점에 싣는다. C++ 가 `draw( 3, 3 × 회전 수 )` 로 그리면 `SV_VertexID / 3` 이 시계 방향 90 도 회전 수다
 * (`RHISurfaceRotation::getQuarterTurns`). 비색인 그리기의 시작 정점이 SV_VertexID 에 더해지는 것은 네 백엔드의 계약이다(lens_flare 도 믿는다).
 * uv 는 돌리기 전(논리 방향)에 구하고 클립 위치만 돌려 픽셀 셰이더는 회전을 모른다.
 */
#ifndef SW_ENGINE_FULLSCREEN_HLSLI
#define SW_ENGINE_FULLSCREEN_HLSLI

#include "common.hlsli"

struct PSInput
{
    float4 _position : SV_POSITION;
    float2 _uv : TEXCOORD0;
};

PSInput VSMain( uint vertexID : SV_VertexID )
{
    PSInput      output;
    const uint   corner       = vertexID % 3u;
    const float2 clipPosition = float2( ( corner == 1u ) ? 3.0f : -1.0f, ( corner == 2u ) ? 3.0f : -1.0f );
    output._position          = float4( CommonMath::rotateClipToSurface( clipPosition, vertexID / 3u ), 0.0f, 1.0f );
    output._uv                = clipPosition * float2( 0.5f, -0.5f ) + 0.5f;
    return output;
}

#endif // SW_ENGINE_FULLSCREEN_HLSLI
