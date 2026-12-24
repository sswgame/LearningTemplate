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
        struct LaneBattleGameModeInternal
        {
            static constexpr FormatDesc kStateFormat{ "LANE", 1 };
        };
    } // namespace

    LaneBattleGameModeComponent::LaneBattleGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
    {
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
        const int32                    player  = getLocalPlayer();
        const LaneChampion&            self    = _match.getChampions()[static_cast<size_t>( player )];
        const hashed_string            pick    = _match.getDraft().findPick( self._team, self._team, player % pCatalog->getRules()._teamSize );
        const vector<LaneChampionDef>& listDef = pCatalog->getChampions().getAll();
        for ( int32 index = 0; index < static_cast<int32>( listDef.size() ); ++index )
        {
            if ( listDef[static_cast<size_t>( index )]._id == pick )
                return index;
        }
        return kNoLaneIndex;
    }

    int32 LaneBattleGameModeComponent::countPlayerCommands( LaneCommandKind kind ) const
    {
        int32 count = 0;
        for ( const LaneCommand& command : _match.getCommandLog() )
        {
            count += command._kind == kind && command._champion == getLocalPlayer() ? 1 : 0;
        }
        return count;
    }

    float32 LaneBattleGameModeComponent::findLastCastX() const
    {
        const vector<LaneCommand>& listCommand = _match.getCommandLog();
        for ( size_t index = listCommand.size(); index > 0; --index )
        {
            const LaneCommand& command = listCommand[index - 1];
            if ( command._kind == LaneCommandKind::Cast && command._champion == getLocalPlayer() )
                return command._point._x;
        }
        return -1.0f;
    }

    bool LaneBattleGameModeComponent::startGame()
    {
        if ( acquireRequired( _dataPath.path(), _pCatalog ) == false )
            return false;
        if ( _match.initialize( *_pCatalog, _seed ) == false )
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
        command._kind     = LaneCommandKind::SetBot;
        command._value    = bWanted ? 1 : 0;
        return _match.submit( command );
    }

    void LaneBattleGameModeComponent::advanceMatch( GameSeconds frameTime )
    {
        // 자동 플레이는 판 도중에도 켜고 끈다. 꺼진 동안 밴픽 차례는 그 자리의 것이라 봇이 대신하지 않는다.
        (void)applyPlayerBot(); // 끝난 판만 거절하고 그때는 이 함수가 오지 않는다
        const int32 stepCount = _timer.consume( frameTime );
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
        io.header( LaneBattleGameModeInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 판은 결정적이라 씨앗 · 걸음 수 · 명령 기록이 상태의 전부다. 읽을 때 다시 흘린다.
        uint32              seed      = _match.getSeed();
        uint32              stepCount = _match.getStepCount();
        vector<LaneCommand> listLog   = _match.getCommandLog();
        io.value( seed );
        io.value( stepCount );
        io.list( listLog, sizeof( uint32 ), [&io]( LaneCommand& command )
        {
            uint8 kind = static_cast<uint8>( command._kind );
            io.value( kind );
            io.value( command._champion );
            io.value( command._slot );
            io.value( command._value );
            io.value( command._point._x );
            io.value( command._point._y );
            io.value( command._id );
            io.value( command._step );
            io.check( kind <= static_cast<uint8>( LaneCommandKind::SetBot ) );
            command._kind = static_cast<LaneCommandKind>( kind );
        } );
        if ( io.isOk() && io.isWriting() == false )
            io.check( _pCatalog != nullptr && _match.replay( *_pCatalog, seed, listLog, stepCount ) );
        if ( io.isOk() )
            io.end();
    }
} // namespace sw
