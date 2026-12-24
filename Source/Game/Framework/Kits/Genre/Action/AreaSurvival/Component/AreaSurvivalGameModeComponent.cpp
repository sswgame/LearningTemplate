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
        struct AreaSurvivalGameModeInternal
        {
            static constexpr FormatDesc kStateFormat{ "AREA", 1 };
        };
    } // namespace

    AreaSurvivalGameModeComponent::AreaSurvivalGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
    {
    }

    AreaSurvivalGameModeComponent::~AreaSurvivalGameModeComponent() = default;

    bool AreaSurvivalGameModeComponent::submitPlayerCommand( SurvivalCommand command )
    {
        command._survivor = kPlayer;
        return isAcceptingInput() && _match.submit( command );
    }

    bool AreaSurvivalGameModeComponent::startGame()
    {
        if ( acquireRequired( _dataPath.path(), _pCatalog ) == false )
            return false;
        if ( acquireRequired( _recipePath.path(), _pRecipes ) == false || acquireRequired( _lootPath.path(), _pLoot ) == false )
            return false;
        if ( _match.initialize( *_pCatalog, *_pRecipes, *_pLoot, _seed ) == false )
        {
            SW_LOG_ERROR_ID( "AreaSurvival.UnknownLoot", "[AreaSurvival] '%#' names a loot table that '%#' does not have", _dataPath.path(), _lootPath.path() );
            return false;
        }
        _timer.reset();
        SurvivalCommand bot;
        bot._kind  = SurvivalCommandKind::SetBot;
        bot._value = _bPlayerBot != 0 || isAutoPlayOn() ? 1 : 0;
        return _match.submit( bot );
    }

    void AreaSurvivalGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const int32 stepCount = _timer.consume( frameTime );
        const int32 before    = _match.countRestricted();
        for ( int32 step = 0; step < stepCount; ++step )
        {
            _match.step();
        }
        if ( _match.countRestricted() > before )
            SW_LOG_INFO_ID( "AreaSurvival.Restricted", "[AreaSurvival] %# areas are restricted", _match.countRestricted() );
        if ( _match.isEnded() == false )
            return;
        finishMatch( _match.getTeamRank( 0 ) == 1 ? MatchResult::Win : MatchResult::Lose );
        SW_LOG_INFO_ID( "AreaSurvival.Ended", "[AreaSurvival] one team is left - player rank %#", _match.getTeamRank( 0 ) );
    }

    void AreaSurvivalGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( AreaSurvivalGameModeInternal::kStateFormat );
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
            uint8 kind = static_cast<uint8>( command._kind );
            io.value( kind );
            io.value( command._survivor );
            io.value( command._value );
            io.value( command._point._x );
            io.value( command._point._y );
            io.value( command._id );
            io.value( command._step );
            io.check( kind <= static_cast<uint8>( SurvivalCommandKind::SetBot ) );
            command._kind = static_cast<SurvivalCommandKind>( kind );
        } );
        if ( io.isOk() && io.isWriting() == false )
        {
            const bool bBound = _pCatalog != nullptr && _pRecipes != nullptr && _pLoot != nullptr;
            io.check( bBound && _match.replay( *_pCatalog, *_pRecipes, *_pLoot, seed, listLog, stepCount ) );
        }
        if ( io.isOk() )
            io.end();
    }
} // namespace sw
