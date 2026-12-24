/**
 * @file WaterSoundComponent.h
 * @brief 급류 · 폭포의 거친 정도가 같은 오브젝트의 반복 소리를 움직입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class WaterSoundComponent
     * @brief 이 오브젝트 자리의 물 거친 정도(`WaterBodyComponent::computeTurbulence`, 0..1)를 소리 파라미터 `_parameter` 로 겁니다.
     * @details 소리는 같은 오브젝트의 `AudioEmitterComponent` 가 반복해 내고, 파라미터를 음량에 잇는 것은 이벤트 라이브러리다(언리얼 Water 의 강 오디오 — 강 값이 MetaSound 파라미터를 움직인다).
     *          물을 덮지 않는 자리는 0 이다.
     */
    REFLECT( Category = "Audio", DisplayName = "Water Sound", Tooltip = "Drives a sound parameter on this object's emitters from the water turbulence here (rapids and waterfalls)" )
    class SW_GAME_API WaterSoundComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit WaterSoundComponent( GameObject& owner )
            : SceneComponent{ owner }
        {
        }
        ~WaterSoundComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 마지막 틱이 건 거친 정도(0..1)입니다. */
        float32 getTurbulence() const { return _turbulence; }
        void    setParameterName( const hashed_string& name ) { _parameter = name; }

    private:
        /** @brief 게임 스레드에서 에미터에 값을 겁니다. */
        void applyParameter() const;

    private:
        PROPERTY( Required, Category = "Audio", DisplayName = "Parameter", Tooltip = "Sound parameter (RTPC) that receives the turbulence, 0 calm .. 1 white water" )
        hashed_string _parameter{};
        PROPERTY( Transient, ReadOnly, Category = "Audio", Watch = "Water.Turbulence", Tooltip = "Water turbulence at this spot, 0..1" )
        float32 _turbulence{ 0.0f };
    };
} // namespace sw
