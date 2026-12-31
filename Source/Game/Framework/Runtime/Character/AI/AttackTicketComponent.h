/**
 * @file AttackTicketComponent.h
 * @brief 한 대상을 동시에 치는 적 수를 정하는 공격 차례표입니다(갓 오브 워 · 라스트 오브 어스의 공격 토큰).
 * @details 차례표는 맞는 쪽(`AttackTicketComponent`)에 두고, 치려는 쪽(`AttackTicketSeekerComponent`)이 자기 표 상태를 든다 — 적 명단 컨테이너를 두지 않아 판정은 적 수에 선형이다.
 *          조종자는 감각에 잡힌 대상을 `engage` 하고 결과를 블랙보드에 적어 행동 트리가 읽는다. 감각이 다른 팀만 잡으므로 적대 관계는 여기서 다시 보지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class AttackTicketSeekerComponent
     * @brief 차례표를 받아 치려는 몸입니다(적의 폰에 단다). 표가 있는 동안만 치고, 없으면 바깥 고리에서 기다립니다.
     */
    REFLECT( Category = "AI", DisplayName = "Attack Ticket Seeker", Tooltip = "Waits for an attack ticket of the object it engages; only ticket holders strike" )
    class SW_GAME_API AttackTicketSeekerComponent : public Component
    {
        friend class AttackTicketComponent; ///< 표는 차례표만 주고 거둔다

    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( AttackTicketSeekerComponent );

        explicit AttackTicketSeekerComponent( GameObject& owner )
            : Component{ owner }
            , _bReleased{ SW_FALSE }
        {
        }
        ~AttackTicketSeekerComponent() override = default;

        /** @brief 노리는 대상을 정합니다(무효 핸들이면 그만둡니다). 대상이 바뀌면 쥔 표와 기다린 시간을 버립니다. */
        // shortcut: 조종자만 그만두게 한다. 살아 있는 폰을 조종자가 놓으면 마지막 대상에 계속 선다 — 빙의를 바꾸는 게임이 쓰면 빙의 해제에서 engage({}) 한다.
        void engage( const GameObjectHandle& target );
        bool hasTicket() const { return _hold.isActive(); }

    private:
        PROPERTY( RuntimeState )
        GameObjectHandle _target{};
        PROPERTY( RuntimeState )
        Countdown _hold{}; ///< 표를 쥐는 남은 시간
        PROPERTY( RuntimeState )
        float32 _waitTime{ 0.0f }; ///< 표 없이 기다린 시간(s)
        PROPERTY( NoSave )
        uint8 _bReleased : 1; ///< 이번 판정에서 표를 놓았다 — 기다리던 몸이 먼저 받는다
    };

    /**
     * @class AttackTicketComponent
     * @brief 이 오브젝트를 동시에 치는 수를 제한합니다. 표는 `_holdTime` 동안 쥐고, 끝나면 점수(가까움 · 앞쪽 · 기다린 시간)가 높은 몸에게 넘깁니다.
     * @details 수는 `_limit` × 난이도 배율(콘텐츠 규칙 `difficulty` 가 `_listDifficultyScale` 에서 고른다, 최소 1)이다. 죽거나 숨거나 꺼진 몸은 그 자리에서 표를 놓는다.
     */
    REFLECT( Category = "AI", DisplayName = "Attack Tickets", Tooltip = "Limits how many attackers strike this object at once; the rest wait on an outer ring" )
    class SW_GAME_API AttackTicketComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit AttackTicketComponent( GameObject& owner );
        ~AttackTicketComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 표 없이 @p from 에 선 몸이 기다릴 자리입니다 — 이 오브젝트에서 @p from 쪽으로 바깥 고리 위, 높이는 @p from 의 것. */
        float3 computeWaitPosition( const float3& from ) const;

    private:
        /** @brief 쥔 표의 시간을 흘리고 빈 표를 나눠 줍니다. 게임 스레드, 틱 뒤입니다. */
        void assignTickets( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Attack Tickets", DisplayName = "Attackers", Min = 1, Tooltip = "Attackers at once before the difficulty scale" )
        int32 _limit{ 2 };
        PROPERTY( Category = "Attack Tickets", DisplayName = "Difficulty Scale", Tooltip = "Multiplies the attacker count, picked by the content rule difficulty" )
        vector<float32> _listDifficultyScale{};
        PROPERTY( Category = "Attack Tickets", DisplayName = "Hold Time", Min = 0.1, Units = s )
        Duration _holdTime{ Duration::fromSeconds( 2 ) };
        PROPERTY( Category = "Attack Tickets", DisplayName = "Outer Ring Radius", Min = 0.1, Units = m, Tooltip = "Attackers without a ticket wait this far away", Meta = "Shape=Circle, ShapeAxes=Ground" )
        float32 _ringRadius{ 4.0f };
        PROPERTY( Category = "Score", DisplayName = "Closeness Weight", Min = 0.0 )
        float32 _closenessWeight{ 1.0f };
        PROPERTY( Category = "Score", DisplayName = "Front Weight", Min = 0.0, Tooltip = "Prefers attackers this object faces" )
        float32 _frontWeight{ 0.5f };
        PROPERTY( Category = "Score", DisplayName = "Wait Weight", Min = 0.1, Tooltip = "Score per second without a ticket; above zero so that every attacker gets a turn" )
        float32 _waitWeight{ 1.0f };

        PROPERTY( NoSave )
        float32 _stepTime{ 0.0f }; ///< 이번 프레임의 게임 시간. 틱 뒤 판정이 읽는다
        PROPERTY( NoSave, ReadOnly, Watch = "AttackTicket.Holders", Tooltip = "Attackers holding a ticket" )
        int32 _holderCount{ 0 };
    };
} // namespace sw
