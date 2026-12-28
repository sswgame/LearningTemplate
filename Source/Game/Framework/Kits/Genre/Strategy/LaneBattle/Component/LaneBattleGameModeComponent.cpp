#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/Component/LaneBattleGameModeComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct LaneBattleGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "LANE" };
        };
    } // namespace

    LaneBattleGameModeComponent::LaneBattleGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
    {
        constexpr uint32 kKitDefaultSeed = 7; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    LaneBattleGameModeComponent::~LaneBattleGameModeComponent() = default;

    bool LaneBattleGameModeComponent::submitPlayerCommand( LaneCommand command )
    {
        command._champion = getLocalPlayer();
        return isAcceptingInput() && _match.submit( command );
    }

    int32 LaneBattleGameModeComponent::countLivingUnits() const
    {
        int32 count = 0;
        for ( const LaneUnit& unit : _match.getUnits() )
        {
            count += unit.isAlive() ? 1 : 0;
        }
        return count;
    }

    int32 LaneBattleGameModeComponent::countKills() const
    {
        int32 count = 0;
        for ( const LaneChampion& champion : _match.getChampions() )
        {
            count += champion._kills;
        }
        return count;
    }

    int32 LaneBattleGameModeComponent::findPlayerPickIndex() const
    {
        const LaneBattleCatalog* const pCatalog = _match.getCatalog();
        if ( pCatalog == nullptr || _match.getChampions().empty() )
            return kNoLaneIndex;
        const int32                    player = getLocalPlayer();
        const LaneChampion&            self   = _match.getChampions()[static_cast<size_t>( player )];
        const hashed_string            pick   = _match.getDraft().findPick( self._team, self._team, player % pCatalog->getRules()._teamSize );
        const vector<LaneChampionDef>& defs   = pCatalog->getChampions().getAll();
        for ( int32 index = 0; index < static_cast<int32>( defs.size() ); ++index )
        {
            if ( defs[static_cast<size_t>( index )]._id == pick )
                return index;
        }
        return kNoLaneIndex;
    }

    int32 LaneBattleGameModeComponent::countPlayerCommands( LaneCommandType type ) const
    {
        int32 count = 0;
        for ( const LaneCommand& command : _match.getCommandLog() )
        {
            count += command._type == type && command._champion == getLocalPlayer() ? 1 : 0;
        }
        return count;
    }

    float32 LaneBattleGameModeComponent::findLastCastX() const
    {
        const vector<LaneCommand>& commands = _match.getCommandLog();
        for ( size_t index = commands.size(); index > 0; --index )
        {
            const LaneCommand& command = commands[index - 1];
            if ( command._type == LaneCommandType::Cast && command._champion == getLocalPlayer() )
                return command._point._x;
        }
        return -1.0f;
    }

    const LaneChampion* LaneBattleGameModeComponent::findPlayerChampion() const
    {
        return _match.getChampions().empty() ? nullptr : &_match.getChampions()[static_cast<size_t>( getLocalPlayer() )];
    }

    const LaneUnit* LaneBattleGameModeComponent::findPlayerUnit() const
    {
        const LaneChampion* const pPlayer = findPlayerChampion();
        return pPlayer == nullptr || pPlayer->_unit == kNoLaneIndex ? nullptr : &_match.getUnits()[static_cast<size_t>( pPlayer->_unit )];
    }

    optional<float32> LaneBattleGameModeComponent::findPlayerZ() const
    {
        const LaneUnit* const pUnit = findPlayerUnit();
        return pUnit != nullptr ? optional<float32>{ pUnit->_position._y } : nullopt;
    }

    optional<float32> LaneBattleGameModeComponent::findPlayerRespawn() const
    {
        const LaneUnit* const pUnit = findPlayerUnit();
        if ( pUnit == nullptr )
            return nullopt;
        return pUnit->isAlive() ? 0.0f : findPlayerChampion()->_respawn;
    }

    optional<float32> LaneBattleGameModeComponent::findPlayerGold() const
    {
        const LaneChampion* const pPlayer = findPlayerChampion();
        return pPlayer != nullptr ? optional<float32>{ pPlayer->_gold } : nullopt;
    }

    optional<int32> LaneBattleGameModeComponent::findPlayerAssists() const
    {
        const LaneChampion* const pPlayer = findPlayerChampion();
        return pPlayer != nullptr ? optional<int32>{ pPlayer->_assists } : nullopt;
    }

    optional<int32> LaneBattleGameModeComponent::findPlayerLastHits() const
    {
        const LaneChampion* const pPlayer = findPlayerChampion();
        return pPlayer != nullptr ? optional<int32>{ pPlayer->_lastHits } : nullopt;
    }

    optional<int32> LaneBattleGameModeComponent::findItemPrice( const hashed_string& item ) const
    {
        if ( findPlayerChampion() == nullptr )
            return nullopt;
        return _match.computePrice( getLocalPlayer(), item );
    }

    int32 LaneBattleGameModeComponent::countSeenEnemies() const
    {
        const LaneUnit* const pPlayer = findPlayerUnit();
        if ( pPlayer == nullptr )
            return 0;
        int32 count = 0;
        for ( const LaneChampion& champion : _match.getChampions() )
        {
            const bool bEnemy = champion._team != pPlayer->_team && _match.getUnits()[static_cast<size_t>( champion._unit )].isAlive();
            count += bEnemy && _match.isVisible( pPlayer->_team, champion._unit ) ? 1 : 0;
        }
        return count;
    }

    optional<int32> LaneBattleGameModeComponent::findUnitTarget( int32 unit ) const
    {
        if ( unit < 0 || unit >= static_cast<int32>( _match.getUnits().size() ) )
            return nullopt;
        return _match.getUnits()[static_cast<size_t>( unit )]._target;
    }

    bool LaneBattleGameModeComponent::buyItem( const hashed_string& item )
    {
        LaneCommand command;
        command._type = LaneCommandType::Buy;
        command._id   = item;
        return submitPlayerCommand( command );
    }

    bool LaneBattleGameModeComponent::castAt( int32 slot, float32 x, float32 z )
    {
        LaneCommand command;
        command._type  = LaneCommandType::Cast;
        command._slot  = slot;
        command._point = float2{ x, z };
        return submitPlayerCommand( command );
    }

    bool LaneBattleGameModeComponent::startGame()
    {
        if ( acquireRequired( _dataPath.path(), _pCatalog ) == false )
            return false;
        if ( _match.initialize( *_pCatalog, getSeed() ) == false )
        {
            SW_LOG_ERROR_ID( "LaneBattle.BadDraft", "[LaneBattle] the draft rules or champion pool of '%#' cannot open a match", _dataPath.path() );
            return false;
        }
        _timer.reset();
        return applyPlayerBot();
    }

    bool LaneBattleGameModeComponent::applyPlayerBot()
    {
        const bool bWanted = isAutoPlayOn( _bPlayerBot != 0 );
        const bool bBot    = _match.getChampions()[static_cast<size_t>( getLocalPlayer() )]._bBot;
        if ( bWanted == bBot )
            return true;
        LaneCommand command;
        command._champion = getLocalPlayer();
        command._type     = LaneCommandType::SetBot;
        command._value    = bWanted ? 1 : 0;
        return _match.submit( command );
    }

    void LaneBattleGameModeComponent::advanceMatch( GameSeconds frameTime )
    {
        // 자동 플레이는 판 도중에도 켜고 끈다. 꺼진 동안 밴픽 차례는 그 자리의 것이라 봇이 대신하지 않는다.
        (void)applyPlayerBot(); // 끝난 판만 거절하고 그때는 이 함수가 오지 않는다
        const int32 stepCount = _timer.consume( frameTime ).getCount();
        for ( int32 step = 0; step < stepCount; ++step )
        {
            _match.step();
        }
    }

    void LaneBattleGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const LanePhase before = _match.getPhase();
        advanceMatch( frameTime );
        if ( before == LanePhase::Draft && _match.getPhase() != LanePhase::Draft )
            SW_LOG_INFO_ID( "LaneBattle.DraftFinished", "[LaneBattle] the draft is over - %# bans", getBanCount() );
        if ( _match.getPhase() != LanePhase::Ended )
            return;
        const int32 localTeam = _match.getChampions()[static_cast<size_t>( getLocalPlayer() )]._team;
        finishMatch( _match.getWinner() == localTeam ? MatchResult::Win : MatchResult::Lose );
        SW_LOG_INFO_ID( "LaneBattle.Ended", "[LaneBattle] a nexus fell - winner team %#", _match.getWinner() );
    }

    void LaneBattleGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( LaneBattleGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 판은 결정적이라 씨앗 · 걸음 수 · 명령 기록이 상태의 전부다. 읽을 때 다시 흘린다.
        uint32              seed      = _match.getSeed();
        uint32              stepCount = _match.getStepCount();
        vector<LaneCommand> logs      = _match.getCommandLog();
        io.value( seed );
        io.value( stepCount );
        io.list( logs, sizeof( uint32 ), [&io]( LaneCommand& command )
        {
            io.enumValue( command._type, static_cast<LaneCommandType>( static_cast<uint8>( LaneCommandType::Count ) - 1 ) );
            io.value( command._champion );
            io.value( command._slot );
            io.value( command._value );
            io.value( command._point._x );
            io.value( command._point._y );
            io.value( command._id );
            io.value( command._step );
        } );
        if ( io.isOk() && io.isWriting() == false )
            io.validate( _pCatalog != nullptr && _match.replay( *_pCatalog, seed, logs, stepCount ) );
        if ( io.isOk() )
            io.end();
    }
} // namespace sw
