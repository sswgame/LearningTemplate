/**
 * @file BoostPadComponent.h
 * @brief 밟기 시작한 탈것에 부스트를 거는 부스트 패드입니다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Foundation/Trigger/TriggerComponent.h"

namespace sw
{
    /**
     * @class BoostPadComponent
     * @brief 들어온 몸(`TriggerComponent`: 겹침 또는 거리, 활성자 태그로 거름)이 부스트 계약(`IBoostReceiver`, 바디 없는 탈것 등)을 내보내면 `_duration` 초 부스트를 겁니다. 계약이 없는 몸은 지나가고, 거절하면 경고를 남깁니다.
     * @details 부스트 세기는 받는 쪽 튜닝(탈것의 부스트 모듈)이 정하고 패드는 시간만 준다(트랙 패드 `KartTrack::applyBoostPad` 와 같은 길). 건 횟수는 발동 수(`_fireCount`)다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Boost Pad", Tooltip = "Boosts whatever starts overlapping and accepts boosts (IBoostReceiver; the receiver tuning sets the strength)" )
    class SW_GF_API BoostPadComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        BoostPadComponent();
        ~BoostPadComponent() override = default;

        /** @brief @p target 이 부스트 계약을 내보내면 부스트를 겁니다. 받았으면 true 입니다. 진입이 부르고 스크립트도 부를 수 있습니다(직접 부르면 발동 수는 세지 않는다). */
        bool boost( GameObject& target );

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( Category = "Boost", DisplayName = "Duration", Min = 0.0, Units = s )
        float32 _duration;
    };
} // namespace sw
