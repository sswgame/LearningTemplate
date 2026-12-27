/**
 * @file AudioReverbZoneComponent.h
 * @brief 리버브 존 — 리스너 자리에 닿는 존들이 믹스 스냅샷(동굴 · 홀 · 물속)의 세기를 우선순위 순으로 섞습니다.
 * @details 언리얼 Audio Volume(Priority · Reverb Settings) · Wwise Room/Aux Bus · 유니티 Audio Reverb Zone 의 자리입니다. 스냅샷이 리버브 버스의
 *          파라미터(방 크기 · 프리딜레이)와 센드 레벨을 정하므로, 존은 "어떤 스냅샷을" 만 싣는다. 모양 · 무게 · 블렌드 반경(모양 밖) · 우선순위는 바탕
 *          (`BlendVolumeComponent`)의 규칙이고, 섞기는 스냅샷 세기 목록을 존 쪽(그 스냅샷 1, 나머지 0)으로 무게만큼 옮긴다(`SceneAudioSubsystem::updateReverbZones`).
 *          그래서 우선순위가 높은 동굴 존 안에서는 낮은 홀 존의 리버브가 그만큼 빠진다(언리얼은 가장 높은 존 하나만 건다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Audio/Spatial/AudioSpatializer.h"
#include "Engine/World/Object/Component/BlendVolumeComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AudioReverbZoneComponent
     * @brief 믹스 스냅샷 하나를 싣는 값 묶음 볼륨입니다.
     */
    REFLECT( Category = "Audio", DisplayName = "Audio Reverb Zone", Tooltip = "Applies a mix snapshot (reverb) while the listener is inside", Meta = "Icon=AudioZone, IconColor=Audio, Billboard" )
    class SW_API AudioReverbZoneComponent : public BlendVolumeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( AudioReverbZoneComponent );

        /** @brief 스냅샷 없이 바탕의 기본 모양으로 만듭니다. */
        explicit AudioReverbZoneComponent( GameObject& owner )
            : BlendVolumeComponent{ owner }
        {
        }
        /** @brief 기본 소멸자입니다. */
        ~AudioReverbZoneComponent() override = default;

        /** @brief 거는 스냅샷입니다. */
        const hashed_string& getSnapshot() const { return _snapshot; }
        /** @brief 거는 스냅샷을 정합니다. */
        void setSnapshot( const hashed_string& snapshot ) { _snapshot = snapshot; }

    private:
        PROPERTY( Category = "Reverb", DisplayName = "Snapshot", Tooltip = "Mix snapshot applied inside (Cave, Hall, Underwater ...)" )
        hashed_string _snapshot{};
    };
} // namespace sw
