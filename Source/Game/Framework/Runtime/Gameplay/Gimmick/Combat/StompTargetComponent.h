/**
 * @file StompTargetComponent.h
 * @brief 위에서 밟으면 쓰러지는 적의 머리 볼륨입니다(슈퍼 마리오). 내려오는 몸만 밟기로 치고, 밟은 몸은 위로 튕깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/Math.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class StompTargetComponent
     * @brief 한 번 밟히면 같은 오브젝트의 몸(메시 · 콜라이더)을 끕니다. 볼륨은 머리 위에 얇게 둡니다. 서버가 판정합니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Stomp Target", Tooltip = "Defeated when a falling body lands on it; the stomper bounces" )
    class SW_GAME_API StompTargetComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit StompTargetComponent( GameObject& owner );
        ~StompTargetComponent() override = default;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        friend struct StompTargetComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief @p incoming 속도로 내려온 몸이 튕겨 나갈 속도입니다. 내려오는 중이 아니면 밟기가 아니라 비어 있습니다. */
        [[nodiscard]] static optional<float3> computeBounce( const float3& incoming, float32 bounceSpeed );

    private:
        PROPERTY( Category = "Stomp", DisplayName = "Bounce Speed", Min = 0.0, Units = "m/s" )
        float32 _bounceSpeed{ 7.0f };

        PROPERTY( RuntimeState, Category = "Stomp", DisplayName = "Stomp Count", Tooltip = "Runtime" )
        int32 _stompCount{ 0 };
    };
} // namespace sw
