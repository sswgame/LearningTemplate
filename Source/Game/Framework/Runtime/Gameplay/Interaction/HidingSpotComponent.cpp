#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/HidingSpotComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectComponent.h"

namespace sw
{
    namespace
    {
        struct HidingSpotComponentInternal
        {
            static TagID getHideActivityTag()
            {
                static constexpr HashedNameLiteral kName{ "Activity.Hide" };
                return TagRegistry::requireNative( kName );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    HidingSpotComponent::HidingSpotComponent( GameObject& owner )
        : Component{ owner }
        , _usedSubscription{}
    {
        setCanEverTick( false ); // 숨은 쪽이 있는 동안만 켠다
    }

    bool HidingSpotComponent::enter( GameObject& who )
    {
        SmartObjectComponent* pSmart = getOwner().getComponent<SmartObjectComponent>();
        if ( pSmart == nullptr )
            return false;
        TagContainer hide;
        hide.addTag( HidingSpotComponentInternal::getHideActivityTag() );
        if ( pSmart->claimFreeSlot( who, hide ).has_value() == false )
            return false;
        who.addTag( TargetFilter::getHiddenTag() );
        VectorUtil::addUnique( _listOccupant, who.getHandle() );
        setCanEverTick( true );
        return true;
    }

    bool HidingSpotComponent::exit( GameObject& who )
    {
        SmartObjectComponent*  pSmart = getOwner().getComponent<SmartObjectComponent>();
        const GameObjectHandle handle = who.getHandle();
        if ( VectorUtil::removeValue( _listOccupant, handle ) == 0 )
            return false;
        setCanEverTick( _listOccupant.empty() == false );
        if ( pSmart != nullptr )
            (void)pSmart->releaseSlot( who ); // 차지가 다른 길로 이미 풀렸을 수 있다 — 태그는 이 컴포넌트가 붙인 것이라 늘 뗀다
        who.removeTag( TargetFilter::getHiddenTag() );
        return true;
    }

    bool HidingSpotComponent::isHidden( const GameObject& object )
    {
        return object.getTags().hasTag( TargetFilter::getHiddenTag(), TagMatch::Exact );
    }

    void HidingSpotComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        setCanEverTick( _listOccupant.empty() == false );                                                      // 숨은 채 되살아났다
        _usedSubscription = InteractableComponent::listenCompleted<&HidingSpotComponent::handleUsed>( *this ); // 상호작용이 없는 곳은 코드(`enter` · `exit`)가 부른다
    }

    void HidingSpotComponent::onEndPlay()
    {
        GameObjectManager* const       pManager     = findMutableManager();
        const vector<GameObjectHandle> listOccupant = _listOccupant;
        for ( const GameObjectHandle& occupant : listOccupant )
        {
            GameObject* const pWho = pManager != nullptr ? pManager->resolveGameObject( occupant ) : nullptr;
            if ( pWho != nullptr )
                (void)exit( *pWho );
        }
        _listOccupant.clear();
        _usedSubscription.reset();
        Component::onEndPlay();
    }

    void HidingSpotComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const GameObjectManager& manager = context.getManager();
        const bool               bGone   = ContainerUtil::containsIf( _listOccupant, [this, &manager]( const GameObjectHandle& occupant )
                        {
            const GameObject* const pWho = manager.resolveGameObject( occupant );
            return pWho == nullptr || hasWalkedAway( *pWho );
        } );
        if ( bGone )
        {
            context.deferPostTickOnComponent( *this, []( HidingSpotComponent& component )
            { component.releaseGoneOccupants(); } );
        }
    }

    bool HidingSpotComponent::hasWalkedAway( const GameObject& who ) const
    {
        const InteractableComponent* const pInteractable = getOwner().getComponent<InteractableComponent>();
        const InteractionDef* const        pDef          = pInteractable != nullptr ? pInteractable->getDefinition() : nullptr;
        const SceneComponent* const        pSpot         = findOwnerScene();
        const SceneComponent* const        pRoot         = who.getPrimarySceneComponent();
        const bool                         bBothPlaced   = pSpot != nullptr && pRoot != nullptr;
        if ( pDef == nullptr || bBothPlaced == false )
            return false; // 거리를 정한 상호작용이 없는 곳은 코드가 내보낸다
        // 상호작용이 닿는 거리의 유지 배율 밖이면 걸어 나간 것이다. 배율은 숨은 쪽의 하는 쪽 컴포넌트가 정한 초점 유지 배율과 같다.
        const InteractorComponent* const pInteractor = who.getComponent<InteractorComponent>();
        const float32                    keepScale   = pInteractor != nullptr ? pInteractor->getKeepDistanceScale() : InteractorComponent::kDefaultKeepDistanceScale;
        return float3::getDistance( pSpot->getWorldPosition(), pRoot->getWorldPosition() ) > pDef->_maxDistance * keepScale;
    }

    void HidingSpotComponent::releaseGoneOccupants()
    {
        GameObjectManager* const       pManager     = findMutableManager();
        const vector<GameObjectHandle> listOccupant = _listOccupant;
        for ( const GameObjectHandle& occupant : listOccupant )
        {
            GameObject* const pWho = pManager != nullptr ? pManager->resolveGameObject( occupant ) : nullptr;
            if ( pWho == nullptr )
                VectorUtil::removeValue( _listOccupant, occupant );
            else if ( hasWalkedAway( *pWho ) )
                (void)exit( *pWho );
        }
        setCanEverTick( _listOccupant.empty() == false );
    }

    void HidingSpotComponent::handleUsed( const GameObject& user )
    {
        // 완료는 틱 뒤 게임 스레드에서 온다 — 사용한 쪽(남의 오브젝트)의 태그 · 자리를 바로 바꾼다.
        GameObjectManager* pManager = findMutableManager();
        GameObject*        pWho     = pManager != nullptr ? pManager->resolveGameObject( user.getHandle() ) : nullptr;
        if ( pWho != nullptr && exit( *pWho ) == false )
            (void)enter( *pWho ); // 자리가 없으면 들어가지 못할 뿐이다
    }
} // namespace sw
