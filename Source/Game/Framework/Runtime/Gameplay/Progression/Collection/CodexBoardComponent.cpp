#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CodexBoardComponent.h"

#include "Engine/Text/Localization/LocalizedText.h"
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
        const PlayerStatsSubsystem* const pSubsystem = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        GameObjectManager* const          pManager   = findMutableManager();
        const bool                        bNoStats   = pSubsystem == nullptr || pSubsystem->isActive() == false;
        if ( bNoStats || pManager == nullptr )
            return false;
        CollectionCodex tome;
        CollectibleComponent::collectRegion( *pManager, _regionStatID, tome );
        const PlayerStats& stats = pSubsystem->requireStats();
        _foundCount              = tome.countFound( stats );
        ++_shownCount;
        // 쪽 글은 풀지 않은 현지화 메시지다 — 자막은 그릴 때 풀고, 로그는 지금 문화권으로 풀어 찍는다.
        const string page = tome.composePage( stats, _regionName );
        SW_LOG_INFO_ID( "CollectionCodex.Shown", "모험 도감: %#", LocalizedText::resolveNow( page ).c_str() );
        if ( ISubtitleSink* const pSubtitles = GameInstanceSubsystem::findSubsystem<ISubtitleSink>() )
            (void)pSubtitles->postSubtitle( CollectionCodex::getSpeakerKey(), page, Duration::zero() );
        return true;
    }
} // namespace sw
