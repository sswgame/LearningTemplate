/**
 * @file strand_hair.hlsl
 * @brief 가닥 머리카락 그리기. 가닥 하나가 인스턴스 하나이고, 마디마다 카메라를 향한 사각형을 SV_VertexID 로 만든다(정점 버퍼가 없다).
 * @details 셰이딩은 카드 머리카락과 같은 hair_shading.hlsli 다. 색 · 굵기 · 점 수는 시뮬레이션이 상태 버퍼 머리에 적는다(그리기에 걸 상수 버퍼가 없다).
 *          화면 속도는 지난 프레임의 점 자리로 낸다. 덮임은 불투명이고 굵기가 픽셀보다 가늘어 지는 계단은 TAA 가 모은다.
 */
#include "hair_shading.hlsli"
#include "lighting.hlsli"
#include "scene/scene_compute_params.hlsli" // SW_STRAND_HAIR_HEADER_COUNT

SW_DECLARE_STRUCTURED_BUFFER( float4, g_StrandHairState, SW_SLOT_PASS_SRV );

struct VSOutput
{
    float4 _position : SV_POSITION;
    float4 _colorRoughness : COLOR0;
    float3 _worldPosition : TEXCOORD0;
    float3 _tangent : TEXCOORD1;
    float4 _currentClip : TEXCOORD2;
    float4 _previousClip : TEXCOORD3;
};

struct PSOutput
{
    float4 _color : SV_TARGET0;
    float2 _velocity : SV_TARGET1;
};

// 마디의 모서리 여섯 — x 마디의 어느 끝(0 뿌리 쪽, 1 끝 쪽), y 옆 방향 부호.
static const float2 kCornerTable[6] = { float2( 0.0f, -1.0f ), float2( 0.0f, 1.0f ), float2( 1.0f, -1.0f ), float2( 1.0f, -1.0f ), float2( 0.0f, 1.0f ), float2( 1.0f, 1.0f ) };
// 끝에서 굵기가 뿌리에 견줘 줄어드는 비율.
static const float kTipTaper = 0.8f;
// hair.material 의 기본값과 같은 큐티클 기울기 · R 갈래 배율 · 다중 산란.
static const float kShift    = 0.035f;
static const float kSpecular = 1.0f;
static const float kScatter  = 0.6f;

VSOutput VSMain( uint vertexId : SV_VertexID, uint strandIndex : SV_InstanceID )
{
    const float4 colorRoughness = g_StrandHairState[0];
    const float4 header         = g_StrandHairState[1];
    const uint   pointCount     = uint( header.y );
    const uint   strandCount    = uint( header.z );
    const float2 corner         = kCornerTable[vertexId % 6u];
    const uint   pointIndex     = vertexId / 6u + uint( corner.x );
    const uint   currentStart   = SW_STRAND_HAIR_HEADER_COUNT + strandIndex * pointCount;
    const float4 current        = g_StrandHairState[currentStart + pointIndex];
    const float3 previous       = g_StrandHairState[currentStart + strandCount * pointCount + pointIndex].xyz;
    // 점의 접선은 앞뒤 점의 차(끝 점은 한쪽 차).
    const float3 before  = g_StrandHairState[currentStart + ( pointIndex > 0u ? pointIndex - 1u : 0u )].xyz;
    const float3 after   = g_StrandHairState[currentStart + min( pointIndex + 1u, pointCount - 1u )].xyz;
    const float3 tangent = normalize( after - before + float3( 0.0f, 1e-6f, 0.0f ) );
    const float3 side    = normalize( cross( tangent, View::computeToView( current.xyz ) ) + float3( 1e-6f, 0.0f, 0.0f ) );
    const float3 offset  = side * ( corner.y * 0.5f * header.x * ( 1.0f - kTipTaper * current.w ) );

    VSOutput output;
    output._worldPosition  = current.xyz + offset;
    output._position       = mul( float4( output._worldPosition, 1.0f ), g_ViewProj );
    output._tangent        = tangent;
    output._colorRoughness = colorRoughness;
    output._currentClip    = output._position;
    output._previousClip   = mul( float4( previous + offset, 1.0f ), g_PrevViewProj );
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

    // 지난 위치가 카메라 뒤(w <= 0)면 속도는 0 이다. 지난 뷰-투영에는 지터가 없어 이번 위치에서 지터를 뺀다(material_shader_main.hlsli 와 같은 식).
    const float2 currentNdc  = input._currentClip.xy / input._currentClip.w - g_TemporalJitter.xy;
    const float2 previousNdc = input._previousClip.xy / max( input._previousClip.w, 1e-5f );

    PSOutput output;
    output._color    = float4( HairShading::shadeLights( hair, input._worldPosition, normal, 1.0f, 0xffffffffu ), 1.0f );
    output._velocity = input._previousClip.w > 0.0f ? ( currentNdc - previousNdc ) * float2( 0.5f, -0.5f ) : float2( 0.0f, 0.0f );
    return output;
}
