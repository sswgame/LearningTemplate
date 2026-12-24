/**
 * @file InteractionBotComponent.h
 * @brief 같은 오브젝트의 `InteractorComponent` 를 사람 대신 누르는 봇 입력입니다(폭파 지점의 상대 편).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class InteractionBotComponent
     * @brief 안내가 `_reactionDelay` 동안 계속 보이면 누르고, 진행이 끝나거나 끊기면 떼고 다시 기다립니다.
     * @details 언리얼 AI 컨트롤러가 사람과 같은 입력 함수를 부르는 자리입니다. 누를 수 있는지는 `InteractorComponent` 가 정합니다.
     *          `InteractorComponent` 에 `_interactButton` 이 있으면 폰 의도를 읽으므로 비워 둡니다.
     */
    REFLECT( Category = "Interaction", DisplayName = "Interaction Bot", Tooltip = "Holds interact for a non-player once a prompt has shown for the reaction delay" )
    class SW_GAME_API InteractionBotComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( InteractionBotComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit InteractionBotComponent( GameObject& owner );
        ~InteractionBotComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        void advanceStep();

    private:
        PROPERTY( Category = "Interaction", DisplayName = "Reaction Delay", Min = 0.0, Units = s )
        Duration _reactionDelay{ Duration::fromSeconds( 1 ) };

        PROPERTY( RuntimeState )
        float32 _waited{ 0.0f };
        PROPERTY( RuntimeState )
        uint8 _bHeld : 1;
    };
} // namespace sw
