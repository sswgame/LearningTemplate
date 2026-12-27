#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CodexBoardComponent.h"

#include "Engine/UI/Interface/ISubtitleSink.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectibleComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectionCodex.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    CodexBoardComponent::CodexBoardComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local )
    {
    }

    bool CodexBoardComponent::onVolumeActivated( const GameObject& /*activator*/ )
    {
        const PlayerStatsSubsystem* const pSubsystem = game::findSubsystem<PlayerStatsSubsystem>();
        GameObjectManager* const          pManager   = findMutableManager();
        const bool                        bNoStats   = pSubsystem == nullptr || pSubsystem->isActive() == false;
        if ( bNoStats || pManager == nullptr )
            return false;
        CollectionCodex tome;
        CollectibleComponent::collectRegion( *pManager, _regionStatID, tome );
        const PlayerStats& stats = pSubsystem->requireStats();
        _foundCount              = tome.countFound( stats );
        ++_shownCount;
        const string page = tome.composePage( stats, _regionName );
        SW_LOG_INFO_ID( "CollectionCodex.Shown", "모험 도감: %#", page.c_str() );
        if ( ISubtitleSink* const pSubtitles = game::findSubsystem<ISubtitleSink>() )
            (void)pSubtitles->postSubtitle( "모험 도감", page, Duration::zero() );
        return true;
    }
} // namespace sw
