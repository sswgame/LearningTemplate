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
        , _listEvent{}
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

    void FishingGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( isAutoPlayOn() )
            _match.setBot( kLocalPlayer );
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
        _listEvent.clear();
        _match.pollEvents( _listEvent );
        for ( const FishingEvent& event : _listEvent )
        {
            if ( event._player == kLocalPlayer )
                getSoundQueue().queueEvent( _arrEventSound[event._type] );
            SW_LOG_INFO_ID( "Fishing.Event", "[Fishing] 참가자 %#: %# (%# g)", event._player, EnumNameCache::getEnumName( event._type ), event._gram );
        }
    }

    void FishingGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kFishingGameModeStateFormat );
        if ( io.isOk() == false )
            return;
        // 열리지 않은 판은 카탈로그가 없어 읽기가 거절한다.
        const bool bCarried = io.valueInitialized( _match, [this]( FishingMatch& match )
        {
            const bool bDataBound = _pCatalog != nullptr && _pItemCatalog != nullptr;
            return bDataBound && match.initialize( *_pCatalog, *_pItemCatalog, getSeed() );
        } );
        if ( bCarried )
            io.end();
    }
} // namespace sw
