/**
 * instance_data.hlsli — GPUScene 인스턴스 원소 하나(InstanceData, 176 바이트).
 *
 * 그래픽스(binding.hlsli 가 g_SwInstances 로 건다)와 컴퓨트 셋(gpu_cull · instance_sort 는 읽고, instance_animation 은 고쳐 쓴다)이
 * **이 파일 하나**를 include 한다. 구조체를 셰이더마다 베끼면 한쪽만 고쳤을 때 원소가 아무 말 없이 어긋난다.
 * C++ 도 이 선언을 컴파일한다(`sw::shadermath::InstanceData` 를 C++ `GPUInstance` 가 물려받고(GPUSceneSnapshot.h), `SpriteInstanceData` 를
 * `GPUSpriteInstanceData` 가 물려받는다). 굽기 크기 표(shaderslot::kGPUStructSizes)는 이 sizeof 로 채운다. 두 언어 갈래는 shader_shared.hlsli 가 고른다.
 *
 * 스프라이트 칸(_sprite)은 **머티리얼 인스턴스를 만들지 않고** 인스턴스마다 다른 값을 싣는 자리다(언리얼 Custom Primitive
 * Data · 유니티 MaterialPropertyBlock 의 자리). 배치 키는 머티리얼 인스턴스라, 프레임마다 바뀌는 아틀라스 프레임 · 색을 인스턴스로
 * 바꾸면 스프라이트마다 배치가 갈린다. 여기 실으면 같은 텍스처의 스프라이트는 프레임 · 색이 달라도 한 드로우다.
 * 지금 읽는 셰이더는 sprite_2d.hlsl 하나다(다른 셰이더에서는 그냥 실려 다니는 16 바이트: 프레임 · 색 · 픽셀 스냅).
 * 사용자 값 칸(customData0 · 1)은 뜻을 머티리얼 셰이더가 정하는 실수 float4 둘이다(언리얼 Custom Primitive Data, C++ InstanceCustomData). 본보기는 instance_custom_color.hlsl 이다.
 */

#ifndef SW_ENGINE_INSTANCEDATA_HLSLI
#define SW_ENGINE_INSTANCEDATA_HLSLI

#include "binding/binding_slots.hlsli"
#include "shader_shared.hlsli"

#if defined( __cplusplus )
    #include "Core/Base/Constants.h"
    #include "Core/Math/MatrixMath.h"
    #include "Core/Math/VectorMath.h"
#else
    #include "pack.hlsli"
#endif

SW_SHADER_SHARED_BEGIN

/// 스프라이트 프레임 · 색 · 픽셀 스냅(16 바이트). 기본값은 텍스처 전체 · 흰색 불투명 · 스냅 없음이다. C++ 의 담기 · 풀기는 GPUSpriteInstanceData 에 있다.
struct SpriteInstanceData
{
    uint _uvStart    SW_SHADER_SHARED_VALUE_INIT;             // 사각형의 왼쪽 위 꼭짓점이 읽는 UV (u, v) — unorm16 둘(u 가 하위 16비트)
    uint _uvEnd      SW_SHADER_SHARED_DEFAULT( 0xFFFFFFFFu ); // 오른쪽 아래 꼭짓점이 읽는 UV — unorm16 둘. uvEnd.u < uvStart.u 면 좌우가 뒤집힌다
    uint _tint       SW_SHADER_SHARED_DEFAULT( 0xFFFFFFFFu ); // 인스턴스 색 RGBA8 unorm(r 이 하위 바이트). 머티리얼 색 · 텍스처에 곱한다
    float _pixelSnap SW_SHADER_SHARED_VALUE_INIT;             // 픽셀 스냅 단위(자산 픽셀 하나의 월드 길이 = 1 / PPU). 0 이면 끈다 — sprite_2d.hlsl 이 인스턴스 원점을 이 격자에 붙인다
};

struct InstanceData
{
    float4x4 _world             SW_SHADER_SHARED_VALUE_INIT;
    float3 _boundsCenter        SW_SHADER_SHARED_VALUE_INIT;
    float _boundsRadius         SW_SHADER_SHARED_DEFAULT( 1.0f );
    uint _meshBatchIndex        SW_SHADER_SHARED_VALUE_INIT;
    uint _materialIndex         SW_SHADER_SHARED_VALUE_INIT;
    uint _cameraFade            SW_SHADER_SHARED_VALUE_INIT;      // 카메라 가림 — 아래 16 비트 버리는 비율(unorm16), SW_INSTANCE_CAMERA_FADE_HOLE 비트면 화면 원 안에서만. C++ MeshComponent::setCameraFade, binding.hlsli 8-1 절
    uint _spinSeed              SW_SHADER_SHARED_VALUE_INIT;      // GPU 회전 시드 — 0 이면 instance_animation.hlsl 이 건드리지 않는다
    SpriteInstanceData _sprite  SW_SHADER_SHARED_VALUE_INIT;      // 스프라이트 프레임 · 색 · 픽셀 스냅(위)
    float _vertexAnimationPhase SW_SHADER_SHARED_VALUE_INIT;      // 정점 애니메이션(VAT) 시각 오프셋(초) — VAT 시계에 더해 인스턴스마다 다른 프레임을 고른다(binding.hlsli)
    uint _highlight             SW_SHADER_SHARED_VALUE_INIT;      // 강조 — 하위 3 바이트 RGB8 색, 비트 24~26 방식(SW_HIGHLIGHT_STYLE_*), 비트 27~31 불투명도. C++ `GPUInstanceHighlight`, highlight_outline.hlsl 이 읽는다
    float _appearance           SW_SHADER_SHARED_DEFAULT( 1.0f ); // 등장 비율(0 ~ 1) — 1 보다 작으면 디더 변형(SW_APPEARANCE_DITHER)이 그 비율만큼의 픽셀만 남긴다(binding.hlsli Appearance::clipDither)
    // 스킨 칸(유닛 · 군중 묶음마다 게임 스레드가 준 번호) — g_SwSkinResultOffsets 로 스킨 결과 시작을 찾는다. kInvalidIndex 면 스킨 결과를 읽지 않는다
    uint _skinSlot      SW_SHADER_SHARED_DEFAULT( constant::invalid_index::kUint32 );
    float4 _customData0 SW_SHADER_SHARED_VALUE_INIT; // 사용자 값 0(C++ InstanceCustomData) — 머티리얼 셰이더가 getCustomData 로 읽는다. 배치 키가 아니다
    float4 _customData1 SW_SHADER_SHARED_VALUE_INIT; // 사용자 값 1
    // 움직임 기록의 열쇠(C++ 는 GPUInstance::getMotionKey 로 64 비트를 읽는다, [0] 이 아래 32 비트). FXC 에 64 비트 정수가 없어 uint2 다.
    // 렌더 쪽 기록이 쓰고 셰이더는 읽지 않는다. 지난 월드 행렬은 g_SwPrevInstanceWorlds(binding.hlsli 8-2)
    uint2 _motionKey    SW_SHADER_SHARED_VALUE_INIT;
    uint _slotSerial    SW_SHADER_SHARED_VALUE_INIT;                          // 이 GPUScene 칸에 들어온 차례 — gpu_cull 이 LOD 전환 상태와 견주어 칸을 다시 쓴 것을 알아챈다
    uint _instanceFlags SW_SHADER_SHARED_DEFAULT( SW_INSTANCE_FLAG_DEFAULT ); // kInstanceFlag* — 패스 · 조명 채널 · 레이어 비트는 C++ 가 올리고 빈 칸 비트는 GPU 가 쓴다

#if !defined( __cplusplus )
    // 멤버 함수는 원소 레이아웃을 바꾸지 않는다. 정의는 이 파일 아래(강조 · 스프라이트 칸)와 binding.hlsli(읽기 · 정점 애니메이션)다.
    uint                getHighlightStyle();
    float3              getHighlightColor();
    float               getHighlightOpacity();
    float4              computeUvRect();
    float4              computeTint();
    float3              computePixelSnapOffset();
    float4              getCustomData( uint index );
    uint                getLightingChannels(); // 받는 쪽 조명 채널(_instanceFlags 의 4..7). 빛의 조명 채널과 겹치는지 본다
    void                computeVertexAnimationElements( uint vertexID, out bool outValid, out uint outFirstElement, out uint outSecondElement, out float outAlpha );
    void                loadAnimatedVertex( uint vertexID, float3 restPosition, float3 restNormal, out float3 outPosition, out float3 outNormal );
    static uint         resolveEntry( uint instanceSlot );
    static uint         resolveID( uint instanceSlot );
    static InstanceData load( uint instanceSlot );
    static float4x4     loadWorld( uint instanceSlot );
    static float4x4     loadPreviousWorld( uint instanceSlot, float4x4 currentWorld ); // 화면 속도의 지난 월드 행렬(binding.hlsli 8-2)
#endif
};

/** @brief 정점 애니메이션(VAT)이 보간하는 두 프레임과 사이 비율입니다. */
struct VertexAnimationFrame
{
    uint _first  SW_SHADER_SHARED_VALUE_INIT;
    uint _second SW_SHADER_SHARED_VALUE_INIT;
    float _alpha SW_SHADER_SHARED_VALUE_INIT;
};

/** @brief VAT 프레임 고르기. 그리기(binding.hlsli `InstanceData::computeVertexAnimationElements`)와 CPU 판(C++ `MeshVertexAnimation::samplePosition`)이 함께 부른다. */
struct VertexAnimationMath
{
    /**
     * @brief 시각 @p time 의 프레임입니다. @p frameCount 는 1 이상이다.
     * @details 시계와 인스턴스 오프셋은 CPU 가 같은 주기로 접어 보낸다(EngineConfig _shaderTimeRollover, 감사 C-12). 오프셋을 적은 뒤 시계가 한 번 접히면 합이 음수가 된다 —
     *          반복 클립은 감아 이어 돌고(주기마다 한 번 위상이 뛴다, Godot TIME 과 같다), 한 번 도는 클립은 접힘이 지난 시간이라 끝 프레임이다.
     */
    static VertexAnimationFrame computeFrame( float time, float frameRate, uint frameCount, bool bLoop )
    {
        const float frameTotal    = float( frameCount );
        const float framePosition = time * frameRate;
        float       wrapped       = framePosition;
        if ( bLoop )
        {
            wrapped = framePosition - float( int( framePosition / frameTotal ) ) * frameTotal; // int 는 0 쪽으로 자르므로 음수는 한 바퀴를 더한다
            wrapped = wrapped < 0.0f ? wrapped + frameTotal : wrapped;
        }
        else
        {
            const bool bPastEnd = framePosition < 0.0f || framePosition > frameTotal - 1.0f;
            wrapped             = bPastEnd ? frameTotal - 1.0f : framePosition;
        }
        const uint           lastFrame = frameCount - 1u;
        const uint           frame     = uint( wrapped );
        VertexAnimationFrame result;
        result._first  = frame < lastFrame ? frame : lastFrame;
        result._second = result._first < lastFrame ? result._first + 1u : ( bLoop ? 0u : lastFrame );
        result._alpha  = wrapped - float( result._first );
        return result;
    }
};

SW_SHADER_SHARED_END

#if !defined( __cplusplus )
/// 가시 목록 항목(컬링이 쓰고 정점 셰이더가 읽는다): 아래 24비트 인스턴스 번호, 다음 3비트 LOD 단계(머리 배치에서의 오프셋), 위쪽 5비트 LOD 크로스페이드 코드(binding.hlsli `Appearance::computeLODFadeAppearance`).
static const uint kVisibleEntryIDMask     = SW_VISIBLE_ENTRY_ID_MASK;
static const uint kVisibleEntryLevelShift = 24u;
static const uint kVisibleEntryLevelMask  = 7u;
static const uint kVisibleEntryFadeShift  = 27u;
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

/** @brief 인스턴스 강조의 방식입니다(`SW_HIGHLIGHT_STYLE_*`). */
uint InstanceData::getHighlightStyle()
{
    return ( _highlight >> SW_HIGHLIGHT_STYLE_SHIFT ) & SW_HIGHLIGHT_STYLE_MASK;
}

/** @brief 인스턴스 강조의 색(RGB, 0..1)입니다. */
float3 InstanceData::getHighlightColor()
{
    return PackUtil::unpackUnorm8x4( _highlight ).rgb;
}

/** @brief 인스턴스 강조의 불투명도(0..1)입니다. 5 비트라 `SW_HIGHLIGHT_OPACITY_MAX` 로 나눈다. */
float InstanceData::getHighlightOpacity()
{
    return float( _highlight >> SW_HIGHLIGHT_OPACITY_SHIFT ) / float( SW_HIGHLIGHT_OPACITY_MAX );
}

/**
 * @brief 인스턴스의 UV 사각형 (u, v, 폭, 높이) — 머티리얼 uvRect 와 같은 꼴이다. 기본값(0, 0)–(1, 1)은 (0, 0, 1, 1) 이다.
 * @details 폭 · 높이는 음수일 수 있다(뒤집힌 프레임). 사각형 UV 에 아핀으로 적용하므로 정점에서 해도 픽셀에서 한 것과 같다.
 */
float4 InstanceData::computeUvRect()
{
    const float2 uvStart = PackUtil::unpackUnorm16x2( _sprite._uvStart );
    const float2 uvEnd   = PackUtil::unpackUnorm16x2( _sprite._uvEnd );
    return float4( uvStart, uvEnd - uvStart );
}

/** @brief 인스턴스 색 (r, g, b, a) — RGBA8 을 [0, 1] 로 푼다. 기본값은 흰색 불투명이다. */
float4 InstanceData::computeTint()
{
    return PackUtil::unpackUnorm8x4( _sprite._tint );
}

/** @brief 픽셀 스냅: 인스턴스 원점의 X · Y 를 자산 픽셀 격자(1 / PPU)에 붙이는 월드 오프셋입니다. 정점마다가 아니라 원점을 붙여 사각형이 찌그러지지 않는다. 스냅이 꺼졌으면 0 입니다. */
float3 InstanceData::computePixelSnapOffset()
{
    float3 offset = float3( 0.0f, 0.0f, 0.0f );
    if ( _sprite._pixelSnap > 0.0f )
    {
        const float2 origin  = mul( float4( 0.0f, 0.0f, 0.0f, 1.0f ), _world ).xy;
        const float2 snapped = floor( origin / _sprite._pixelSnap + 0.5f ) * _sprite._pixelSnap;
        offset.xy            = snapped - origin;
    }
    return offset;
}

/** @brief 인스턴스 사용자 값 @p index (0 또는 1)입니다. 정점 단계에서 읽어 보간 칸으로 넘긴다. */
float4 InstanceData::getCustomData( uint index )
{
    return index == 0u ? _customData0 : _customData1;
}
#endif // !__cplusplus

#endif // SW_ENGINE_INSTANCEDATA_HLSLI
