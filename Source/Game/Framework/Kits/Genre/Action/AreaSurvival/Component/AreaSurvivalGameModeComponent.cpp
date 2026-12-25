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
        struct AreaSurvivalGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "AREA" };
        };
    } // namespace

    AreaSurvivalGameModeComponent::AreaSurvivalGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
    {
    }

    AreaSurvivalGameModeComponent::~AreaSurvivalGameModeComponent() = default;

    bool AreaSurvivalGameModeComponent::submitPlayerCommand( SurvivalCommand command )
    {
        command._survivor = getLocalPlayer();
        return isAcceptingInput() && _match.submit( command );
    }

    optional<float32> AreaSurvivalGameModeComponent::findWildHealth( const hashed_string& wildID ) const
    {
        for ( const SurvivalWildlife& wild : _match.getWildlife() )
        {
            if ( wild._pDef->_id == wildID )
                return optional<float32>{ wild._health };
        }
        return nullopt;
    }

    bool AreaSurvivalGameModeComponent::devGive( const hashed_string& itemID, int32 count )
    {
        return _match.giveItem( getLocalPlayer(), itemID, count );
    }

    bool AreaSurvivalGameModeComponent::devPlace( int32 survivor, float32 x, float32 y )
    {
        return _match.placeSurvivor( survivor, float2{ x, y } );
    }

    bool AreaSurvivalGameModeComponent::devHurt( int32 survivor, float32 damage )
    {
        return _match.hurtSurvivor( survivor, damage );
    }

    bool AreaSurvivalGameModeComponent::devSetBots( int32 enabled )
    {
        bool bAccepted = _match.getSurvivors().empty() == false;
        for ( int32 index = 0; index < static_cast<int32>( _match.getSurvivors().size() ); ++index )
        {
            if ( index == getLocalPlayer() )
                continue; // 플레이어 자리는 자동 플레이 설정이 정한다(`applyPlayerBot`)
            SurvivalCommand command;
            command._kind     = SurvivalCommandKind::SetBot;
            command._survivor = index;
            command._value    = enabled != 0 ? 1 : 0;
            bAccepted         = _match.submit( command ) && bAccepted;
        }
        return bAccepted;
    }

    bool AreaSurvivalGameModeComponent::startGame()
    {
        if ( acquireRequired( _dataPath.path(), _pCatalog ) == false )
            return false;
        if ( acquireRequired( _recipePath.path(), _pRecipes ) == false || acquireRequired( _lootPath.path(), _pLoot ) == false )
            return false;
        for ( const RecipeDef& recipe : _pRecipes->getAll() )
        {
            if ( recipe._listTagInput.empty() )
                continue;
            // 판의 가방은 수만 담아 태그 · 품질을 모른다. 넘기면 그 재료 없이 만들어진다
            SW_LOG_ERROR_ID( "AreaSurvival.TagInputUnsupported", "[AreaSurvival] '%#' 의 레시피 '%#' 은 태그 재료를 쓸 수 없습니다", _recipePath.path(), recipe._id.c_str() );
            return false;
        }
        if ( _match.initialize( *_pCatalog, *_pRecipes, *_pLoot, _seed ) == false )
        {
            SW_LOG_ERROR_ID( "AreaSurvival.UnknownLoot", "[AreaSurvival] '%#' names a loot table that '%#' does not have", _dataPath.path(), _lootPath.path() );
            return false;
        }
        _timer.reset();
        return applyPlayerBot();
    }

    bool AreaSurvivalGameModeComponent::applyPlayerBot()
    {
        const bool bWanted = isAutoPlayOn( _bPlayerBot != 0 );
        if ( bWanted == _match.getSurvivors()[static_cast<size_t>( getLocalPlayer() )]._bBot )
            return true;
        SurvivalCommand command;
        command._survivor = getLocalPlayer();
        command._kind     = SurvivalCommandKind::SetBot;
        command._value    = bWanted ? 1 : 0;
        return _match.submit( command );
    }

    void AreaSurvivalGameModeComponent::advanceMatch( GameSeconds frameTime )
    {
        (void)applyPlayerBot(); // 자동 플레이는 판 도중에도 켜고 끈다. 끝난 판만 거절하고 그때는 이 함수가 오지 않는다
        const int32 stepCount = _timer.consume( frameTime ).getCount();
        for ( int32 step = 0; step < stepCount; ++step )
        {
            _match.step();
        }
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
        io.header( AreaSurvivalGameModeComponentInternal::kStateFormat );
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
            io.enumValue( command._kind, SurvivalCommandKind::SetBot );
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
