#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Fishing/Component/FishingGameModeComponent.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Sports/Fishing/FishingCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <utility>

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kFishingGameModeStateFormat{ "FSGM" };
    } // namespace

    FishingGameModeComponent::FishingGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pItemCatalog{}
        , _match{}
    {
    }

    FishingGameModeComponent::~FishingGameModeComponent() = default;

    bool FishingGameModeComponent::startGame()
    {
        const bool   bDataLoaded = followBoundCatalog( _pCatalog ) && loadRequired( _itemDataPath, _pItemCatalog );
        FishingMatch match;
        if ( bDataLoaded == false || match.initialize( *_pCatalog, *_pItemCatalog, getSeed() ) == false )
            return false;
        _match = std::move( match );
        _match.start();
        return true;
    }

    bool FishingGameModeComponent::submitPlayerInput( bool bHeld )
    {
        if ( isAcceptingInput() == false )
            return false;
        _match.setInput( kLocalPlayer, bHeld );
        return true;
    }

    void FishingGameModeComponent::applyAutoPlay( bool bAutoPlay )
    {
        // 끄면 사람이 다음 입력(`setInput`)을 낼 때 버튼이 돌아온다.
        if ( bAutoPlay )
            _match.setBot( kLocalPlayer );
    }

    void FishingGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        for ( int32 rival = kLocalPlayer + 1; rival < _match.getMatch().getTeamCount(); ++rival )
        {
            if ( isBotHeld() )
                _match.setInput( rival, false ); // 세워 둔 봇(`gamemode.holdbots`)은 버튼에서 손을 뗀다
            else
                _match.setBot( rival );
        }
        _match.update( frameTime );
        reportEvents();
        if ( _match.isOver() )
            finishMatch( computeTeamResult( _match.getMatch().getWinningTeam(), kLocalPlayer ) );
    }

    void FishingGameModeComponent::reportEvents()
    {
        for ( const FishingEvent& event : _match.takeEvents() )
        {
            if ( event._player == kLocalPlayer )
                getSoundQueue().queueEvent( _arrEventSound[event._type] );
            SW_LOG_INFO_ID( "Fishing.Event", "[Fishing] 참가자 %#: %# (%# g)", event._player, EnumNameCache::getEnumName( event._type ), event._gram );
        }
    }

    void FishingGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kFishingGameModeStateFormat );
        // 열리지 않은 판은 카탈로그가 없어 읽을 곳이 없다.
        if ( io.validate( isStarted() ) == false )
            return;
        if ( io.valueInitialized( _match, [this]( FishingMatch& match )
        { return match.initialize( *_pCatalog, *_pItemCatalog, getSeed() ); } ) == false )
            return;
        io.end();
    }
} // namespace sw
