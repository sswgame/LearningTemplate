/**
 * @file DelayedResultComponent.h
 * @brief 선택이 며칠 뒤에 돌아오는 결과입니다(Red Dead Redemption 2 의 편지 · 마주침). 선택 플래그가 서면 날짜를 잡고, 그 날이 되면 동작을 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Gameplay/Behavior/FlagName.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 결과 하나가 이번에 할 일입니다. */
    ENUM()
    enum class ResultStep : uint8
    {
        Wait = 0,
        Schedule,
        Deliver,
    };

    /** @brief 선택 하나와 그 결과입니다. */
    REFLECT()
    struct SW_GAME_API DelayedResultEntry
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Flag that records the choice" )
        FlagName _trigger{};
        PROPERTY( Tooltip = "Flag that keeps the schedule in the save: 0 none, due day + 1, -1 delivered" )
        FlagName _state{};
        PROPERTY( Min = 0, Tooltip = "Game days between the choice and the result" )
        int32 _delayDays{ 1 };
        PROPERTY( Tooltip = "Game actions run when the result comes back, separated by ';'", Meta = "GameActionList" )
        string _actions{};
    };

    /**
     * @class DelayedResultComponent
     * @brief 플레이어에 둡니다. 동작의 대상은 그 오브젝트이고, 플래그와 날짜는 씬의 판 상태(`GameStateComponent`)입니다.
     * @details 컴포넌트는 저장할 상태가 없습니다. 잡은 날과 전달 여부가 `_state` 플래그라 세이브에 그대로 실립니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Delayed Result", Tooltip = "Runs actions some game days after a choice flag is set; needs a Game State in the scene" )
    class SW_GAME_API DelayedResultComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit DelayedResultComponent( GameObject& owner );
        ~DelayedResultComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    private:
        friend struct DelayedResultComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 선택 플래그 값 @p trigger 와 일정 플래그 값 @p state 로 @p day 에 할 일을 정합니다. */
        static ResultStep decide( int32 trigger, int32 state, int32 day );

    private:
        static constexpr int32 kDeliveredState = -1; ///< 일정 플래그의 "전달함" 값

        /** @brief 날짜를 잡고 때가 된 결과를 전달합니다. 게임 스레드, 틱 밖. */
        void advanceResults( const GameObjectManager& manager );

    private:
        PROPERTY( Category = "Result", DisplayName = "Results" )
        vector<DelayedResultEntry> _listResult{};
        PROPERTY( NoSave )
        vector<vector<GameActionCall>> _listCall; ///< `_listResult` 의 `_actions` 를 읽은 것
    };
} // namespace sw
