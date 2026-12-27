/**
 * mask_volume.hlsli — 마스크 볼륨 읽기(C++ MaskVolumeComponent). 효과의 픽셀이 제 월드 위치가 그 효과의 채널을 끈 볼륨 안인지 묻는다.
 *
 * 원소 배치는 binding_slots.hlsli 10 절 SW_MASK_* 다(라이트 버퍼 g_SwLights 의 그림자 타일 뒤, PassCB g_SwMaskVolumeFirst · g_SwMaskVolumeCount).
 * C++ 게임 질의(MaskVolumeComponent::findChannelsAt)가 같은 행 · 같은 판정을 쓴다. 픽셀 단계에서만 부른다(GL 은 구조 버퍼를 두 단계에서 읽으면 링크를 거절한다).
 */

#ifndef SW_ENGINE_MASK_VOLUME_HLSLI
#define SW_ENGINE_MASK_VOLUME_HLSLI

#include "lighting/lighting.hlsli"

struct MaskVolume
{
    static bool isMasked( float3 worldPosition, uint channel );
};

/** @brief @p worldPosition 이 채널 @p channel(SW_MASK_CHANNEL_*)을 끈 볼륨 안(경계 포함)이면 true 입니다. 볼륨이 없으면 버퍼를 읽지 않는다. */
static bool MaskVolume::isMasked( float3 worldPosition, uint channel )
{
    const uint   count    = min( g_SwMaskVolumeCount, SW_MAX_FRAME_MASK_VOLUME );
    const float4 position = float4( worldPosition, 1.0f );
    bool         bMasked  = false;
    for ( uint volumeIndex = 0u; volumeIndex < count && bMasked == false; ++volumeIndex )
    {
        const LightData element  = LightBuffer::loadElement( g_SwMaskVolumeFirst + volumeIndex );
        const uint      channels = uint( element._extra.y + 0.5f );
        const float3    unit     = float3( dot( element._positionRadius, position ), dot( element._colorIntensity, position ), dot( element._params, position ) );
        const bool      bSphere  = uint( element._extra.x + 0.5f ) == SW_MASK_SHAPE_SPHERE;
        const bool      bInside  = bSphere ? dot( unit, unit ) <= 1.0f : max( abs( unit.x ), max( abs( unit.y ), abs( unit.z ) ) ) <= 1.0f;
        bMasked                  = ( channels & channel ) != 0u && bInside;
    }
    return bMasked;
}

#endif // SW_ENGINE_MASK_VOLUME_HLSLI
