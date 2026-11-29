/**
 * instance_data.hlsli — GPUScene 인스턴스 원소 하나(InstanceData). C++ `GPUInstance`(GPUSceneSnapshot.h)와 바이트까지 같다(176 바이트).
 *
 * 그래픽스(binding.hlsli 가 g_SwInstances 로 건다)와 컴퓨트 셋(gpu_cull · instance_sort 는 읽고, instance_animation 은 고쳐 쓴다)이
 * **이 파일 하나**를 include 한다. 구조체를 셰이더마다 베끼면 한쪽만 고쳤을 때 원소가 아무 말 없이 어긋난다.
 * ShaderBindingValidatorTest.InstanceElementLayoutMatchesCPUStruct 가 세 이름을 모두 쿠킹된 바이너리로 대조한다.
 *
 * 스프라이트 칸(uvStart · uvEnd · tint)은 **머티리얼 인스턴스를 만들지 않고** 인스턴스마다 다른 값을 싣는 자리다(언리얼 Custom Primitive
 * Data · 유니티 MaterialPropertyBlock 의 자리). 배치 키는 머티리얼 인스턴스라, 프레임마다 바뀌는 아틀라스 프레임 · 색을 인스턴스로
 * 바꾸면 스프라이트마다 배치가 갈린다. 여기 실으면 같은 텍스처의 스프라이트는 프레임 · 색이 달라도 한 드로우다.
 * 지금 읽는 셰이더는 sprite_2d.hlsl 하나다(다른 셰이더에서는 그냥 실려 다니는 16 바이트 — 프레임 · 색 · 픽셀 스냅).
 * 사용자 값 칸(customData0 · 1)은 뜻을 머티리얼 셰이더가 정하는 실수 float4 둘이다(언리얼 Custom Primitive Data, C++ InstanceCustomData). 본보기는 instance_custom_color.hlsl 이다.
 */

#ifndef SW_ENGINE_INSTANCEDATA_HLSLI
#define SW_ENGINE_INSTANCEDATA_HLSLI

#include "binding_slots.hlsli"
#include "pack.hlsli"

struct InstanceData
{
    float4x4 _world;
    float3   _boundsCenter;
    float    _boundsRadius;
    uint     _meshBatchIndex;
    uint     _materialIndex;
    uint     _blendMode;
    uint     _spinSeed;             // GPU 회전 시드 — 0 이면 instance_animation.hlsl 이 건드리지 않는다
    uint     _uvStart;              // 사각형의 왼쪽 위 꼭짓점이 읽는 UV (u, v) — unorm16 둘(u 가 하위 16비트)
    uint     _uvEnd;                // 오른쪽 아래 꼭짓점이 읽는 UV — unorm16 둘. uvEnd.u < uvStart.u 면 좌우가 뒤집힌다
    uint     _tint;                 // 인스턴스 색 RGBA8 unorm(r 이 하위 바이트). 머티리얼 색 · 텍스처에 곱한다
    float    _pixelSnap;            // 픽셀 스냅 단위(자산 픽셀 하나의 월드 길이 = 1 / PPU). 0 이면 끈다 — sprite_2d.hlsl 이 인스턴스 원점을 이 격자에 붙인다
    float    _vertexAnimationPhase; // 정점 애니메이션(VAT) 시각 오프셋(초) — VAT 시계에 더해 인스턴스마다 다른 프레임을 고른다(binding.hlsli)
    uint     _highlight;            // 강조 — 하위 3 바이트 RGB8 색, 상위 바이트 방식(0 없음 · 1 외곽선 · 2 감각). C++ `GPUInstanceHighlight` — highlight_outline.hlsl 이 읽는다
    float    _appearance;           // 등장 비율(0 ~ 1) — 1 보다 작으면 디더 변형(SW_APPEARANCE_DITHER)이 그 비율만큼의 픽셀만 남긴다(binding.hlsli Appearance::clipDither)
    uint     _skinSlot;             // 스킨 칸(유닛 · 군중 묶음마다 게임 스레드가 준 번호) — g_SwSkinResultOffsets 로 스킨 결과 시작을 찾는다. kInvalidIndex 면 스킨 결과를 읽지 않는다(C++ GPUInstance::_skinSlot)
    float4   _customData0;          // 사용자 값 0(C++ InstanceCustomData) — 머티리얼 셰이더가 getCustomData 로 읽는다. 배치 키가 아니다
    float4   _customData1;          // 사용자 값 1
    uint2    _motionKey;            // 움직임 기록의 열쇠(C++ GPUInstance::_motionKey, 64 비트) — 렌더 쪽 기록이 쓰고 셰이더는 읽지 않는다. 지난 월드 행렬은 g_SwPrevInstanceWorlds(binding.hlsli 8-2)
    uint     _slotSerial;           // 이 GPUScene 칸에 들어온 차례(C++ GPUInstance::_slotSerial) — gpu_cull 이 LOD 전환 상태와 견주어 칸을 다시 쓴 것을 알아챈다
    uint     _instanceFlags;        // kInstanceFlag* — 패스 · 조명 채널 · 레이어 비트는 C++ 가 올리고 빈 칸 비트는 GPU 가 쓴다(C++ GPUInstance::_instanceFlags)

    // 멤버 함수는 원소 레이아웃을 바꾸지 않는다. 정의는 이 파일 아래(강조 · 스프라이트 칸)와 binding.hlsli(읽기 · 정점 애니메이션)다.
    uint getHighlightStyle();
    float3 getHighlightColor();
    float4 computeUvRect();
    float4 computeTint();
    float3 computePixelSnapOffset();
    float4 getCustomData( uint index );
    uint getLightingChannels(); // 받는 쪽 조명 채널(_instanceFlags 의 4..7). 빛의 조명 채널과 겹치는지 본다
    void computeVertexAnimationElements( uint vertexID, out bool outValid, out uint outFirstElement, out uint outSecondElement, out float outAlpha );
    void loadAnimatedVertex( uint vertexID, float3 restPosition, float3 restNormal, out float3 outPosition, out float3 outNormal );
    static uint resolveEntry( uint instanceSlot );
    static uint resolveID( uint instanceSlot );
    static InstanceData load( uint instanceSlot );
    static float4x4 loadWorld( uint instanceSlot );
    static float4x4 loadPreviousWorld( uint instanceSlot, float4x4 currentWorld ); // 화면 속도의 지난 월드 행렬(binding.hlsli 8-2)
};

/// 가시 목록 항목(컬링이 쓰고 정점 셰이더가 읽는다): 아래 24비트 인스턴스 번호, 다음 3비트 LOD 단계(머리 배치에서의 오프셋), 위쪽 5비트 LOD 크로스페이드 코드(binding.hlsli `Appearance::computeLODFadeAppearance`).
static const uint kVisibleEntryIDMask     = 0x00FFFFFFu;
static const uint kVisibleEntryLevelShift = 24u;
static const uint kVisibleEntryLevelMask  = 7u;
static const uint kVisibleEntryFadeShift  = 27u;
static const uint kHighlightStyleNone     = 0u;
static const uint kHighlightStyleOutline  = 1u;
static const uint kHighlightStyleSense    = 2u;
/// 인스턴스 플래그(`InstanceData::_instanceFlags`, 값은 binding_slots.hlsli 12 절). 빈 칸은 컬링(gpu_cull.hlsl)이 빼서 그리지 않고, GPU 메시 입자의 죽은 칸(vfx_mesh_instance.hlsl)이 켠다.
/// 패스 · 조명 채널 · 레이어 비트는 C++ 가 올리고(PrimitiveRenderFlags 의 그림자 · 메인 패스 · 캡처 · 조명 채널 · 렌더 레이어) 컬링이 행의 비트와 견준다.
static const uint kInstanceFlagEmpty    = SW_INSTANCE_FLAG_EMPTY;
static const uint kInstanceFlagMainPass = SW_INSTANCE_FLAG_MAIN_PASS;
static const uint kInstanceFlagShadow   = SW_INSTANCE_FLAG_SHADOW;
static const uint kInstanceFlagCapture  = SW_INSTANCE_FLAG_CAPTURE;
static const uint kInstanceFlagDefault  = SW_INSTANCE_FLAG_DEFAULT;

/** @brief 받는 쪽 조명 채널입니다(C++ PrimitiveRenderFlags::_lightingChannels, 채널 0 이 비트 0). 카메라가 거르는 렌더 레이어와 다른 비트다. */
uint InstanceData::getLightingChannels()
{
    return ( _instanceFlags >> SW_INSTANCE_CHANNEL_SHIFT ) & SW_LIGHTING_CHANNEL_ALL_MASK;
}

/** @brief 인스턴스 강조의 방식입니다(`kHighlightStyle*`). */
uint InstanceData::getHighlightStyle()
{
    return _highlight >> 24;
}

/** @brief 인스턴스 강조의 색(RGB, 0..1)입니다. */
float3 InstanceData::getHighlightColor()
{
    return PackUtil::unpackUnorm8x4( _highlight ).rgb;
}

/**
 * @brief 인스턴스의 UV 사각형 (u, v, 폭, 높이) — 머티리얼 uvRect 와 같은 꼴이다. 기본값(0, 0)–(1, 1)은 (0, 0, 1, 1) 이다.
 * @details 폭 · 높이는 음수일 수 있다(뒤집힌 프레임). 사각형 UV 에 아핀으로 적용하므로 정점에서 해도 픽셀에서 한 것과 같다.
 */
float4 InstanceData::computeUvRect()
{
    const float2 uvStart = PackUtil::unpackUnorm16x2( this._uvStart );
    const float2 uvEnd   = PackUtil::unpackUnorm16x2( this._uvEnd );
    return float4( uvStart, uvEnd - uvStart );
}

/** @brief 인스턴스 색 (r, g, b, a) — RGBA8 을 [0, 1] 로 푼다. 기본값은 흰색 불투명이다. */
float4 InstanceData::computeTint()
{
    return PackUtil::unpackUnorm8x4( _tint );
}

/** @brief 픽셀 스냅: 인스턴스 원점의 X · Y 를 자산 픽셀 격자(1 / PPU)에 붙이는 월드 오프셋입니다. 정점마다가 아니라 원점을 붙여 사각형이 찌그러지지 않는다. 스냅이 꺼졌으면 0 입니다. */
float3 InstanceData::computePixelSnapOffset()
{
    float3 offset = float3( 0.0f, 0.0f, 0.0f );
    if ( _pixelSnap > 0.0f )
    {
        const float2 origin  = mul( float4( 0.0f, 0.0f, 0.0f, 1.0f ), _world ).xy;
        const float2 snapped = floor( origin / _pixelSnap + 0.5f ) * _pixelSnap;
        offset.xy            = snapped - origin;
    }
    return offset;
}

/** @brief 인스턴스 사용자 값 @p index (0 또는 1)입니다. 정점 단계에서 읽어 보간 칸으로 넘긴다. */
float4 InstanceData::getCustomData( uint index )
{
    return index == 0u ? _customData0 : _customData1;
}

#endif // SW_ENGINE_INSTANCEDATA_HLSLI
