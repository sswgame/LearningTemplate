#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/Component/AreaSurvivalGameModeComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kAreaSurvivalGameModeStateFormat{ "AREA" };
    } // namespace

    AreaSurvivalGameModeComponent::AreaSurvivalGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
    {
        constexpr uint32 kKitDefaultSeed = 11; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    AreaSurvivalGameModeComponent::~AreaSurvivalGameModeComponent() = default;

    void AreaSurvivalGameModeComponent::onEndPlay()
    {
        _session.close();
        MatchGameModeComponent::onEndPlay();
    }

    bool AreaSurvivalGameModeComponent::submitPlayerCommand( SurvivalCommand command )
    {
        if ( _session.isClient() )
            return isAcceptingInput() && _session.sendCommand( _match, command ); // 판에는 서버가 받아들인 뒤에 들어온다
        command._survivor = getLocalPlayer();
        return isAcceptingInput() && _match.submit( command );
    }

    bool AreaSurvivalGameModeComponent::startGame()
    {
        if ( loadRequired( _dataPath.path(), _pCatalog ) == false )
            return false;
        if ( loadRequired( _recipePath.path(), _pRecipes ) == false || loadRequired( _lootPath.path(), _pLoot ) == false )
            return false;
        if ( restartMatch() == false )
            return false;
        _timer.reset();
        if ( applyPlayerBot() == false || _session.open( *_pCatalog ) == false )
            return false;
        // 클라이언트의 판은 서버의 기록만 받는다 — 시작하며 넣은 자동 플레이 명령을 버리고 다시 연다.
        return _session.isClient() == false || restartMatch();
    }

    bool AreaSurvivalGameModeComponent::applyPlayerBot()
    {
        const bool bWanted = isAutoPlayOn( _bPlayerBot != 0 );
        if ( bWanted == _match.getSurvivors()[static_cast<size_t>( getLocalPlayer() )]._bBot )
            return true;
        SurvivalCommand command;
        command._survivor = getLocalPlayer();
        command._type     = SurvivalCommandType::SetBot;
        command._value    = bWanted ? 1 : 0;
        return _match.submit( command );
    }

    void AreaSurvivalGameModeComponent::advanceMatch( GameSeconds frameTime )
    {
        if ( _session.advanceClient( _match, frameTime.count() ) )
            return;
        _session.applyRequests( _match );
        (void)applyPlayerBot(); // 자동 플레이는 판 도중에도 켜고 끈다. 끝난 판만 거절하고 그때는 이 함수가 오지 않는다
        const int32 stepCount = _timer.consume( frameTime ).getCount();
        for ( int32 step = 0; step < stepCount; ++step )
        {
            _match.step();
        }
        _session.sendProgress( _match );
    }

    void AreaSurvivalGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const int32 before = _match.countRestricted();
        advanceMatch( frameTime );
        if ( _match.countRestricted() > before )
            SW_LOG_INFO_ID( "AreaSurvival.Restricted", "[AreaSurvival] %# areas are restricted", _match.countRestricted() );
        if ( _match.isEnded() == false )
            return;
        finishMatch( getPlayerRank() == 1 ? MatchResult::Win : MatchResult::Lose );
        SW_LOG_INFO_ID( "AreaSurvival.Ended", "[AreaSurvival] one team is left - player rank %#", getPlayerRank() );
    }

    void AreaSurvivalGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kAreaSurvivalGameModeStateFormat );
        if ( io.isOk() == false )
            return;
        // 판은 결정적이라 씨앗 · 걸음 수 · 명령 기록이 상태의 전부다. 읽을 때 다시 흘린다.
        uint32                  seed      = _match.getSeed();
        uint32                  stepCount = _match.getStepCount();
        vector<SurvivalCommand> listLog   = _match.getCommandLog();
        io.value( seed );
        io.value( stepCount );
        io.list( listLog, sizeof( uint32 ), [&io]( SurvivalCommand& command )
        {
            io.enumValue( command._type );
            io.value( command._survivor );
            io.value( command._value );
            io.value( command._point._x );
            io.value( command._point._y );
            io.value( command._id );
            io.value( command._step );
        } );
        if ( io.isOk() && io.isWriting() == false )
        {
            const bool bBound = _pCatalog != nullptr && _pRecipes != nullptr && _pLoot != nullptr;
            io.validate( bBound && _match.replay( *_pCatalog, *_pRecipes, *_pLoot, seed, listLog, stepCount ) );
        }
        if ( io.isOk() )
            io.end();
    }
} // namespace sw
