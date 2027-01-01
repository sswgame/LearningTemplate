/**
 * instance_data.h — GPUScene 인스턴스 원소 하나(InstanceData, 176 바이트).
 *
 * 그래픽스(binding.hlsli 가 g_SwInstances 로 건다)와 컴퓨트 셋(gpu_cull · instance_sort 는 읽고, instance_animation 은 고쳐 쓴다)이
 * **이 파일 하나**를 include 한다. 구조체를 셰이더마다 베끼면 한쪽만 고쳤을 때 원소가 아무 말 없이 어긋난다.
 * C++ 도 이 선언을 컴파일한다(`sw::shadermath::InstanceData` 를 C++ `GPUInstance` 가 물려받고(GPUSceneSnapshot.h), `SpriteInstanceData` 를
 * `GPUSpriteInstanceData` 가 물려받는다). 굽기 크기 표(shaderslot::kArrGPUStructSize)는 이 sizeof 로 채운다. 두 언어 갈래는 shader_shared.h 가 고른다.
 *
 * 스프라이트 칸(_sprite)은 **머티리얼 인스턴스를 만들지 않고** 인스턴스마다 다른 값을 싣는 자리다(언리얼 Custom Primitive
 * Data · 유니티 MaterialPropertyBlock 의 자리). 배치 키는 머티리얼 인스턴스라, 프레임마다 바뀌는 아틀라스 프레임 · 색을 인스턴스로
 * 바꾸면 스프라이트마다 배치가 갈린다. 여기 실으면 같은 텍스처의 스프라이트는 프레임 · 색이 달라도 한 드로우다.
 * 지금 읽는 셰이더는 sprite_2d.hlsl 하나다(다른 셰이더에서는 그냥 실려 다니는 16 바이트: 프레임 · 색 · 픽셀 스냅).
 * 사용자 값 칸(customData0 · 1)은 뜻을 머티리얼 셰이더가 정하는 실수 float4 둘이다(언리얼 Custom Primitive Data, C++ InstanceCustomData). 본보기는 instance_custom_color.hlsl 이다.
 */

#ifndef SW_ENGINE_INSTANCE_DATA_H
#define SW_ENGINE_INSTANCE_DATA_H

#include "shared/binding/binding_slots.h"
#include "shared/common/shader_shared.h"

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
    uint _skinSlot      SW_SHADER_SHARED_DEFAULT( constant::InvalidIndex::kUint32 );
    float4 _customData0 SW_SHADER_SHARED_VALUE_INIT; // 사용자 값 0(C++ InstanceCustomData) — 머티리얼 셰이더가 getCustomData 로 읽는다. 배치 키가 아니다
    float4 _customData1 SW_SHADER_SHARED_VALUE_INIT; // 사용자 값 1
    // 움직임 기록의 열쇠(C++ 는 GPUInstance::getMotionKey 로 64 비트를 읽는다, [0] 이 아래 32 비트). FXC 에 64 비트 정수가 없어 uint2 다.
    // 렌더 쪽 기록이 쓰고 셰이더는 읽지 않는다. 지난 월드 행렬은 g_SwPreviousInstanceWorlds(binding.hlsli 8-2)
    uint2 _motionKey    SW_SHADER_SHARED_VALUE_INIT;
    uint _slotSerial    SW_SHADER_SHARED_VALUE_INIT;                          // 이 GPUScene 칸에 들어온 차례 — gpu_cull 이 LOD 전환 상태와 견주어 칸을 다시 쓴 것을 알아챈다
    uint _instanceFlags SW_SHADER_SHARED_DEFAULT( SW_INSTANCE_FLAG_DEFAULT ); // kInstanceFlag* — 패스 · 조명 채널 · 레이어 비트는 C++ 가 올리고 빈 칸 비트는 GPU 가 쓴다

#if !defined( __cplusplus )
    // 멤버 함수는 원소 레이아웃을 바꾸지 않는다. 정의는 binding.hlsli 다(강조 · 스프라이트 칸 풀기, 읽기, 정점 애니메이션).
    uint                getHighlightStyle();
    float3              getHighlightColor();
    float               getHighlightOpacity();
    float4              computeUVRect();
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

/** @brief 인스턴스 칸에 비트로 묶은 값의 담기 · 풀기입니다. 비트 자리(SW_INSTANCE_* · SW_HIGHLIGHT_*)를 읽는 곳은 여기 하나다. */
struct InstancePacking
{
    /// 받는 쪽 조명 채널을 _instanceFlags 의 채널 자리로 민 값. 그림자 컬링 행의 _viewMask 도 이 꼴이다.
    static uint packLightingChannels( uint lightingChannels ) { return ( lightingChannels & SW_LIGHTING_CHANNEL_ALL_MASK ) << SW_INSTANCE_CHANNEL_SHIFT; }
    static uint unpackLightingChannels( uint instanceFlags ) { return ( instanceFlags >> SW_INSTANCE_CHANNEL_SHIFT ) & SW_LIGHTING_CHANNEL_ALL_MASK; }

    /// _highlight 값. @p colorWord 는 RGB8 색 단어(PackUtil::packUnorm8x4, 알파 바이트는 0)이고 불투명도는 0 ~ 1 이다.
    static uint packHighlight( uint colorWord, uint style, float opacity )
    {
        const uint opacityStep = uint( saturate( opacity ) * float( SW_HIGHLIGHT_OPACITY_MAX ) + 0.5f );
        return colorWord | ( ( style & SW_HIGHLIGHT_STYLE_MASK ) << SW_HIGHLIGHT_STYLE_SHIFT ) | ( opacityStep << SW_HIGHLIGHT_OPACITY_SHIFT );
    }
    static uint  unpackHighlightStyle( uint highlight ) { return ( highlight >> SW_HIGHLIGHT_STYLE_SHIFT ) & SW_HIGHLIGHT_STYLE_MASK; }
    static float unpackHighlightOpacity( uint highlight ) { return float( highlight >> SW_HIGHLIGHT_OPACITY_SHIFT ) / float( SW_HIGHLIGHT_OPACITY_MAX ); }

    /// _cameraFade 값. @p removed 는 버리는 픽셀 비율(0 ~ 1)이고 @p bHole 이면 뷰의 구멍 원 안에서만 버린다.
    static uint packCameraFade( float removed, bool bHole )
    {
        const uint amount = uint( saturate( removed ) * float( SW_INSTANCE_CAMERA_FADE_AMOUNT_MASK ) + 0.5f );
        return amount | ( bHole ? SW_INSTANCE_CAMERA_FADE_HOLE : 0u );
    }
    static float unpackCameraFadeAmount( uint cameraFade ) { return float( cameraFade & SW_INSTANCE_CAMERA_FADE_AMOUNT_MASK ) / float( SW_INSTANCE_CAMERA_FADE_AMOUNT_MASK ); }
    static bool  isCameraFadeHole( uint cameraFade ) { return ( cameraFade & SW_INSTANCE_CAMERA_FADE_HOLE ) != 0u; }
};

SW_SHADER_SHARED_END

#endif // SW_ENGINE_INSTANCE_DATA_H
