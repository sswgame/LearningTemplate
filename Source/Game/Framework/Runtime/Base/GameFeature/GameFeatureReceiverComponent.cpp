#include "pch.h"

#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureReceiverComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureComponentSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    GameFeatureReceiverComponent::GameFeatureReceiverComponent( GameObject& owner )
        : Component{ owner }
        , _addedList{}
        , _pComponents{ nullptr }
    {
    }

    void GameFeatureReceiverComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        GameFeatureComponentSubsystem* const pComponents = GameInstanceSubsystem::findSubsystem<GameFeatureComponentSubsystem>();
        if ( pComponents != nullptr )
            pComponents->addReceiver( *this );
    }

    void GameFeatureReceiverComponent::onUnregister( GameObjectManager& manager )
    {
        if ( _pComponents != nullptr )
            _pComponents->removeReceiver( *this );
        _pComponents = nullptr;
        _addedList.clear();
        Component::onUnregister( manager );
    }

    void GameFeatureReceiverComponent::addFeatureComponent( const GameFeatureComponentRule& rule )
    {
        GameObject&        owner    = getOwner();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr || owner.findComponentByTypeName( rule._componentType ) != nullptr )
            return;
        SW_ASSERT( pManager->isStructuralMutationFrozen() == false ); // 기능은 게임 프레임 앞에서 켜지고 시작은 틱 전이다 — 미뤄지면 무엇을 붙였는지 알 수 없다
        Component* pAdded = pManager->addComponentByName( &owner, rule._componentType );
        if ( pAdded == nullptr )
            return; // 까닭은 매니저가 알렸다
        pAdded->setTransient( true );
        if ( rule._pConfigure != nullptr )
            rule._pConfigure( *pAdded ); // 형식은 규칙이 정했다(`ScopedGameFeature::addComponent< T, Configure >`)
        AddedEntry& added = _addedList.emplace_back();
        added._ruleID     = rule._ruleID;
        added._component  = pAdded->getHandle();
    }

    void GameFeatureReceiverComponent::removeFeatureComponent( uint32 ruleID )
    {
        GameObject&        owner    = getOwner();
        GameObjectManager* pManager = findMutableManager();
        for ( const AddedEntry& added : _addedList )
        {
            Component* pComponent = added._ruleID == ruleID && pManager != nullptr ? pManager->resolveComponent( added._component ) : nullptr;
            if ( pComponent != nullptr )
                (void)owner.removeComponent( pComponent ); // 이 오브젝트의 것이다(핸들로 찾았다)
        }
        (void)VectorUtil::removeIf( _addedList, [ruleID]( const AddedEntry& added ) // 붙인 적이 없으면 뺄 것도 없다
        { return added._ruleID == ruleID; } );
    }
} // namespace sw
