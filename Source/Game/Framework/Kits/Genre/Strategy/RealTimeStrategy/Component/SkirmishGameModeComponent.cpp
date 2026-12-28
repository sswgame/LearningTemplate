#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommand.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct SkirmishGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "RTMS" };

            /** @brief 열린 판의 유닛 · 건물 중 @p predicate 가 참인 수입니다. 판이 열려 있지 않으면 nullopt 입니다. */
            template <typename Predicate>
            static optional<uint32> countUnits( const SkirmishMatch& match, Predicate&& predicate )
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
            static optional<float32> findLargestX( const SkirmishMatch& match, const TPredicate& predicate )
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
        };
    } // namespace

    SkirmishGameModeComponent::SkirmishGameModeComponent( GameObject& owner )
        : RTSGameModeComponent{ owner }
        , _pCommanderTree{}
        , _match{}
        , _stepEvents{}
    {
    }

    SkirmishGameModeComponent::~SkirmishGameModeComponent() = default;

    void SkirmishGameModeComponent::collectBehaviorTreeRunners( vector<BehaviorTreeDebugRunner>& outList ) const
    {
        for ( int32 player = 0; player < _match.getPlayerCount(); ++player )
        {
            const RTSCommanderAI* pAI = _match.findAI( player );
            if ( pAI == nullptr )
                continue;
            fixed_string<constant::buffer::kMax256> name;
            formatstring( name, "Player %#", player );
            BehaviorTreeDebugRunner& entry = outList.emplace_back();
            entry._name                    = name.view();
            entry._treePath                = _commanderTreePath.path();
            entry._pRunner                 = &pAI->getRunner();
        }
    }

    SkirmishGameModeComponent* SkirmishGameModeComponent::findInScene( const GameObjectManager& manager )
    {
        return manager.getComponentRegistry().findUnique<SkirmishGameModeComponent>();
    }

    void SkirmishGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( SkirmishGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            if ( io.validate( _match.isOpen() ) == false )
                return;                                        // 열린 판에만 읽는다
            _match.getWorld().relinkCatalog( *findCatalog() ); // 다시 읽힌 카탈로그면 새 판으로 읽는다. 열린 판은 카탈로그를 쥐고 있다
        }
        io.value( _match );
        io.end();
        if ( io.isReading() && io.isOk() )
        {
            if ( io.validate( _matchID != 0 ) == false )
                return; // 정체 없는 판(깨진 세이브)은 거절한다. 배속 범위는 반사 칸 `_speed` 의 읽기 검사가 본다
            _stepEvents.clear();
        }
    }

    optional<uint32> SkirmishGameModeComponent::findUnitCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, []( const RTSUnit& /*unit*/ )
        {
            return true;
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findVeteranCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, [this]( const RTSUnit& unit )
        {
            return getWorld().getCatalog().getRules().computeVeteranRank( unit._kills ) > 0;
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findPowerShortage() const
    {
        const RTSPlayer* const pPlayer = _match.isOpen() ? getWorld().findPlayer( getLocalPlayer() ) : nullptr;
        if ( pPlayer == nullptr )
            return nullopt;
        return static_cast<uint32>( MathUtil::max( 0, pPlayer->_powerUsed - pPlayer->_powerProduced ) );
    }

    optional<uint32> SkirmishGameModeComponent::findResearchCount() const
    {
        const RTSPlayer* const pPlayer = _match.isOpen() ? getWorld().findPlayer( getLocalPlayer() ) : nullptr;
        if ( pPlayer == nullptr )
            return nullopt;
        return static_cast<uint32>( pPlayer->_researches.size() );
    }

    optional<uint32> SkirmishGameModeComponent::findSuperweaponReadyCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, [player = getLocalPlayer()]( const RTSUnit& unit )
        {
            return unit._owner == player && unit._pDef->isSuperweapon() && unit._charge >= unit._pDef->_chargeTime.toSecondsFloat32();
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findPatrolCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, [player = getLocalPlayer()]( const RTSUnit& unit )
        {
            const RTSOrder* const pOrder = unit.findOrder();
            return unit._owner == player && pOrder != nullptr && pOrder->_type == RTSOrderType::Patrol;
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findHeroCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, [player = getLocalPlayer()]( const RTSUnit& unit )
        {
            return unit._owner == player && unit._pDef->_bHero;
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findGarrisonCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, [player = getLocalPlayer()]( const RTSUnit& unit )
        {
            return unit._owner == player && unit.isContained();
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findOwnedResourceCount() const
    {
        if ( _match.isOpen() == false )
            return nullopt;
        uint32 count = 0;
        for ( const hashed_string& resource : getWorld().getSettings()._resources )
        {
            count += getWorld().getBalance( getLocalPlayer(), resource ) > 0 ? 1u : 0u;
        }
        return count;
    }

    optional<uint32> SkirmishGameModeComponent::findIdleShipCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, [player = getLocalPlayer()]( const RTSUnit& unit )
        {
            return unit._owner == player && unit._pDef->_bNaval && unit.isIdle();
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findOwnedBuildingCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, [player = getLocalPlayer()]( const RTSUnit& unit )
        {
            return unit._owner == player && unit.isBuilding();
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findOpenGateCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, []( const RTSUnit& unit )
        {
            return unit._bOpen != SW_FALSE;
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findBlackoutCount() const
    {
        if ( _match.isOpen() == false )
            return nullopt;
        uint32 count = 0;
        for ( int32 player = 0; player < _match.getPlayerCount(); ++player )
        {
            const RTSPlayer* const pPlayer = getWorld().findPlayer( player );
            count += pPlayer != nullptr && pPlayer->_blackout.isActive() ? 1u : 0u;
        }
        return count;
    }

    optional<uint32> SkirmishGameModeComponent::findTriggerCount() const
    {
        if ( _match.isOpen() == false )
            return nullopt;
        return static_cast<uint32>( _match.countFiredTriggers() );
    }

    optional<uint32> SkirmishGameModeComponent::findVisibleEnemyCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, [this, player = getLocalPlayer()]( const RTSUnit& unit )
        {
            return getWorld().isEnemy( player, unit._owner ) && getWorld().isVisibleTo( player, unit );
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findEnemyUnitCount( const hashed_string& defID ) const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, [this, &defID, player = getLocalPlayer()]( const RTSUnit& unit )
        {
            return getWorld().isEnemy( player, unit._owner ) && unit._pDef->_id == defID;
        } );
    }

    optional<float32> SkirmishGameModeComponent::findEnemyHealth( const hashed_string& defID ) const
    {
        if ( _match.isOpen() == false )
            return nullopt;
        float32 health = 0.0f;
        getWorld().forEachUnit( [this, &defID, &health, player = getLocalPlayer()]( const RTSUnit& unit )
        {
            if ( getWorld().isEnemy( player, unit._owner ) && unit._pDef->_id == defID )
                health += unit._hp;
        } );
        return health;
    }

    optional<float32> SkirmishGameModeComponent::findOwnUnitX( const hashed_string& defID ) const
    {
        return SkirmishGameModeComponentInternal::findLargestX( _match, [&defID, player = getLocalPlayer()]( const RTSUnit& unit )
        {
            return unit._owner == player && unit._pDef->_id == defID;
        } );
    }

    optional<float32> SkirmishGameModeComponent::findEnemyUnitX( const hashed_string& defID ) const
    {
        return SkirmishGameModeComponentInternal::findLargestX( _match, [this, &defID, player = getLocalPlayer()]( const RTSUnit& unit )
        {
            return getWorld().isEnemy( player, unit._owner ) && unit._pDef->_id == defID;
        } );
    }

    optional<uint32> SkirmishGameModeComponent::findMovingCount() const
    {
        return SkirmishGameModeComponentInternal::countUnits( _match, [player = getLocalPlayer()]( const RTSUnit& unit )
        {
            const RTSOrder* const pOrder = unit.findOrder();
            const bool            bMoves = pOrder != nullptr && ( pOrder->_type == RTSOrderType::Move || pOrder->_type == RTSOrderType::AttackMove );
            return unit._owner == player && bMoves;
        } );
    }

    optional<int64> SkirmishGameModeComponent::findBalance( const hashed_string& resource ) const
    {
        if ( _match.isOpen() == false )
            return nullopt;
        return getWorld().getBalance( getLocalPlayer(), resource );
    }

    optional<int32> SkirmishGameModeComponent::findAge() const
    {
        if ( _match.isOpen() == false )
            return nullopt;
        return getWorld().computeAge( getLocalPlayer() );
    }

    optional<uint32> SkirmishGameModeComponent::findStateChecksum() const
    {
        if ( _match.isOpen() == false )
            return nullopt;
        return _match.computeChecksum();
    }

    optional<uint64> SkirmishGameModeComponent::findStepCount() const
    {
        if ( _match.isOpen() == false )
            return nullopt;
        return _match.getStepIndex();
    }

    int32 SkirmishGameModeComponent::countAIPlayers() const
    {
        int32 count = 0;
        for ( int32 player = 0; player < _match.getPlayerCount(); ++player )
        {
            count += _match.findAI( player ) != nullptr ? 1 : 0;
        }
        return count;
    }

    optional<string> SkirmishGameModeComponent::findAITaskName( int32 player ) const
    {
        const GameObjectManager* const pManager = findManager();
        const RTSCommanderAI* const    pAI      = pManager != nullptr && findInScene( *pManager ) == this ? _match.findAI( player ) : nullptr;
        if ( pAI == nullptr )
            return nullopt;
        const utf8* const pTask = pAI->getActiveTaskName();
        return string( pTask != nullptr && pTask[0] != '\0' ? pTask : "none" );
    }

    bool SkirmishGameModeComponent::startGame()
    {
        if ( loadGameCatalog() == false )
            return false;
        if ( loadRequired( _commanderTreePath, _pCommanderTree ) == false )
            return false;
        // AI · 맵 배치가 쓰는 유닛 id 는 유닛 카탈로그에 있어야 한다.
        const auto hasAIUnits = [this]( const RTSCommanderUnits& units )
        { return hasUnits( { &units._workerID, &units._depotID, &units._supplyID, &units._productionID, &units._armyUnitID } ); };
        if ( hasAIUnits( _matchSettings._units ) == false )
            return false;
        for ( const SkirmishFactionUnits& faction : _matchSettings._factionUnits )
        {
            if ( hasAIUnits( faction._units ) == false )
                return false;
        }
        if ( _speed.initialize( _speedRange ) == false )
            return false; // 까닭은 남았다
        const bool bAIStylesSet = _matchSettings._rushAI.isSet() && _matchSettings._macroAI.isSet() && _matchSettings._opponentAI.isSet();
        if ( bAIStylesSet == false )
        {
            SW_LOG_ERROR_ID( "SkirmishGameMode.DirectorNeedsRushAIMacroAI", "[Skirmish] the game mode needs _matchSettings._rushAI, _macroAI and _opponentAI (every target, interval and radius) - the match cannot start" );
            return false;
        }
        TileMapData tileMap;
        if ( tileMap.load( AssetID{ _map._tileMapPath } ) == false )
        {
            SW_LOG_ERROR_ID( "SkirmishGameMode.MapMissing", "[Skirmish] the game mode needs a readable _map._tileMapPath (got '%#') - the match cannot start", _map._tileMapPath.c_str() );
            return false;
        }
        const optional<uint8> humanSeatMask = openPlayers();
        if ( humanSeatMask.has_value() == false )
            return false; // 까닭은 대전을 여는 파생이 남겼다
        if ( _match.initialize( *findCatalog(), _map, tileMap, *humanSeatMask, _matchSettings, getStartMinerals(), _pCommanderTree.get() ) == false )
            return false;
        if ( isAutoPlayOn() )
            _match.setHumanMask( 0, _pCommanderTree.get() ); // 2 인 대전도 여기서는 두 자리 모두다 — 열린 뒤에는 `applyAutoPlay` 가 바꾸지 않는다
        _stepEvents.clear();
        // 판의 정체는 앞 판과 겹치지 않아야 하는 식별자라 운영체제 난수다. 판 걸음은 읽지 않고, 재생은 키 상태에서 되돌려 받는다.
        do
        {
            _matchID = SecureRandom::nextUint64();
        } while ( _matchID == 0 );
        return true;
    }

    void SkirmishGameModeComponent::updateGame( GameSeconds frameTime )
    {
        _stepEvents.clear(); // pollEvents 는 뒤에 붙인다
        RTSGameModeComponent::updateGame( frameTime );
    }

    void SkirmishGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        stepMatch( frameTime );
        _match.pollEvents( _stepEvents );
        playUnitDiedSound();
        const RTSSimulation& world = _match.getWorld();
        if ( world.isMatchEnded() == false )
            return;
        const optional<int32> winningTeam = world.getWinningTeam();
        if ( winningTeam.has_value() == false )
        {
            finishMatch( MatchResult::Draw ); // 마지막 팀들이 같은 걸음에 함께 탈락했다. 2 인 대전도 두 프로세스가 같은 걸음에서 무승부로 끝낸다
            return;
        }
        // 결과는 이 화면의 플레이어 쪽에서 본다. 2 인 대전은 두 프로세스가 같은 걸음에서 서로 반대 결과로 끝낸다.
        const RTSPlayer* const pLocal = world.findPlayer( getLocalPlayer() );
        finishMatch( pLocal != nullptr && pLocal->_team == *winningTeam ? MatchResult::Win : MatchResult::Lose );
    }

    void SkirmishGameModeComponent::playUnitDiedSound()
    {
        // 유닛이 부서지면 누구 것이든 그 자리에서 소리를 낸다(구경하는 AI 대 AI 판에서도 들린다). 한 걸음에 여럿이어도 한 번이고, 동시 재생 상한은 이벤트 데이터가 정한다.
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        for ( const RTSEvent& event : _stepEvents )
        {
            if ( event._type != RTSEvent::Type::UnitDied )
                continue;
            getSoundQueue().queueEvent( _unitDiedSound, pManager->getWorldOrigin().toLocal( event._position ) );
            return;
        }
    }

    optional<uint8> SkirmishGameModeComponent::openPlayers()
    {
        return SkirmishMatch::kHumanPlayer0;
    }

    void SkirmishGameModeComponent::applyAutoPlay( bool bAutoPlay )
    {
        if ( _match.isReplaying() )
            return; // 리플레이는 적은 판의 자리 그대로 돈다
        // 이 화면의 자리만 바꾼다 — 상대가 나간 2 인 대전에서 남은 사람은 1 번일 수 있다.
        const uint8 localSeat = static_cast<uint8>( 1u << getLocalPlayer() );
        const uint8 mask      = _match.getHumanMask();
        _match.setHumanMask( static_cast<uint8>( bAutoPlay ? mask & ~localSeat : mask | localSeat ), _pCommanderTree.get() );
    }

    void SkirmishGameModeComponent::stepMatch( GameSeconds frameTime )
    {
        if ( _speed.isPaused() == false )
            _match.update( frameTime, _speed.getTimeScale() );
    }

    bool SkirmishGameModeComponent::startReplay()
    {
        if ( _match.canReplay() == false || isReplayAllowed() == false )
            return false;
        const uint8                 recordedMask = _match.getHumanMask();
        vector<SkirmishReplayEntry> entries      = _match.takeReplayLog();
        if ( resetAndStartGame() == false )
        {
            _match.restoreReplayLog( std::move( entries ) ); // 까닭은 남았다. 기록을 잃으면 다음 리플레이가 명령 없이 돈다
            return false;
        }
        _match.setHumanMask( recordedMask, _pCommanderTree.get() ); // 끝난 판 뒤에 자동 플레이를 바꿨어도 적은 판의 자리로 돈다
        _match.playReplay( std::move( entries ) );
        SW_LOG_INFO_ID( "SkirmishGameMode.ReplayStarted", "[Skirmish] replay started - %# commands", _match.countPendingReplay() );
        return true;
    }

    optional<uint32> SkirmishGameModeComponent::findReplaying() const
    {
        if ( _match.isOpen() == false )
            return nullopt;
        return _match.isReplaying() ? 1u : 0u;
    }

    optional<uint32> SkirmishGameModeComponent::findPendingReplayCount() const
    {
        if ( _match.isOpen() == false )
            return nullopt;
        return static_cast<uint32>( _match.countPendingReplay() );
    }

    // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): 가상 함수의 꼴이다. 재정의(`LockstepSkirmishGameModeComponent`)가 명령을 락스텝 큐로 옮긴다
    int32 SkirmishGameModeComponent::submitCommand( RTSCommand&& command )
    {
        return isMatchInProgress() ? _match.applyCommand( getLocalPlayer(), command ) : 0;
    }

    bool SkirmishGameModeComponent::submitTimeInput( GameSpeedCommand command )
    {
        return _speed.submitCommand( isStarted(), command );
    }
} // namespace sw
