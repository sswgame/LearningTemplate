/**
 * @file BombSiteComponent.h
 * @brief 폭파 지점 하나의 라운드입니다. 반지름 안의 공격 · 방어 편(태그)으로 `BombRoundState` 를 흘립니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Gameplay/Match/BombRoundState.h"
#include "Game/Framework/Runtime/Gameplay/Match/RoundSeries.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class BombSiteComponent
     * @brief 지점 하나입니다. 소유자 자리에서 수평 거리 `_radius` 안의 켜진 오브젝트를 편 태그로 봅니다.
     * @details 남의 오브젝트를 읽으므로 셈은 틱 뒤 게임 스레드에서 고정 걸음마다 합니다.
     */
    REFLECT( Category = "Match", DisplayName = "Bomb Site", Tooltip = "Attackers plant here and defenders defuse before the fuse ends" )
    class SW_GAME_API BombSiteComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( BombSiteComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit BombSiteComponent( GameObject& owner );
        ~BombSiteComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 쌓인 걸음만큼 라운드를 흘립니다. 게임 스레드, 틱 밖(프레임 시스템이 부른다). */
        void advancePending( GameObjectManager& manager );

    private:
        void queueStep() { ++_pendingStepCount; }
        /** @brief 한 걸음입니다. 라운드 중이면 지점 규칙을, 대기 중이면 대기를 흘립니다. */
        void advanceStep( bool bAttackerTagged, bool bDefenderTagged );
        /** @brief @p tags 를 가진 켜진 오브젝트가 지점 안에 하나라도 있으면 true 입니다. */
        bool pollPresence( const GameObjectManager& manager, const TagContainer& tags );

    private:
        PROPERTY( Category = "Bomb Site", DisplayName = "Radius", Min = 0.0, Units = m )
        float32 _radius{ 3.0f };
        PROPERTY( Category = "Bomb Site", DisplayName = "Round Time", Min = 0.01, Units = s )
        Duration _roundTime{ Duration::fromSeconds( 115 ) };
        PROPERTY( Category = "Bomb Site", DisplayName = "Plant Time", Min = 0.01, Units = s )
        Duration _plantTime{ Duration::fromSeconds( 3 ) };
        PROPERTY( Category = "Bomb Site", DisplayName = "Fuse Time", Min = 0.01, Units = s )
        Duration _fuseTime{ Duration::fromSeconds( 40 ) };
        PROPERTY( Category = "Bomb Site", DisplayName = "Defuse Time", Min = 0.01, Units = s )
        Duration _defuseTime{ Duration::fromSeconds( 10 ) };
        PROPERTY( Category = "Bomb Site", DisplayName = "Attacker Tags" )
        TagContainer _attackerTags{};
        PROPERTY( Category = "Bomb Site", DisplayName = "Defender Tags" )
        TagContainer _defenderTags{};
        PROPERTY( Category = "Bomb Site", DisplayName = "Rounds To Win", Min = 1 )
        int32 _roundsToWin{ 1 };
        PROPERTY( Category = "Bomb Site", DisplayName = "Swap After", Tooltip = "Sides swap after this many rounds (0 never)", Min = 0 )
        int32 _swapAfter{ 0 };
        PROPERTY( Category = "Bomb Site", DisplayName = "Intermission", Min = 0.0, Units = s )
        Duration _intermission{ Duration::fromSeconds( 5 ) };

        PROPERTY( RuntimeState )
        RoundSeries _series{};
        PROPERTY( RuntimeState, Category = "Bomb Site", DisplayName = "Match Winner", Tooltip = "Runtime, team 0 or 1, -1 none" )
        int32 _matchWinner{ kNoTeam };
        PROPERTY( RuntimeState, Category = "Bomb Site", DisplayName = "Phase", Tooltip = "Runtime, BombRoundPhase" )
        BombRoundPhase _phase{ BombRoundPhase::Waiting };
        PROPERTY( RuntimeState, Category = "Bomb Site", DisplayName = "Winner", Tooltip = "Runtime, team that won the last round (0 or 1), -1 none" )
        int32 _winner{ kNoTeam };
        PROPERTY( RuntimeState )
        float32 _elapsed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _plantProgress{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _fuseProgress{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _defuseProgress{ 0.0f };
        PROPERTY( RuntimeState )
        int32 _pendingStepCount{ 0 };
        PROPERTY( Transient )
        vector<GameObject*> _listTagged{};
    };
} // namespace sw
