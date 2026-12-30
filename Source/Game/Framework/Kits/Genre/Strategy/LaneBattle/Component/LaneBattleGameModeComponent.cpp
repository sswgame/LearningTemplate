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
        constexpr StateFormatDesc kLaneBattleGameModeStateFormat{ "LANE" };
    } // namespace

    LaneBattleGameModeComponent::LaneBattleGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
    {
        constexpr uint32 kKitDefaultSeed = 7; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    LaneBattleGameModeComponent::~LaneBattleGameModeComponent() = default;

    void LaneBattleGameModeComponent::onEndPlay()
    {
        _session.close();
        MatchGameModeComponent::onEndPlay();
    }

    bool LaneBattleGameModeComponent::submitPlayerCommand( LaneCommand command )
    {
        if ( _session.isClient() )
            return isAcceptingInput() && _session.sendCommand( _match, command ); // 판에는 서버가 받아들인 뒤에 들어온다
        command._champion = getLocalPlayer();
        return isAcceptingInput() && _match.submit( command );
    }

    bool LaneBattleGameModeComponent::startGame()
    {
        if ( loadRequired( _dataPath.path(), _pCatalog ) == false )
            return false;
        if ( _match.initialize( *_pCatalog, getSeed() ) == false )
        {
            SW_LOG_ERROR_ID( "LaneBattle.BadDraft", "[LaneBattle] the draft rules or champion pool of '%#' cannot open a match", _dataPath.path() );
            return false;
        }
        _timer.reset();
        if ( applyPlayerBot() == false || _session.open( *_pCatalog ) == false )
            return false;
        // 클라이언트의 판은 서버의 기록만 받는다 — 시작하며 넣은 자동 플레이 명령을 버리고 다시 연다.
        return _session.isClient() == false || _match.initialize( *_pCatalog, _match.getSeed() );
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
        if ( _session.advanceClient( _match, frameTime.count() ) )
            return;
        _session.applyRequests( _match );
        // 자동 플레이는 판 도중에도 켜고 끈다. 꺼진 동안 밴픽 차례는 그 자리의 것이라 봇이 대신하지 않는다.
        (void)applyPlayerBot(); // 끝난 판만 거절하고 그때는 이 함수가 오지 않는다
        const int32 stepCount = _timer.consume( frameTime ).getCount();
        for ( int32 step = 0; step < stepCount; ++step )
        {
            _match.step();
        }
        _session.sendProgress( _match );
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
        io.header( kLaneBattleGameModeStateFormat );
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
            io.enumValue( command._type );
            io.value( command._champion );
            io.value( command._slot );
            io.value( command._value );
            io.value( command._point._x );
            io.value( command._point._y );
            io.value( command._id );
            io.value( command._step );
        } );
        if ( io.isOk() && io.isWriting() == false )
            io.validate( _pCatalog != nullptr && _match.replay( *_pCatalog, seed, listLog, stepCount ) );
        if ( io.isOk() )
            io.end();
    }
} // namespace sw
