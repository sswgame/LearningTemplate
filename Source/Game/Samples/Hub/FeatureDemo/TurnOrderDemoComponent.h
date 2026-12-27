/**
 * @file TurnOrderDemoComponent.h
 * @brief 턴 순서(`TurnOrder`)의 시연입니다 — 행위자 속도 목록으로 라운드제나 타임라인제 차례를 세우고, 개발 명령이 차례를 넘기고 늦추고 뺍니다.
 * @details 앞으로의 차례는 상태 칸 `_orderText`(행위자 번호를 쉼표로 이은 글)로 보인다. 시나리오: `dev/game/automation/gameplay/turn_order.scenario.xml`(무대 maps/gameplay/turn_order).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/TurnOrder.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class TurnOrderDemoComponent
     * @brief 행위자 번호는 속도 목록의 자리다. 차례는 개발 명령 `turn.next` · `turn.delay` · `turn.priority` · `turn.remove` 로만 바뀝니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Turn Order Demo", Tooltip = "Turn order of actors by speed (rounds or timeline), driven by dev commands" )
    class TurnOrderDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit TurnOrderDemoComponent( GameObject& owner );
        ~TurnOrderDemoComponent() override;

        /** @brief 다음 차례로 넘깁니다. */
        void advanceTurn();
        /** @brief 행위자의 차례를 @p amount(한 차례의 비율)만큼 늦춥니다(타임라인제). */
        void delayCombatant( int32 combatantID, float32 amount );
        /** @brief 이번 라운드의 우선도를 정하고 순서를 다시 정합니다(라운드제). */
        void setPriority( int32 combatantID, int32 priority );
        /** @brief 쓰러진 행위자를 뺍니다. */
        void removeCombatant( int32 combatantID );
        /** @brief 이 번호의 행위자가 있으면 true 입니다. */
        bool hasCombatant( int32 combatantID ) const { return _order.hasCombatant( combatantID ); }

        int32         getCurrentCombatant() const { return _currentCombatant; }
        const string& getOrderText() const { return _orderText; }

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;

    private:
        /** @brief 상태 칸(라운드 · 앞으로의 차례)을 순서에서 옮깁니다. */
        void refreshState();

    private:
        PROPERTY( Category = "Turn Order", DisplayName = "Mode" )
        TurnOrderMode _mode{ TurnOrderMode::Rounds };
        PROPERTY( Category = "Turn Order", DisplayName = "Speeds", Tooltip = "Speed of each actor (the index is the actor id)" )
        vector<float32> _listSpeed{};
        PROPERTY( Category = "Turn Order", DisplayName = "Preview Count", Min = 1 )
        int32 _previewCount{ 6 };
        PROPERTY( Category = "Turn Order", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 1 };

        PROPERTY( RuntimeState, Min = -1 )
        int32 _currentCombatant{ constant::invalid_index::kInt32 }; ///< 지금 차례(-1 은 아직 없음)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _round{ 0 };
        PROPERTY( RuntimeState )
        string _orderText{}; ///< 앞으로의 차례

        PROPERTY( RuntimeState )
        TurnOrder _order{};
    };
} // namespace sw
