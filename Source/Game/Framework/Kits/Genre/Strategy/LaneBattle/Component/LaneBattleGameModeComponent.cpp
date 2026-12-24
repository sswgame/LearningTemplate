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
        command._champion = kPlayer;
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
        LaneCommand bot;
        bot._kind  = LaneCommandKind::SetBot;
        bot._value = _bPlayerBot != 0 || isAutoPlayOn() ? 1 : 0;
        return _match.submit( bot );
    }

    void LaneBattleGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const int32     stepCount = _timer.consume( frameTime );
        const LanePhase before    = _match.getPhase();
        for ( int32 step = 0; step < stepCount; ++step )
        {
            _match.step();
        }
        if ( before == LanePhase::Draft && _match.getPhase() != LanePhase::Draft )
            SW_LOG_INFO_ID( "LaneBattle.DraftFinished", "[LaneBattle] the draft is over - %# bans", getBanCount() );
        if ( _match.getPhase() != LanePhase::Ended )
            return;
        finishMatch( _match.getWinner() == 0 ? MatchResult::Win : MatchResult::Lose );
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
