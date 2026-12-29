#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectibleComponent.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/UI/Interface/ISubtitleSink.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectionCodex.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    CollectibleComponent::CollectibleComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local ) // 픽업과 같이 닿은 월드가 적는다(통계는 그 플레이어의 기계에 있다)
    {
    }

    void CollectibleComponent::onBeginPlay()
    {
        TriggerComponent::onBeginPlay();
        const PlayerStatsSubsystem* const pSubsystem = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        if ( pSubsystem == nullptr || pSubsystem->isActive() == false )
            return;
        if ( CollectionCodex::isFound( pSubsystem->requireStats(), _statID ) )
            hideVisuals();
    }

    void CollectibleComponent::collectRegion( GameObjectManager& manager, const hashed_string& regionStatID, CollectionCodex& outTome )
    {
        outTome._listEntry.clear();
        for ( const CollectibleComponent* pCollectible : manager.getComponentRegistry().getAll<CollectibleComponent>() )
        {
            if ( pCollectible->_regionStatID == regionStatID )
                outTome._listEntry.push_back( CollectionCodex::Entry{ pCollectible->_statID, pCollectible->_displayName } );
        }
    }

    bool CollectibleComponent::onVolumeActivated( const GameObject& /*activator*/ )
    {
        PlayerStatsSubsystem* const pSubsystem = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        GameObjectManager* const    pManager   = findMutableManager();
        const bool                  bNoStats   = pSubsystem == nullptr || pSubsystem->isActive() == false;
        if ( bNoStats || pManager == nullptr )
            return false;
        CollectionCodex tome;
        collectRegion( *pManager, _regionStatID, tome );
        if ( tome.record( pSubsystem->requireStats(), _statID, _regionStatID ) == false )
            return false;
        (void)pSubsystem->save(); // 수집은 드물고 잃으면 안 된다
        hideVisuals();
        SW_LOG_INFO_ID( "Collectible.Found", "모험 도감에 적었습니다: %#", _displayName.c_str() );
        if ( ISubtitleSink* const pSubtitles = GameInstanceSubsystem::findSubsystem<ISubtitleSink>() )
            (void)pSubtitles->postSubtitle( CollectionCodex::getSpeakerKey(), _displayName, Duration::zero() );
        return true;
    }

    void CollectibleComponent::hideVisuals()
    {
        MeshComponent::setVisibleOnObject( getOwner(), false );
    }
} // namespace sw
