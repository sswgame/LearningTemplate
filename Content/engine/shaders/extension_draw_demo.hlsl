// 모듈 렌더 확장 시연 셰이더(ExtensionRenderPass M4) — 게임 모듈(PlaygroundGame)의 프록시가 낸 메시 요소를 확장 패스 `Playground.DrawDemo` 가 그린다(파이프라인 `_listExtensionShader` 에 선언).
// 요소의 월드 행렬은 루트 상수 g_SwDrawMatrix, 색은 요소 상수 0 번(g_SwDrawConstants[0] 의 rgb)으로 온다(C++ FrameRecorder::drawExtensionElements).
// 인스턴스가 둘 이상인 요소는 SV_InstanceID 로 X 축으로 펼친다(요소 하나의 월드 행렬 · 상수를 모든 인스턴스가 본다). 조명은 없고 고정 방향의 단순 명암이다.
#include "binding.hlsli"

struct PSInput
{
    float4 _position : SV_POSITION;
    float3 _normal : TEXCOORD0;
};

PSInput VSMain( VertexInput input, uint instanceId : SV_InstanceID )
{
    PSInput        output;
    const float3   spread        = float3( (float)instanceId * 1.2f, 0.0f, 0.0f );
    const float4x4 world         = SW_ROOT( g_SwDrawMatrix );
    const float4   worldPosition = mul( float4( input._position + spread, 1.0f ), world );
    output._position             = mul( worldPosition, g_ViewProj );
    output._normal               = mul( input._normal, (float3x3)world );
    return output;
}

float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    const float3 lightDirection = normalize( float3( 0.4f, 0.8f, -0.5f ) );
    const float  diffuse        = saturate( dot( normalize( input._normal ), lightDirection ) );
    return float4( SW_ROOT( g_SwDrawConstants )[0].rgb * ( 0.25f + 0.75f * diffuse ), 1.0f );
}
