#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSkirmishField{};
        template <>
        constexpr PrivateField<&SkirmishGameModeComponent::_speed> kSkirmishField<struct Speed>{};

        /** @brief 열린 판의 유닛 · 건물 중 @p predicate 가 참인 수입니다. 판이 열려 있지 않으면 nullopt 입니다. */
        template <typename Predicate>
        optional<uint32> countUnits( const SkirmishMatch& match, Predicate&& predicate )
        {
            if ( match.isOpen() == false )
                return nullopt;
            uint32 count = 0;
            match.getWorld().forEachUnit( [&]( const RTSUnit& unit )
            {
                count += predicate( unit ) ? 1u : 0u;
            } );
            return count;
        }

        /** @brief @p predicate 에 맞는 살아 있는 유닛의 가장 큰 X 입니다. 판이 닫혔거나 맞는 유닛이 없으면 값이 없다. */
        template <typename TPredicate>
        optional<float32> findLargestX( const SkirmishMatch& match, const TPredicate& predicate )
        {
            if ( match.isOpen() == false )
                return nullopt;
            optional<float32> largest{};
            match.getWorld().forEachUnit( [&]( const RTSUnit& unit )
            {
                if ( predicate( unit ) )
                    largest = MathUtil::max( largest.value_or( unit._position._x ), unit._position._x );
            } );
            return largest;
        }
    } // namespace

    /**
     * @struct SkirmishGameModeDevEntries
     * @brief `SkirmishGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SkirmishGameModeDevEntries final : DevEntryExtension<SkirmishGameModeDevEntries, SkirmishGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 두 진영의 유닛 · 건물 수의 합입니다(AI 가 일꾼 · 군대를 늘리는지 본다). */
        FUNCTION( Watch = "Skirmish.UnitCount", Tooltip = "Units and buildings of both players" )
        optional<uint32> findUnitCount() const
        {
            return countUnits( getTarget().getMatch(), []( const RTSUnit& /*unit*/ )
            {
                return true;
            } );
        }
        /** @brief 한 단계 넘게 진급한 살아 있는 유닛 수입니다. 판이 열리기 전이면 값이 없다. */
        FUNCTION( Watch = "Skirmish.VeteranCount", Tooltip = "Living units with at least one veteran rank" )
        optional<uint32> findVeteranCount() const
        {
            return countUnits( getTarget().getMatch(), [this]( const RTSUnit& unit )
            {
                return getTarget().getWorld().getCatalog().getRules().computeVeteranRank( unit._kills ) > 0;
            } );
        }
        /** @brief 이 화면 플레이어의 모자란 전력(쓰는 양 - 내는 양, 넉넉하면 0)입니다. */
        FUNCTION( Watch = "Skirmish.PowerShortage", Tooltip = "Power the local player is short of (0 when powered)" )
        optional<uint32> findPowerShortage() const
        {
            const RTSSimulation::Player* const pPlayer = getTarget().getMatch().isOpen() ? getTarget().getWorld().findPlayer( getTarget().getLocalPlayer() ) : nullptr;
            if ( pPlayer == nullptr )
                return nullopt;
            return static_cast<uint32>( MathUtil::max( 0, pPlayer->_powerUsed - pPlayer->_powerProduced ) );
        }
        /** @brief 이 화면 플레이어가 끝낸 연구 · 시대 · 진영 보너스 수입니다. */
        FUNCTION( Watch = "Skirmish.ResearchCount", Tooltip = "Researches the local player finished" )
        optional<uint32> findResearchCount() const
        {
            const RTSSimulation::Player* const pPlayer = getTarget().getMatch().isOpen() ? getTarget().getWorld().findPlayer( getTarget().getLocalPlayer() ) : nullptr;
            if ( pPlayer == nullptr )
                return nullopt;
            return static_cast<uint32>( pPlayer->_listResearch.size() );
        }
        /** @brief 이 화면 플레이어의 충전이 끝난 초무기 수입니다. */
        FUNCTION( Watch = "Skirmish.SuperweaponReadyCount", Tooltip = "Charged superweapons of the local player" )
        optional<uint32> findSuperweaponReadyCount() const
        {
            return countUnits( getTarget().getMatch(), [player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                return unit._owner == player && unit._pDef->isSuperweapon() && unit._charge >= unit._pDef->_chargeTime.toSecondsFloat32();
            } );
        }
        /** @brief 이 화면 플레이어의 순찰 중인 유닛 수입니다. */
        FUNCTION( Watch = "Skirmish.PatrolCount", Tooltip = "Local player units on patrol" )
        optional<uint32> findPatrolCount() const
        {
            return countUnits( getTarget().getMatch(), [player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                const RTSOrder* const pOrder = unit.findOrder();
                return unit._owner == player && pOrder != nullptr && pOrder->_type == RTSOrderType::Patrol;
            } );
        }
        /** @brief 이 화면 플레이어의 살아 있는 영웅 수입니다. */
        FUNCTION( Watch = "Skirmish.HeroCount", Tooltip = "Living heroes of the local player" )
        optional<uint32> findHeroCount() const
        {
            return countUnits( getTarget().getMatch(), [player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                return unit._owner == player && unit._pDef->_bHero;
            } );
        }
        /** @brief 이 화면 플레이어의 건물 · 수송에 타고 있는 유닛 수입니다. */
        FUNCTION( Watch = "Skirmish.GarrisonCount", Tooltip = "Local player units inside buildings or transports" )
        optional<uint32> findGarrisonCount() const
        {
            return countUnits( getTarget().getMatch(), [player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                return unit._owner == player && unit.isContained();
            } );
        }
        /** @brief 이 화면 플레이어의 잔액이 0 보다 큰 자원 종류 수입니다. */
        FUNCTION( Watch = "Skirmish.OwnedResourceCount", Tooltip = "Resources the local player has any of" )
        optional<uint32> findOwnedResourceCount() const
        {
            if ( getTarget().getMatch().isOpen() == false )
                return nullopt;
            uint32 count = 0;
            for ( const hashed_string& resource : getTarget().getWorld().getSettings()._listResource )
            {
                count += getTarget().getWorld().getBalance( getTarget().getLocalPlayer(), resource ) > 0 ? 1u : 0u;
            }
            return count;
        }
        /** @brief 명령 없이 서 있는 이 화면 플레이어의 배 수입니다. */
        FUNCTION( Watch = "Skirmish.IdleShipCount", Tooltip = "Local player ships without orders" )
        optional<uint32> findIdleShipCount() const
        {
            return countUnits( getTarget().getMatch(), [player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                return unit._owner == player && unit._pDef->_bNaval && unit.isIdle();
            } );
        }
        /** @brief 이 화면 플레이어가 가진 건물(성벽 포함) 수입니다. */
        FUNCTION( Watch = "Skirmish.OwnedBuildingCount", Tooltip = "Buildings the local player owns" )
        optional<uint32> findOwnedBuildingCount() const
        {
            return countUnits( getTarget().getMatch(), [player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                return unit._owner == player && unit.isBuilding();
            } );
        }
        /** @brief 열려 있는 성문 수입니다. */
        FUNCTION( Watch = "Skirmish.OpenGateCount", Tooltip = "Gates standing open" )
        optional<uint32> findOpenGateCount() const
        {
            return countUnits( getTarget().getMatch(), []( const RTSUnit& unit )
            {
                return unit._bOpen != SW_FALSE;
            } );
        }
        /** @brief 첩보원이 전력을 끊어 둔 플레이어 수입니다. */
        FUNCTION( Watch = "Skirmish.BlackoutCount", Tooltip = "Players whose power a spy has cut" )
        optional<uint32> findBlackoutCount() const
        {
            if ( getTarget().getMatch().isOpen() == false )
                return nullopt;
            uint32 count = 0;
            for ( int32 player = 0; player < getTarget().getMatch().getPlayerCount(); ++player )
            {
                const RTSSimulation::Player* const pPlayer = getTarget().getWorld().findPlayer( player );
                count += pPlayer != nullptr && pPlayer->_blackout.isActive() ? 1u : 0u;
            }
            return count;
        }
        /** @brief 터진 임무 트리거 수입니다. */
        FUNCTION( Watch = "Skirmish.TriggerCount", Tooltip = "Mission triggers that fired" )
        optional<uint32> findTriggerCount() const
        {
            if ( getTarget().getMatch().isOpen() == false )
                return nullopt;
            return static_cast<uint32>( getTarget().getMatch().countFiredTriggers() );
        }
        /** @brief 리플레이 중이면 1 입니다. */
        FUNCTION( Watch = "Skirmish.Replaying", Tooltip = "1 while a replay runs" )
        optional<uint32> findReplaying() const
        {
            if ( getTarget().getMatch().isOpen() == false )
                return nullopt;
            return getTarget().getMatch().isReplaying() ? 1u : 0u;
        }
        /** @brief 리플레이에서 아직 내지 않은 명령 수입니다. */
        FUNCTION( Watch = "Skirmish.PendingReplayCount", Tooltip = "Replay commands not issued yet" )
        optional<uint32> findPendingReplayCount() const
        {
            if ( getTarget().getMatch().isOpen() == false )
                return nullopt;
            return static_cast<uint32>( getTarget().getMatch().countPendingReplay() );
        }
        /** @brief 이 화면 플레이어의 눈에 지금 보이는 적 유닛 · 건물 수입니다(전장의 안개 — `RTSSimulation::isVisibleTo`). */
        FUNCTION( Watch = "Skirmish.VisibleEnemyCount", Tooltip = "Enemy units and buildings the local player sees through the fog of war" )
        optional<uint32> findVisibleEnemyCount() const
        {
            return countUnits( getTarget().getMatch(), [this, player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                return getTarget().getWorld().isEnemy( player, unit._owner ) && getTarget().getWorld().isVisibleTo( player, unit );
            } );
        }
        /** @brief 이 화면 플레이어의 적이 가진 살아 있는 @p defID 유닛 수입니다(짓는 중인 것 포함, 보이는지와 무관). */
        FUNCTION( Watch = "Skirmish.EnemyUnitCount", Tooltip = "Living units of the type key (unit id) the local player's enemies own, seen or not" )
        optional<uint32> findEnemyUnitCount( const hashed_string& defID ) const
        {
            return countUnits( getTarget().getMatch(), [this, &defID, player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                return getTarget().getWorld().isEnemy( player, unit._owner ) && unit._pDef->_id == defID;
            } );
        }
        /** @brief 이 화면 플레이어의 적이 가진 살아 있는 @p defID 유닛의 체력 합입니다. */
        FUNCTION( Watch = "Skirmish.EnemyHealth", Tooltip = "Summed health of the living units of the type key (unit id) the local player's enemies own" )
        optional<float32> findEnemyHealth( const hashed_string& defID ) const
        {
            if ( getTarget().getMatch().isOpen() == false )
                return nullopt;
            float32 health = 0.0f;
            getTarget().getWorld().forEachUnit( [this, &defID, &health, player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                if ( getTarget().getWorld().isEnemy( player, unit._owner ) && unit._pDef->_id == defID )
                    health += unit._hp;
            } );
            return health;
        }
        /** @brief 이 화면 플레이어의 @p defID 유닛 중 가장 큰 X 입니다. 그 유닛이 없으면 값이 없다. */
        FUNCTION( Watch = "Skirmish.OwnUnitX", Tooltip = "Largest X of the local player's living units of the type key (unit id)" )
        optional<float32> findOwnUnitX( const hashed_string& defID ) const
        {
            return findLargestX( getTarget().getMatch(), [&defID, player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                return unit._owner == player && unit._pDef->_id == defID;
            } );
        }
        /** @brief 적의 @p defID 유닛 중 가장 큰 X 입니다. 그 유닛이 없으면 값이 없다. */
        FUNCTION( Watch = "Skirmish.EnemyUnitX", Tooltip = "Largest X of the living units of the type key (unit id) the local player's enemies own" )
        optional<float32> findEnemyUnitX( const hashed_string& defID ) const
        {
            return findLargestX( getTarget().getMatch(), [this, &defID, player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                return getTarget().getWorld().isEnemy( player, unit._owner ) && unit._pDef->_id == defID;
            } );
        }
        /** @brief 이 화면 플레이어의 유닛 중 지금 명령이 이동이나 공격 이동인 수입니다(고르기 상한과 무관). */
        FUNCTION( Watch = "Skirmish.MovingCount", Tooltip = "Local player units whose current order is a move or an attack-move" )
        optional<uint32> findMovingCount() const
        {
            return countUnits( getTarget().getMatch(), [player = getTarget().getLocalPlayer()]( const RTSUnit& unit )
            {
                const RTSOrder* const pOrder = unit.findOrder();
                const bool            bMoves = pOrder != nullptr && ( pOrder->_type == RTSOrderType::Move || pOrder->_type == RTSOrderType::AttackMove );
                return unit._owner == player && bMoves;
            } );
        }
        /** @brief 이 화면 플레이어 지갑의 자원 @p resource 잔액입니다. */
        FUNCTION( Watch = "Skirmish.Balance", Tooltip = "Local player's balance of the resource key (Minerals, Gas, Crystal)" )
        optional<int64> findBalance( const hashed_string& resource ) const
        {
            if ( getTarget().getMatch().isOpen() == false )
                return nullopt;
            return getTarget().getWorld().getBalance( getTarget().getLocalPlayer(), resource );
        }
        /** @brief 이 화면 플레이어가 끝낸 시대 연구 수입니다(0 = 첫 시대). */
        FUNCTION( Watch = "Skirmish.Age", Tooltip = "Age researches the local player finished (0 = the first age)" )
        optional<int32> findAge() const
        {
            if ( getTarget().getMatch().isOpen() == false )
                return nullopt;
            return getTarget().getWorld().computeAge( getTarget().getLocalPlayer() );
        }
        /** @brief 판 상태(세이브와 같은 바이트)의 해시입니다. 일시정지 중에는 그대로다. */
        FUNCTION( Watch = "Skirmish.StateChecksum", Tooltip = "Hash of the match state bytes (unchanged while the match is paused)" )
        optional<uint32> findStateChecksum() const
        {
            if ( getTarget().getMatch().isOpen() == false )
                return nullopt;
            return getTarget().getMatch().computeChecksum();
        }
        /** @brief 판을 연 뒤 돈 월드 걸음 수입니다. */
        FUNCTION( Watch = "Skirmish.StepCount", Tooltip = "World steps since the match opened (a replay starts again at 0)" )
        optional<uint64> findStepCount() const
        {
            if ( getTarget().getMatch().isOpen() == false )
                return nullopt;
            return getTarget().getMatch().getStepIndex();
        }
        /** @brief 지금 배속입니다(1 = 보통). 2 인 대전에서는 쓰지 않아 처음 값 그대로다. */
        FUNCTION( Watch = "Skirmish.TimeScale", Tooltip = "Time scale of the match (1 = normal speed)" )
        float32 getTimeScale() const { return kSkirmishField<Speed>.read( getTarget() ).getTimeScale(); }
        /** @brief 일시정지 중이면 true 입니다. */
        FUNCTION( Watch = "Skirmish.SpeedPaused", Tooltip = "1 while the match is paused" )
        bool isSpeedPaused() const { return kSkirmishField<Speed>.read( getTarget() ).isPaused(); }
        /** @brief 컴퓨터가 맡은 플레이어 수입니다. 자동 플레이로 열렸으면 지도의 플레이어 수다. */
        FUNCTION( Watch = "Skirmish.AIPlayerCount", Tooltip = "Players the AI commander plays - every player of the map when the match opened in autoplay" )
        int32 countAIPlayers() const
        {
            int32 count = 0;
            for ( int32 player = 0; player < getTarget().getMatch().getPlayerCount(); ++player )
            {
                count += getTarget().getMatch().findAI( player ) != nullptr ? 1 : 0;
            }
            return count;
        }
        /**
         * @brief 플레이어 @p player 를 맡은 컴퓨터 상대의 행동 트리가 도는 잎(`GatherIdle` · `TrainWorkers` · `Defend` …)이고, 도는 잎이 없으면 `none` 입니다.
         *        그 플레이어를 컴퓨터가 맡지 않았거나 씬에 디렉터가 둘이면(`findInScene`) 값이 없다.
         */
        FUNCTION( Watch = "Skirmish.AITask", Tooltip = "Active behavior tree task of the AI commander playing player key (0 or 1)" )
        optional<string> findAITaskName( int32 player ) const
        {
            const GameObjectManager* const pManager = getTarget().findManager();
            const RTSCommanderAI* const    pAI      = pManager != nullptr && SkirmishGameModeComponent::findInScene( *pManager ) == &getTarget() ? getTarget().getMatch().findAI( player ) : nullptr;
            if ( pAI == nullptr )
                return nullopt;
            const utf8* const pTask = pAI->getActiveTaskName();
            return string( pTask != nullptr && pTask[0] != '\0' ? pTask : "none" );
        }
    };
} // namespace sw

#include "SkirmishGameModeDevEntries.cpp.gen.inl"
