#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/SkirmishMatch.h"

#include "Core/Algorithm/NearestTracker.h"
#include "Core/Hash/Hash.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    SkirmishMatch::SkirmishMatch()
        : _world{}
        , _listPlayer{}
        , _listEvent{}
        , _listFrameEvent{}
        , _settings{}
        , _humanSeatMask{ 0 }
        , _humanMask{ 0 }
    {
    }

    bool SkirmishMatch::initialize( const RTSCatalog& catalog, const SkirmishMap& map, const TileMapData& tileMap, uint8 humanSeatMask, const SkirmishMatchRules& matchSettings,
                                    int32 startMinerals, const BehaviorTreeAsset* pCommanderTree )
    {
        if ( RTSSimulation::tryEmplace( _world, catalog, tileMap._width, tileMap._height ) == false )
            return false;
        if ( _world->makeEventPoller().claim( _eventToken ) == false )
            return false; // 이 매치의 표뿐이라 일어날 수 없다 — 둘째 소비자가 생기면 게이트가 어서션을 남긴다
        _settings = matchSettings;
        if ( validateMap( catalog, map, tileMap ) == false )
            return false;
        _listEvent.clear();
        _listFrameEvent.clear();
        _listTrigger = map._listTrigger;
        _listReplay.clear();
        _replayCursor  = 0;
        _stepIndex     = 0;
        _bReplaying    = SW_FALSE;
        _bLogComplete  = SW_TRUE;
        _firedTriggers = 0;
        _statusTimer.start( _settings._statusInterval ); // 첫 로그 · 첫 사냥도 한 간격 뒤다
        _huntTimer.start( _settings._huntInterval );
        _bReportedOver = SW_FALSE;

        const int32 cliffLayer = static_cast<int32>( *tileMap.findDataLayer( SkirmishMap::kCliffLayer ) ); // 있음은 validateMap 이 봤다
        for ( int32 y = 0; y < tileMap._height; ++y )
        {
            for ( int32 x = 0; x < tileMap._width; ++x )
            {
                int32 cliff = 0;
                if ( tileMap.tryGetCellData( cliffLayer, x, y, cliff ) && cliff != 0 )
                    getWorld().setTerrainBlocked( x, y, true );
            }
        }
        const optional<uint32> waterLayer = tileMap.findDataLayer( SkirmishMap::kWaterLayer ); // 물 층은 없어도 된다(뭍뿐인 지도)
        for ( int32 y = 0; waterLayer.has_value() && y < tileMap._height; ++y )
        {
            for ( int32 x = 0; x < tileMap._width; ++x )
            {
                int32 water = 0;
                if ( tileMap.tryGetCellData( static_cast<int32>( *waterLayer ), x, y, water ) && water != 0 )
                    getWorld().setWater( x, y );
            }
        }

        const RTSRules& settings = getWorld().getSettings();
        _listPlayer.clear();
        _listPlayer.resize( map._listPlayerStart.size() ); // 월드가 지갑의 주소를 쥔다 — 아래에서 크기가 바뀌지 않는다
        _humanSeatMask = static_cast<uint8>( humanSeatMask & ( ( 1u << _listPlayer.size() ) - 1u ) );
        _humanMask     = _humanSeatMask;
        for ( size_t index = 0; index < _listPlayer.size(); ++index )
        {
            Player& player = _listPlayer[index];
            player._start  = map._listPlayerStart[index];
            player._wallet.add( settings._listResource.front(), startMinerals );
            (void)getWorld().addPlayer( player._start._team, player._wallet, float3::fromHorizontal( player._start._position ), player._start._faction );
        }
        if ( placeUnits( map ) == false )
            return false;

        for ( int32 player = 0; player < getPlayerCount(); ++player )
        {
            sendWorkersToMinerals( player ); // AI 쪽 일꾼은 AI 가 다시 정한다
        }
        assignCommanders( pCommanderTree );
        SW_LOG_INFO_ID( "SkirmishMatch.MatchStart", "[Skirmish] match start - %# players, human mask %#", getPlayerCount(), static_cast<uint32>( _humanMask ) );
        return true;
    }

    void SkirmishMatch::assignCommanders( const BehaviorTreeAsset* pCommanderTree )
    {
        for ( int32 player = 0; player < getPlayerCount(); ++player )
        {
            Player& state = _listPlayer[static_cast<size_t>( player )];
            state._pAI.reset();
            if ( isHumanPlayer( player ) )
                continue;
            const RTSCommanderAIRules& style = hasHumanPlayer() ? _settings._opponentAI : state._start._aiRole == SkirmishAIRole::Rush ? _settings._rushAI
                                                                                                                                       : _settings._macroAI;
            SW_ASSERT( pCommanderTree != nullptr && "the game mode must read the commander behavior tree before starting a match with a computer opponent" );
            state._pAI = make_unique<RTSCommanderAI>();
            state._pAI->initialize( &getWorld(), player, style, _settings.findUnitsOf( state._start._faction ), pCommanderTree->getTree() );
        }
    }

    void SkirmishMatch::setHumanMask( uint8 humanMask, const BehaviorTreeAsset* pCommanderTree )
    {
        const uint8 mask = static_cast<uint8>( humanMask & _humanSeatMask );
        if ( mask == _humanMask )
            return;
        _humanMask = mask;
        assignCommanders( pCommanderTree );
        if ( _stepIndex > 0 )
            _bLogComplete = SW_FALSE;
        SW_LOG_INFO_ID( "SkirmishMatch.HumanMaskChanged", "[Skirmish] 사람이 모는 자리가 바뀌었다 - 사람 깃발 %#", static_cast<uint32>( _humanMask ) );
    }

    bool SkirmishMatch::validateMap( const RTSCatalog& catalog, const SkirmishMap& map, const TileMapData& tileMap ) const
    {
        bool bValid = true;
        if ( tileMap.findDataLayer( SkirmishMap::kCliffLayer ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "SkirmishMatch.MapLayerMissing", "[Skirmish] tile map '%#' has no data layer '%#' - the match cannot start", tileMap._name, SkirmishMap::kCliffLayer );
            bValid = false;
        }
        const int32 playerCount = static_cast<int32>( map._listPlayerStart.size() );
        if ( playerCount < kMinPlayerCount || playerCount > kMaxPlayerCount )
        {
            SW_LOG_ERROR_ID( "SkirmishMatch.MapPlayerCount", "[Skirmish] the map has %# player starts (%#..%#) - the match cannot start", playerCount, kMinPlayerCount, kMaxPlayerCount );
            bValid = false;
        }
        for ( const SkirmishPlayerStart& start : map._listPlayerStart )
        {
            const bool bInside = 0.0f <= start._position._x && start._position._x < static_cast<float32>( tileMap._width ) && 0.0f <= start._position._y && start._position._y < static_cast<float32>( tileMap._height );
            if ( bInside )
                continue;
            SW_LOG_ERROR_ID( "SkirmishMatch.MapStartOutside", "[Skirmish] a player start (%#, %#) is outside the %#x%# map - the match cannot start", start._position._x, start._position._y, tileMap._width,
                             tileMap._height );
            bValid = false;
        }
        if ( map._listPlacement.empty() )
        {
            SW_LOG_ERROR_ID( "SkirmishMatch.MapPlacementsMissing", "[Skirmish] the map places nothing - the match cannot start" );
            bValid = false;
        }
        if ( map._listTrigger.size() > static_cast<size_t>( kMaxTriggerCount ) )
        {
            SW_LOG_ERROR_ID( "SkirmishMatch.MapTooManyTriggers", "[Skirmish] the map has %# triggers (at most %#) - the match cannot start", map._listTrigger.size(), kMaxTriggerCount );
            bValid = false;
        }
        for ( const SkirmishTrigger& trigger : map._listTrigger )
        {
            const bool bCounts    = trigger._condition != SkirmishTriggerCondition::Elapsed;
            const bool bBadUnit   = bCounts && catalog.find( trigger._unitID ) == nullptr;
            const bool bBadPlayer = trigger._player < 0 || trigger._player >= playerCount;
            bool       bBadSpawn  = false;
            for ( const SkirmishUnitPlacement& spawn : trigger._listSpawn )
            {
                bBadSpawn |= catalog.find( spawn._unitID ) == nullptr || spawn._owner >= playerCount;
            }
            const bool bBadReference = bBadUnit || bBadSpawn;
            if ( bBadReference || bBadPlayer )
            {
                SW_LOG_ERROR_ID( "SkirmishMatch.MapTriggerInvalid", "[Skirmish] trigger '%#' names a unit or player the match does not have - the match cannot start", trigger._id.c_str() );
                bValid = false;
            }
        }
        // 놓는 유닛이 카탈로그에 없거나 주인이 없는 플레이어면 조용히 건너뛰지 않고 판을 열지 않는다.
        for ( const SkirmishUnitPlacement& placement : map._listPlacement )
        {
            if ( catalog.find( placement._unitID ) == nullptr )
            {
                SW_LOG_ERROR_ID( "SkirmishMatch.MapLayoutPlacesBut", "[Skirmish] the map places '%#' but the unit catalog has no such unit - the match cannot start", placement._unitID.c_str() );
                bValid = false;
            }
            const bool bOwnerInRange = 0 <= placement._owner && placement._owner < playerCount;
            if ( placement._owner != RTSSimulation::kNoOwner && bOwnerInRange == false )
            {
                SW_LOG_ERROR_ID( "SkirmishMatch.MapOwnerUnknown", "[Skirmish] the map places '%#' for player %# but has %# players - the match cannot start", placement._unitID.c_str(), placement._owner, playerCount );
                bValid = false;
            }
        }
        return bValid;
    }

    bool SkirmishMatch::placeUnits( const SkirmishMap& map )
    {
        bool bPlaced = true;
        for ( const SkirmishUnitPlacement& placement : map._listPlacement )
        {
            const float3 position{ static_cast<float32>( placement._cell._x ) + 0.5f, 0.0f, static_cast<float32>( placement._cell._y ) + 0.5f };
            if ( getWorld().spawnUnit( placement._unitID.key(), placement._owner, position ).isValid() )
                continue;
            SW_LOG_ERROR_ID( "SkirmishMatch.MapPlacementBlocked", "[Skirmish] the map cannot place '%#' at cell (%#, %#) - blocked or outside, the match cannot start", placement._unitID.c_str(),
                             placement._cell._x, placement._cell._y );
            bPlaced = false;
        }
        return bPlaced;
    }

    int32 SkirmishMatch::countFiredTriggers() const
    {
        int32 count = 0;
        for ( size_t index = 0; index < _listTrigger.size(); ++index )
        {
            count += ( _firedTriggers & ( 1ull << index ) ) != 0 ? 1 : 0;
        }
        return count;
    }

    void SkirmishMatch::updateTriggers()
    {
        if ( isHumanPlayer( 0 ) == false )
            return;
        for ( size_t index = 0; index < _listTrigger.size(); ++index )
        {
            const uint64 bit = 1ull << index;
            if ( ( _firedTriggers & bit ) != 0 || isTriggerMet( _listTrigger[index] ) == false )
                continue;
            _firedTriggers |= bit;
            fireTrigger( _listTrigger[index] );
        }
    }

    bool SkirmishMatch::isTriggerMet( const SkirmishTrigger& trigger ) const
    {
        if ( trigger._condition == SkirmishTriggerCondition::Elapsed )
            return getWorld().getElapsed().count() >= trigger._delay.toSecondsFloat32();
        const float3 center = float3::fromHorizontal( trigger._position );
        int32        count  = 0;
        getWorld().forEachUnit( [&trigger, &center, &count]( const RTSUnit& unit )
        {
            const bool bCounted = unit._owner == trigger._player && unit._pDef->_id == trigger._unitID.key() && unit.isConstructed();
            if ( bCounted == false )
                return;
            const bool bInArea = trigger._radius <= 0.0f || float3::getHorizontalDistance( unit._position, center ) <= trigger._radius;
            count += bInArea ? 1 : 0;
        } );
        return trigger._condition == SkirmishTriggerCondition::AtLeast ? count >= trigger._count : count <= trigger._count;
    }

    void SkirmishMatch::fireTrigger( const SkirmishTrigger& trigger )
    {
        SW_LOG_INFO_ID( "SkirmishMatch.Trigger", "[Skirmish] mission '%#': %#", trigger._id.c_str(), trigger._message.c_str() );
        for ( const SkirmishUnitPlacement& spawn : trigger._listSpawn )
        {
            const float3 position{ static_cast<float32>( spawn._cell._x ) + 0.5f, 0.0f, static_cast<float32>( spawn._cell._y ) + 0.5f };
            if ( getWorld().spawnUnit( spawn._unitID.key(), spawn._owner, position ).isValid() == false )
                SW_LOG_WARNING_ID( "SkirmishMatch.TriggerSpawnBlocked", "[Skirmish] mission '%#' cannot place '%#' at (%#, %#)", trigger._id.c_str(), spawn._unitID.c_str(), spawn._cell._x, spawn._cell._y );
        }
        if ( trigger._winningTeam != kNoTeam )
            getWorld().declareWinner( trigger._winningTeam );
    }

    void SkirmishMatch::sendWorkersToMinerals( int32 player )
    {
        const RTSSimulation::Player* const pPlayer = getWorld().findPlayer( player );
        vector<RTSUnitID>                  listWorker;
        getWorld().collectUnits( [player]( const RTSUnit& unit )
        { return unit._owner == player && unit._pDef->_bWorker != SW_FALSE; }, listWorker );
        const RTSUnitID mineralID = getWorld().findNearestResource( pPlayer->_startPosition, getWorld().getSettings()._listResource.front(), _settings._startMineralRadius ); // 일꾼마다 같은 물음이다
        if ( mineralID.isValid() == false )
            return;
        for ( const RTSUnitID workerID : listWorker )
        {
            (void)getWorld().issueGather( workerID, mineralID );
        }
    }

    void SkirmishMatch::serializeState( StateIO& io )
    {
        io.expect( _humanSeatMask );       // 판의 구성 — 같은 사람 자리로 `initialize` 한 판에만 읽는다(무엇을 바꾸기 전에 본다)
        uint8 savedHumanMask = _humanMask; // 컴퓨터가 몰던 자리에만 AI 바이트가 있다. 자동 플레이는 실행 설정이라 읽어도 지금 자리(`_humanMask`)를 바꾸지 않는다
        io.value( savedHumanMask );
        if ( io.validate( ( savedHumanMask & ~_humanSeatMask ) == 0 ) == false )
            return;
        io.reflected( *this );
        if ( io.validateFilled( _world ) == false )
            return; // 열린 판에만 쓰고 읽는다
        io.value( getWorld() );
        if ( io.isOk() == false )
            return;
        for ( Player& player : _listPlayer )
        {
            io.value( player._wallet );
        }
        for ( size_t index = 0; index < _listPlayer.size(); ++index )
        {
            if ( ( savedHumanMask & ( 1u << index ) ) != 0 )
                continue; // 사람이 몰던 자리다 — 지금 자동 플레이면 `initialize` 가 세운 컴퓨터가 처음부터 생각한다
            if ( _listPlayer[index]._pAI != nullptr )
            {
                io.value( *_listPlayer[index]._pAI );
                continue;
            }
            RTSCommanderAI unusedAI; // 컴퓨터가 몰던 자리를 지금은 사람이 몬다 — 바이트만 읽어 넘긴다
            io.value( unusedAI );
        }
        if ( io.isReading() )
        {
            _listEvent.clear();
            _listFrameEvent.clear();
            // 읽은 판은 앞부분의 명령이 없어 리플레이할 수 없다.
            _listReplay.clear();
            _bReplaying   = SW_FALSE;
            _bLogComplete = SW_FALSE;
        }
    }

    int32 SkirmishMatch::applyCommand( int32 player, const RTSCommand& command )
    {
        if ( isReplaying() )
            return 0;
        _listReplay.push_back( ReplayEntry{ _stepIndex, player, command } );
        return getWorld().applyCommand( player, command );
    }

    void SkirmishMatch::playReplay( vector<ReplayEntry>&& listEntry )
    {
        _listReplay   = std::move( listEntry );
        _replayCursor = 0;
        _bReplaying   = SW_TRUE;
    }

    void SkirmishMatch::restoreReplayLog( vector<ReplayEntry>&& listEntry )
    {
        _listReplay   = std::move( listEntry );
        _replayCursor = 0;
        _bReplaying   = SW_FALSE;
    }

    void SkirmishMatch::applyReplayEntries()
    {
        for ( ; _replayCursor < _listReplay.size() && _listReplay[_replayCursor]._step <= _stepIndex; ++_replayCursor )
        {
            const ReplayEntry& entry = _listReplay[_replayCursor];
            (void)getWorld().applyCommand( entry._player, entry._command ); // 받은 수는 쓰지 않는다
        }
    }

    void SkirmishMatch::update( GameSeconds frameTime, float32 timeScale )
    {
        // AI 와 사냥 · 상태 타이머는 월드의 걸음마다 돈다. 프레임 델타로 돌리면 배속 · 히치 · 프레임 길이에 따라 월드보다 앞서고(타이머는 체크섬 바이트에 들어 락스텝 두 프로세스가 갈라진다),
        // 프레임 끝에 한 번 돌리면 배속에서 한 프레임 안의 걸음이 판정 없이 지나간다.
        const int32 stepCount = getWorld().beginFrame( frameTime, timeScale );
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            if ( isReplaying() )
                applyReplayEntries();
            getWorld().stepOnce();
            ++_stepIndex;
            updateAfterWorldStep( getWorld().getStep() );
        }
    }

    void SkirmishMatch::updateAfterWorldStep( GameSeconds worldDelta )
    {
        for ( Player& player : _listPlayer )
        {
            if ( player._pAI != nullptr )
                player._pAI->update( worldDelta );
        }
        // `RTSSimulation::pollEvents` 는 뒤에 붙인다(바꿔 넣지 않는다) — 비우지 않으면 지난 알림을 AI 에 다시 넘긴다.
        _listFrameEvent.clear();
        getWorld().makeEventPoller().takeAll( _eventToken, _listFrameEvent );
        for ( const RTSEvent& event : _listFrameEvent )
        {
            for ( Player& player : _listPlayer )
            {
                if ( player._pAI != nullptr )
                    player._pAI->notify( event );
            }
            if ( event._type == RTSEvent::Type::PlayerDefeated )
                SW_LOG_INFO_ID( "SkirmishMatch.TPlayerLostEvery", "[Skirmish] t=%#s player %# lost every building and is defeated", static_cast<int32>( getWorld().getElapsed().count() ), *event._player );
        }
        _listEvent.insert( _listEvent.end(), _listFrameEvent.begin(), _listFrameEvent.end() );
        if ( isMatchEnded() == false )
            updateTriggers();

        if ( isMatchEnded() )
        {
            if ( _bReportedOver == SW_FALSE )
            {
                _bReportedOver                     = SW_TRUE;
                const optional<int32> winningTeam  = getWorld().getWinningTeam();
                const bool            bHumanResult = _humanMask == kHumanPlayer0; // 혼자 하는 판만 "승리 · 패배" 다(2 인 대전은 두 사람이다)
                logStatus();
                if ( winningTeam.has_value() == false )
                {
                    SW_LOG_INFO_ID( "SkirmishMatch.GameOverDraw", "[Skirmish] game over at t=%#s - draw, the last teams fell together", static_cast<int32>( getWorld().getElapsed().count() ) );
                }
                else
                {
                    const utf8* pResult = "";
                    if ( bHumanResult )
                        pResult = *winningTeam == _listPlayer.front()._start._team ? " (victory!)" : " (defeat)";
                    SW_LOG_INFO_ID( "SkirmishMatch.GameOverTeam", "[Skirmish] game over at t=%#s - team %# wins%#", static_cast<int32>( getWorld().getElapsed().count() ), *winningTeam, pResult );
                }
            }
            return;
        }
        if ( _huntTimer.updateRepeat( worldDelta, _settings._huntInterval, true ) )
        {
            for ( int32 player = 0; player < getPlayerCount(); ++player )
            {
                if ( _listPlayer[static_cast<size_t>( player )]._pAI == nullptr )
                    continue;
                for ( int32 enemy = 0; enemy < getPlayerCount(); ++enemy )
                {
                    if ( getWorld().isEnemy( player, enemy ) )
                        huntRemaining( player, enemy );
                }
            }
        }
        if ( _statusTimer.updateRepeat( worldDelta, _settings._statusInterval, true ) )
            logStatus();
    }

    void SkirmishMatch::pollEvents( vector<RTSEvent>& outListEvent )
    {
        outListEvent.insert( outListEvent.end(), _listEvent.begin(), _listEvent.end() );
        _listEvent.clear();
    }

    void SkirmishMatch::huntRemaining( int32 player, int32 enemy )
    {
        const RTSSimulation::Player* pEnemy = getWorld().findPlayer( enemy );
        if ( pEnemy == nullptr || pEnemy->_bDefeated != SW_FALSE )
            return;
        vector<RTSUnitID> listArrived;
        float3            groupPosition{};
        getWorld().forEachUnit( [&]( const RTSUnit& unit )
        {
            const bool bNotIdleArmyUnit = unit._owner != player || unit.isArmy() == false || unit.isIdle() == false || unit._attackTarget.isValid();
            if ( bNotIdleArmyUnit )
                return;
            if ( float3::getHorizontalDistance( unit._position, pEnemy->_startPosition ) > _settings._arrivedRadius )
                return;
            listArrived.push_back( unit._id );
            groupPosition = unit._position;
        } );
        if ( listArrived.empty() )
            return;
        NearestTracker<float3, NearestTie::First> nearest; // 같은 거리면 유닛 슬롯이 앞선 쪽
        getWorld().forEachUnit( [&]( const RTSUnit& unit )
        {
            const bool bNotGoal = unit.isBuilding() == false || unit._pDef->_bWall;
            if ( unit._owner != enemy || bNotGoal )
                return;
            nearest.offer( float3::getHorizontalDistance( unit._position, groupPosition ), unit._position );
        } );
        if ( nearest.getBest().has_value() )
            (void)getWorld().issueGroupMove( listArrived, *nearest.getBest(), true );
    }

    uint32 SkirmishMatch::computeChecksum() const
    {
        // 세이브 바이트를 해시한다 - 월드 · 지갑 · AI 진행 · 시계가 모두 들어 어긋난 칸을 빠뜨리지 않는다(칸을 골라 섞으면 새 칸을 잊는다).
        Archive archive;
        writeState( archive );
        Hasher builder;
        builder.add( archive.getData(), static_cast<size_t>( archive.getSize() ) );
        return static_cast<uint32>( builder.finish() ); // 잠금 걸음 체크섬 와이어(`LockstepSession::reportChecksum`)가 32 비트다
    }

    SkirmishMatch::PlayerSummary SkirmishMatch::makeSummary( int32 player ) const
    {
        PlayerSummary summary;
        getWorld().forEachUnit( [&]( const RTSUnit& unit )
        {
            if ( unit._owner != player )
                return;
            if ( unit._pDef->_bWorker != SW_FALSE )
                ++summary._workers;
            else if ( unit.isArmy() )
                ++summary._army;
            else if ( unit.isBuilding() )
                ++summary._buildings;
        } );
        const RTSSimulation::Player* pPlayer = getWorld().findPlayer( player );
        if ( pPlayer != nullptr )
        {
            summary._primaryBalance = static_cast<int32>( getWorld().getBalance( player, getWorld().getSettings()._listResource.front() ) );
            summary._supplyUsed     = pPlayer->_supplyUsed;
            summary._supplyCap      = pPlayer->_supplyCap;
        }
        return summary;
    }

    void SkirmishMatch::logStatus() const
    {
#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO ) // 요약은 유닛을 훑으므로 로그가 빠진 구성에서는 만들지 않는다
        for ( int32 player = 0; player < getPlayerCount(); ++player )
        {
            const PlayerSummary summary = makeSummary( player );
            SW_LOG_INFO_ID( "SkirmishMatch.PlayerStatus", "[Skirmish] t=%#s p%# workers %# army %# buildings %# minerals %# supply %#/%#", static_cast<int32>( getWorld().getElapsed().count() ), player, summary._workers,
                            summary._army, summary._buildings, summary._primaryBalance, summary._supplyUsed, summary._supplyCap );
        }
#endif
    }
} // namespace sw
