/**
 * @file highlight_outline.hlsl
 * @brief 인스턴스 강조(상호작용 외곽선 · 감각 모드 · 가려진 실루엣)입니다. 외곽선은 뒤집은 껍질(inverted hull)로, 정점을 화면 공간 노멀 방향으로 밀어 그린다.
 * @details 머티리얼과 무관한 엔진 셰이더다. 강조는 인스턴스의 `highlight` 칸(instance_data.hlsli, C++ `GPUInstanceHighlight`)이 정하고,
 *          이 패스의 방식과 다른 인스턴스는 정점을 클립 공간 밖 한 점으로 모아 그리지 않는다(shadow_depth.hlsl 과 같은 방법).
 *          - 패스 define 이 없으면 외곽선(Outline) 인스턴스만 깊이 테스트로 그린다. 보이는 곳에만 나온다.
 *          - `SW_PASS_HIGHLIGHT_SENSE` 면 감각(Sense) 인스턴스만 깊이 테스트 없이 그린다. 벽 너머에서도 보인다(패스가 깊이 테스트를 끈다).
 *          - `SW_PASS_HIGHLIGHT_OCCLUDED_MASK` · `SW_PASS_HIGHLIGHT_OCCLUDED` 는 실루엣(OccludedFill · OccludedOutline) 두 패스다(언리얼 CustomDepth 판정,
 *            유니티 URP Render Objects 의 ZTest Greater 자리). 마스크 패스가 장면 깊이의 스텐실 비트에 "이 픽셀에서 캐릭터가 보인다" 를 적고(단색은 보이는 픽셀,
 *            외곽선은 몸 전체), 그리기 패스는 장면 깊이보다 뒤(Greater)이면서 비트가 없는 픽셀만 칠한다. 자기 몸이 자기를 가린 픽셀(팔 앞의 몸통)은 마스크가 막는다.
 *            그리기 패스는 칠한 픽셀에 같은 비트를 세워 앞뒤 면이 겹쳐도 한 번만 섞는다. 렌더 상태(비교 · 스텐실 · 블렌드)는 파이프라인 XML 이 정한다.
 *          두께는 화면 높이 비율이고 파이프라인 XML 의 패스 퍼뮤테이션 `SW_HIGHLIGHT_WIDTH=<값>` 이 정한다(데이터가 정본, 없으면 컴파일 오류).
 *          정점은 모프 · 스키닝 결과를 읽으므로(MorphPool::loadVertex) 움직이는 캐릭터에서도 껍질이 따라간다.
 */
// 이 패스는 배치의 퍼뮤테이션 변형을 받지 않는 엔진 PSO 라 등장 디더(binding.hlsli 8-1)를 늘 켠다 — LOD 크로스페이드 중인 인스턴스(두 단계가 상보 디더로 겹친다)의 외곽선도 같은 픽셀만 그려야
// 두 단계 껍질이 겹쳐 두꺼워지지 않는다. 등장 비율 1 인 인스턴스는 픽셀을 버리지 않는다.
#if !defined( SW_APPEARANCE_DITHER )
    #define SW_APPEARANCE_DITHER 1
#endif
#include "binding/binding.hlsli"

#if !defined( SW_HIGHLIGHT_WIDTH )
    #error "highlight_outline.hlsl needs SW_HIGHLIGHT_WIDTH=<screen height fraction> from the render pipeline pass permutation"
#endif

#if defined( SW_PASS_HIGHLIGHT_OCCLUDED_MASK ) || defined( SW_PASS_HIGHLIGHT_OCCLUDED )
    #define SW_HIGHLIGHT_OCCLUDED_PASS 1
#endif

#if defined( SW_PASS_HIGHLIGHT_SENSE )
static const uint kHighlightPassStyle = SW_HIGHLIGHT_STYLE_SENSE;
#else
static const uint kHighlightPassStyle = SW_HIGHLIGHT_STYLE_OUTLINE;
#endif

/** @brief 이 패스가 그리는 방식이면 true 입니다. 실루엣 패스는 두 방식을 함께 그린다. */
bool isPassStyle( uint style )
{
#if defined( SW_HIGHLIGHT_OCCLUDED_PASS )
    return style == SW_HIGHLIGHT_STYLE_OCCLUDED_FILL || style == SW_HIGHLIGHT_STYLE_OCCLUDED_OUTLINE;
#else
    return style == kHighlightPassStyle;
#endif
}

/** @brief 껍질을 밀어 외곽선으로 그리는지입니다. 실루엣 마스크와 단색 실루엣은 몸 그대로다. */
bool isExtruded( uint style )
{
#if defined( SW_PASS_HIGHLIGHT_OCCLUDED_MASK )
    return false;
#elif defined( SW_PASS_HIGHLIGHT_OCCLUDED )
    return style == SW_HIGHLIGHT_STYLE_OCCLUDED_OUTLINE;
#else
    return true;
#endif
}

struct PSInput
{
    float4                 _position : SV_POSITION;
    nointerpolation float4 _color    : COLOR; // a 는 불투명도
    nointerpolation uint   _style    : STYLE;
    SW_APPEARANCE_VARYING
};

#if defined( SW_PASS_HIGHLIGHT_OCCLUDED_MASK )
struct PSOutput
{
    float4 _color : SV_TARGET; // 패스의 쓰기 마스크가 버린다(NoColorWrite)
    float  _depth : SV_DEPTH;
};
#endif

PSInput VSMain( VertexInput input, SW_INSTANCE_SLOT_INPUT( instanceSlot ), uint vertexID : SV_VertexID )
{
    PSInput      output;
    InstanceData instance = InstanceData::load( instanceSlot );
    const uint   style    = instance.getHighlightStyle();
    output._color         = float4( instance.getHighlightColor(), instance.getHighlightOpacity() );
    output._style         = style;
    SW_APPEARANCE_WRITE( output, Appearance::makeVarying( instance._appearance, instance._cameraFade ) )
    // 이 패스의 방식이 아닌 인스턴스(강조 없음 포함)는 그리지 않는다 — 드로우는 그대로 나가지만 래스터가 없다.
    if ( isPassStyle( style ) == false )
    {
        output._position = float4( 0.0f, 0.0f, -1.0f, 1.0f );
        return output;
    }
    float3 localPosition;
    float3 localNormal;
    MorphPool::loadVertex( instance._meshBatchIndex, instance._skinSlot, vertexID, input._position, input._normal, localPosition, localNormal );
    const float4 worldPosition = Transform::computeWorldPosition( localPosition, instance._world );
    float4       clipPosition  = Transform::computeClipPosition( worldPosition, g_ViewProj );
    if ( isExtruded( style ) )
    {
        // 화면 공간 두께: 노멀을 클립 공간에 투영해 그 방향으로 민다. xy 에 w 를 곱해 더하므로 나눗셈 뒤 두께가 거리와 무관하다.
        // 가로세로 비를 맞춰야 위아래 · 좌우 두께가 같다(g_OutlineParams.y = 1/W, .z = 1/H — FrameRendererConstants).
        const float3 worldNormal = Transform::computeWorldNormal( localNormal, instance._world );
        const float2 clipNormal  = mul( float4( worldNormal, 0.0f ), g_ViewProj ).xy;
        const float  normalLen   = length( clipNormal );
        const float2 direction   = ( normalLen > 1e-6f ) ? clipNormal / normalLen : float2( 0.0f, 0.0f );
        const float  aspect      = g_OutlineParams.y / max( g_OutlineParams.z, 1e-6f );
        clipPosition.xy += direction * float2( aspect, 1.0f ) * ( SW_HIGHLIGHT_WIDTH * 2.0f * clipPosition.w );
    }
    output._position = clipPosition;
    return output;
}

#if defined( SW_PASS_HIGHLIGHT_OCCLUDED_MASK )
PSOutput PSMain( PSInput input )
{
    PSOutput output;
    output._color = input._color;
    // 외곽선 실루엣은 몸 전체를 막아야 테두리만 남는다 — 가장 가까운 깊이(0)를 내 장면 깊이 판정을 늘 통과한다. 창 좌표 깊이라 클립 깊이 범위(GL -1..1)와 무관하다.
    output._depth = input._style == SW_HIGHLIGHT_STYLE_OCCLUDED_OUTLINE ? 0.0f : input._position.z;
    SW_APPEARANCE_CLIP( input ) // 출력을 만든 뒤에 오린다(binding.hlsli 8-1 절)
    return output;
}
#else
float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    #if defined( SW_HIGHLIGHT_OCCLUDED_PASS )
    const float4 color = input._color;
    #else
    const float4 color = float4( input._color.rgb, 1.0f );
    #endif
    SW_APPEARANCE_CLIP( input ) // 출력을 만든 뒤에 오린다(binding.hlsli 8-1 절)
    return color;
}
#endif
