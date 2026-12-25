/**
 * @file TicketCounterComponent.h
 * @brief 두 편의 티켓판입니다. 씬의 점령 거점(`CapturePointComponent`)을 더 적게 가진 편이 거점 차이만큼 티켓을 잃습니다(배틀필드 컨퀘스트).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/Countdown.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class TicketCounterComponent
     * @brief 티켓이 0 이 된 편이 집니다(`_losingTeam`). 진 뒤에는 더 깎지 않습니다.
     */
    REFLECT( Category = "Match", DisplayName = "Ticket Board", Tooltip = "Drains tickets of the side holding fewer capture points" )
    class SW_GAME_API TicketCounterComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit TicketCounterComponent( GameObject& owner );
        ~TicketCounterComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        int32 getLosingTeam() const { return _losingTeam; }

    private:
        void queueStep() { ++_pendingStepCount; }
        /** @brief 거점을 세고 쌓인 걸음만큼 티켓을 깎습니다. 게임 스레드, 틱 밖. */
        void advance( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Tickets", DisplayName = "Start Tickets", Min = 1 )
        int32 _startTickets{ 100 };
        PROPERTY( Category = "Tickets", DisplayName = "Drain Per Second", Min = 0.0, Tooltip = "Tickets lost each second for each capture point of difference" )
        float32 _drainPerSecond{ 1.0f };

        PROPERTY( RuntimeState, Category = "Tickets", DisplayName = "First Tickets", Tooltip = "Runtime" )
        int32 _firstTickets{ 0 };
        PROPERTY( RuntimeState, Category = "Tickets", DisplayName = "Second Tickets", Tooltip = "Runtime" )
        int32 _secondTickets{ 0 };
        PROPERTY( RuntimeState, Category = "Tickets", DisplayName = "Losing Team", Tooltip = "Runtime, -1 until one side runs out" )
        int32 _losingTeam{ kNoTeam };
        PROPERTY( RuntimeState )
        RateAccumulator _firstDrain{};
        PROPERTY( RuntimeState )
        RateAccumulator _secondDrain{};
        PROPERTY( RuntimeState )
        int32 _pendingStepCount{ 0 };
        PROPERTY( Transient )
        vector<ComponentHandle> _listPointScratch{};
    };
} // namespace sw
