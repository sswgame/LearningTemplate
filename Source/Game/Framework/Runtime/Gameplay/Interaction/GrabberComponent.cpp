#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/GrabberComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Registry/TagIndex.h"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/Physics/Component/RigidBody2DComponent.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    bool RigidBodyGrabPhysics::attach( GameObject& holder, GameObject& target, const float3& localOffset )
    {
        SceneComponent* pHolderScene  = holder.getPrimarySceneComponent();
        SceneComponent* pTargetScene  = target.getPrimarySceneComponent();
        const bool      bCannotAttach = pHolderScene == nullptr || pTargetScene == nullptr || pTargetScene->attachToComponent( pHolderScene, AttachRule::KeepWorld ) == false;
        if ( bCannotAttach )
            return false;
        pTargetScene->setLocalPosition( localOffset );
        // 강체는 손을 따르는 키네마틱으로 둔다. 동적으로 남겨 두면 중력과 접촉이 계층 구조와 충돌한다.
        RigidBodyComponent* pBody3D = target.getComponent<RigidBodyComponent>();
        if ( pBody3D != nullptr )
            pBody3D->setBodyType( PhysicsBodyType::Kinematic );
        RigidBody2DComponent* pBody2D = target.getComponent<RigidBody2DComponent>();
        if ( pBody2D != nullptr )
            pBody2D->setBodyType( PhysicsBodyType::Kinematic );
        return true;
    }

    void RigidBodyGrabPhysics::release( GameObject& /*holder*/, GameObject& target, const float3& velocity, PhysicsBodyType bodyType )
    {
        SceneComponent* pTargetScene = target.getPrimarySceneComponent();
        if ( pTargetScene != nullptr )
            pTargetScene->detachFromComponent( AttachRule::KeepWorld );
        // 강체가 없으면 속도를 받을 곳이 없어 놓은 자리에 남는다. 던지려면 대상에 강체를 둔다.
        RigidBodyComponent*   pBody3D = target.getComponent<RigidBodyComponent>();
        RigidBody2DComponent* pBody2D = target.getComponent<RigidBody2DComponent>();
        if ( pBody3D != nullptr )
        {
            pBody3D->setBodyType( bodyType );
            if ( bodyType == PhysicsBodyType::Dynamic )
            {
                pBody3D->setLinearVelocity( velocity );
                pBody3D->wake();
            }
        }
        if ( pBody2D != nullptr )
        {
            pBody2D->setBodyType( bodyType );
            if ( bodyType == PhysicsBodyType::Dynamic )
            {
                pBody2D->setLinearVelocity( float2{ velocity._x, velocity._y } );
                pBody2D->wake();
            }
        }
    }

    GrabberComponent::GrabberComponent()
        : _fallback{}
        , _grabIndex{}
        , _listTagged{}
        , _unloadSubscription{}
        , _heldUnloadSubscription{}
    {
    }

    void GrabberComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _grabIndex                  = PawnComponent::findOwnerButton( *this, _grabButton );
        GameObjectManager* pManager = findMutableManager();
        setHeld( _held ); // 복원 · 핫 리로드가 든 쥠은 쥐는 사건 없이 오므로 색인에 심는다
        if ( GameObject* const pHeld = pManager != nullptr ? pManager->resolveGameObject( _held ) : nullptr )
            watchHeld( *pHeld );                                                                // 쥔 채 되살아났다
        if ( _grabButton.empty() == false && findSiblingComponent<PawnComponent>() == nullptr ) // 폰에 없는 버튼 이름은 `findOwnerButton` 이 알린다
        {
            SW_LOG_ERROR_ID( "GrabberComponent.GrabButtonNotOnPawn", "Grabber on '%#' listens to button '%#' but its object has no pawn - the button does nothing", getOwnerName().c_str(),
                             _grabButton.c_str() );
        }
    }

    void GrabberComponent::onEndPlay()
    {
        (void)dropHeld(); // 든 것이 없으면 할 일이 없다
        Component::onEndPlay();
    }

    void GrabberComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _held.isValid() && findHeld() == nullptr )
        {
            // 쥔 것이 지워졌다 — 놓을 것이 없으니 칸과 색인 항목만 비운다(다음 쥠까지 죽은 핸들이 색인에 남지 않게 한다).
            // 역색인(`OccupantIndex`)은 씬이 함께 쓰므로 틱 뒤 게임 스레드에서 고친다.
            context.deferPostTickOnComponent( *this, []( GrabberComponent& component )
            {
                if ( component._held.isValid() == false || component.findHeld() != nullptr )
                    return;
                component.setHeld( GameObjectHandle{} );
                component._heldUnloadSubscription.reset();
            } );
        }
        if ( _grabIndex.has_value() == false )
            return;
        const PawnComponent* pPawn    = findSiblingComponent<PawnComponent>();
        const bool           bNoPress = pPawn == nullptr || pPawn->wasButtonTriggered( _grabIndex ) == false;
        if ( bNoPress )
            return;
        context.deferPostTickOnComponent( *this, []( GrabberComponent& component )
        { (void)component.toggleGrab(); } ); // 집을 것이 없으면 아무 일도 없다
    }

    GameObject* GrabberComponent::findNearestGrabbable()
    {
        GameObject*              pOwner   = getOwner();
        const GameObjectManager* pManager = findManager();
        const SceneComponent*    pSelf    = findOwnerScene();
        if ( pManager == nullptr || pSelf == nullptr )
            return nullptr;
        // 후보는 태그 색인에서만 모은다(씬을 훑지 않는다 — 포탑 · 상호작용 고르기와 같다).
        pManager->getTagIndex().findObjectsWithTags( _grabbableTags, _listTagged );
        GameObject* pNearest     = nullptr;
        float32     bestDistance = _reach;
        for ( GameObject* pObject : _listTagged )
        {
            const SceneComponent* pOther = pObject != pOwner && pObject->isActiveInHierarchy() ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pOther == nullptr || findHolderOf( *pObject ) != nullptr )
                continue;
            const float32 distance = float3::getDistance( pSelf->getWorldPosition(), pOther->getWorldPosition() );
            if ( distance <= bestDistance )
            {
                bestDistance = distance;
                pNearest     = pObject;
            }
        }
        return pNearest;
    }

    bool GrabberComponent::toggleGrab()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || pManager->getSubsystem<SceneNetLinkSubsystem>().hasAuthority() == false )
            return false; // 접속한 클라이언트의 버튼은 의도로 서버의 폰에 닿는다 — 집고 놓는 것은 서버가 정한다
        if ( isHolding() )
        {
            const SceneComponent* pSelf   = findOwnerScene();
            const float3          forward = pSelf != nullptr ? float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pSelf->getWorldMatrix() ).normalize() : float3{};
            return throwHeld( forward * _throwSpeed );
        }
        GameObject* pTarget = findNearestGrabbable();
        return pTarget != nullptr && grab( *pTarget );
    }

    IGrabPhysics& GrabberComponent::getBackend()
    {
        IGrabPhysics* pService = game::findSubsystem<IGrabPhysics>();
        if ( pService == nullptr )
            return _fallback;
        return *pService;
    }

    const GameObject* GrabberComponent::findHeld() const
    {
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pHeld    = pManager != nullptr && _held.isValid() ? pManager->resolveGameObject( _held ) : nullptr;
        return pHeld != nullptr && pHeld->isPendingDestroy() == false ? pHeld : nullptr;
    }

    string GrabberComponent::describeHeld() const
    {
        const GameObject* const pHeld = findHeld();
        return pHeld != nullptr ? string( pHeld->getName().c_str() ) : string( "none" );
    }

    bool GrabberComponent::grab( GameObject& target )
    {
        GameObject* pOwner      = getOwner();
        const bool  bCannotGrab = pOwner == nullptr || &target == pOwner || isHolding() || findHolderOf( target ) != nullptr; // 남의 손에서 빼앗으면 두 쪽이 같은 것을 쥔 줄 안다
        if ( bCannotGrab )
            return false;
        // 붙이기가 키네마틱으로 바꾸기 전에 적는다. 놓으면 이 종류로 돌아간다 — 저작된 키네마틱을 놓는다고 동적으로 바꾸지 않는다.
        const RigidBodyComponent*   pBody3D  = target.getComponent<RigidBodyComponent>();
        const RigidBody2DComponent* pBody2D  = target.getComponent<RigidBody2DComponent>();
        const PhysicsBodyType       bodyType = pBody3D != nullptr ? pBody3D->getBodyType() : ( pBody2D != nullptr ? pBody2D->getBodyType() : PhysicsBodyType::Dynamic );
        if ( getBackend().attach( *pOwner, target, _holdOffset ) == false )
            return false;
        _heldBodyType = bodyType;
        setHeld( target.getHandle() );
        watchHeld( target );
        return true;
    }

    void GrabberComponent::watchHeld( GameObject& held )
    {
        held.setKeptWhenParentDestroyed( true ); // 손에 붙어도 집은 쪽의 일부가 아니다
        _heldUnloadSubscription = held.getOrCreateEvents()._unloading.add( [this]( const GameObjectUnloadInfo& info )
        { handleUnloading( info ); } );
    }

    void GrabberComponent::handleUnloading( const GameObjectUnloadInfo& info )
    {
        const GameObject* const pHeld = findHeld();
        // 한쪽만 내려가면 지금 놓는다 — 떠 둔 상태가 "쥐고 있다" 로 남으면 다시 오를 때 그 사이 다른 곳에 있는 것을 쥔 줄 안다.
        if ( pHeld != nullptr && info.isPairSplit( pHeld->getObjectID(), getOwner()->getObjectID() ) )
            (void)dropHeld();
    }

    void GrabberComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _indexSource = getOwner()->getHandle();
        (void)OccupantIndex::acquire( manager );
        _unloadSubscription = GameObjectEvents::listen<&GrabberComponent::handleUnloading>( *this, &GameObjectEvents::_unloading );
    }

    void GrabberComponent::onUnregister( GameObjectManager& manager )
    {
        OccupantIndex* pIndex = OccupantIndex::find( manager );
        if ( pIndex != nullptr && _held.isValid() )
            pIndex->remove( OccupantRelation::Hold, _held, _indexSource );
        OccupantIndex::release( manager );
        Component::onUnregister( manager );
    }

    void GrabberComponent::setHeld( GameObjectHandle held )
    {
        const GameObjectManager* pManager = findManager();
        OccupantIndex*           pIndex   = pManager != nullptr ? OccupantIndex::find( *pManager ) : nullptr;
        if ( pIndex != nullptr && _held.isValid() )
            pIndex->remove( OccupantRelation::Hold, _held, _indexSource );
        _held = held;
        if ( pIndex != nullptr && _held.isValid() )
            pIndex->add( OccupantRelation::Hold, _held, _indexSource );
    }

    const GrabberComponent* GrabberComponent::findHolderOf( const GameObject& object )
    {
        const GameObjectManager* pManager = object.getManager();
        if ( pManager == nullptr )
            return nullptr;
        // 쥔 것 쪽 역색인에서 집는 쪽 오브젝트만 받는다 — 집는 쪽 수만큼 칸을 견주지 않는다.
        const OccupantIndex*            pIndex      = OccupantIndex::find( *pManager );
        const vector<GameObjectHandle>* pListHolder = pIndex != nullptr ? pIndex->findSources( OccupantRelation::Hold, object.getHandle() ) : nullptr;
        if ( pListHolder == nullptr )
            return nullptr;
        const GrabberComponent* pFound = nullptr;
        for ( const GameObjectHandle& holder : *pListHolder )
        {
            const GameObject* pHolder = pManager->resolveGameObject( holder );
            if ( pHolder == nullptr )
                continue;
            pHolder->forEachComponentOfType<GrabberComponent>(
                [&pFound, &object]( const GrabberComponent* pGrabber )
            {
                if ( pFound == nullptr && pGrabber->_held == object.getHandle() )
                    pFound = pGrabber;
            } );
            if ( pFound != nullptr )
                return pFound;
        }
        return nullptr;
    }

    bool GrabberComponent::throwHeld( const float3& velocity )
    {
        GameObject* const pOwner = getOwner();
        GameObject* const pHeld  = isHolding() ? pOwner->getMutableManager()->resolveGameObject( _held ) : nullptr;
        setHeld( GameObjectHandle{} );
        _heldUnloadSubscription.reset();
        if ( pHeld == nullptr )
            return false;
        pHeld->setKeptWhenParentDestroyed( false );
        getBackend().release( *pOwner, *pHeld, velocity, _heldBodyType );
        return true;
    }
} // namespace sw
