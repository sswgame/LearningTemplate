/**
 * @file strand_hair.hlsl
 * @brief 가닥 머리카락 그리기. 가닥 하나가 인스턴스 하나이고, 마디마다 카메라를 향한 사각형을 SV_VertexID 로 만든다(정점 버퍼가 없다).
 * @details 셰이딩은 카드 머리카락과 같은 hair_shading.hlsli 다. 색 · 굵기 · 점 수는 시뮬레이션이 상태 버퍼 머리에 적는다(그리기에 걸 상수 버퍼가 없다).
 *          화면 속도는 그것을 받는 불투명 패스 위에서만(SW_PASS_VELOCITY — StrandHairRenderer::makePSODesc 가 물려준다) 지난 프레임의 점 자리로 낸다. 덮임은 불투명이고 굵기가 픽셀보다 가늘어 지는 계단은 TAA 가 모은다.
 */
#include "lighting/lighting.hlsli"
#include "surface/hair_shading.hlsli"
#include "surface/strand_hair_geometry.hlsli"

struct VSOutput
{
    float4 _position       : SV_POSITION;
    float4 _colorRoughness : COLOR0;
    float3 _worldPosition  : TEXCOORD0;
    float3 _tangent        : TEXCOORD1;
    float4 _currentClip    : TEXCOORD2;
    float4 _previousClip   : TEXCOORD3;
};

struct PSOutput
{
    float4 _color : SV_TARGET0;
#if defined( SW_PASS_VELOCITY )
    float2 _velocity : SV_TARGET1;
#endif
};

// hair.material 의 기본값과 같은 큐티클 기울기 · R 갈래 배율 · 다중 산란.
static const float kShift    = 0.035f;
static const float kSpecular = 1.0f;
static const float kScatter  = 0.6f;

VSOutput VSMain( uint vertexID : SV_VertexID, uint strandIndex : SV_InstanceID )
{
    const StrandHairPoint strandPoint   = StrandHairPoint::load( vertexID, strandIndex );
    const float3          offset        = strandPoint.computeOffset( View::computeToView( strandPoint._position ), strandPoint._halfWidth );
    precise float3        worldPosition = strandPoint._position + offset; // strand_hair_depth.hlsl 의 카메라 갈래와 같은 식

    VSOutput output;
    output._worldPosition  = worldPosition;
    output._position       = Transform::computeClipPosition( float4( worldPosition, 1.0f ), g_ViewProj );
    output._tangent        = strandPoint._tangent;
    output._colorRoughness = strandPoint._colorRoughness;
    output._currentClip    = output._position;
    output._previousClip   = mul( float4( strandPoint._previous + offset, 1.0f ), g_PreviousViewProj );
    return output;
}

PSOutput PSMain( VSOutput input )
{
    const float3 tangent = normalize( input._tangent );
    const float3 toView  = View::computeToView( input._worldPosition );
    // 가닥은 면이 없어 그림자 바이어스 · 산란의 노멀은 가닥에 수직이고 카메라를 향한 방향이다.
    const float3 normal = normalize( toView - tangent * dot( toView, tangent ) + float3( 0.0f, 1e-6f, 0.0f ) );

    HairSurface hair;
    hair._baseColor = input._colorRoughness.rgb;
    hair._roughness = input._colorRoughness.w;
    hair._shift     = kShift;
    hair._specular  = kSpecular;
    hair._scatter   = kScatter;
    hair._tangent   = tangent;

    PSOutput output;
    output._color = float4( HairShading::shadeLights( hair, input._worldPosition, normal, 1.0f, 0xffffffffu ), 1.0f );
#if defined( SW_PASS_VELOCITY )
    // 지난 위치가 카메라 뒤(w <= 0)면 속도는 0 이다. 지난 뷰-투영에는 지터가 없어 이번 위치에서 지터를 뺀다(material_shader_main.hlsli 와 같은 식).
    const float2 currentNdc  = input._currentClip.xy / input._currentClip.w - g_TemporalJitter.xy;
    const float2 previousNdc = input._previousClip.xy / max( input._previousClip.w, 1e-5f );
    output._velocity         = input._previousClip.w > 0.0f ? ( currentNdc - previousNdc ) * float2( 0.5f, -0.5f ) : float2( 0.0f, 0.0f );
#endif
    return output;
}
