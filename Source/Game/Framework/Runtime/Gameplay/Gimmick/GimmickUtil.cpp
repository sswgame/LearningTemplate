#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Destruction/FractureAsset.h"
#include "Engine/World/Destruction/FractureBaseComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"
#include "Engine/World/Physics/Lattice/LatticeDeformComponent.h"
#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Interface/IAbilityCueSink.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickCueEvent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"

namespace sw
{
    void GimmickUtil::setBodyActive( GameObject& object, bool bActive, const Component* pKeep )
    {
        const GameObjectManager* pManager = object.getManager(); // 틱에서도 부른다 — 켜고 끄기는 명령 버퍼로 틱 뒤에 한다
        if ( pManager == nullptr )
            return;
        // 몸은 씬 컴포넌트(콜라이더, 메시, 스프라이트, 라이트)이다. 논리 컴포넌트(트리거, 회로, 이 장치)는 켜 둔 채로 시간을 센다.
        const GameObjectHandle handle = object.getHandle();
        const uint64           keepID = pKeep != nullptr ? pKeep->getComponentID() : 0;
        pManager->executeOrDeferPostTickOnScene( [handle, keepID, bActive]( GameObjectManager& sceneManager )
        {
            GameObject* pObject = sceneManager.resolveGameObject( handle );
            if ( pObject == nullptr )
                return;
            for ( Component* pComp : pObject->getComponents() )
            {
                const bool bToggleSceneComponent = pComp != nullptr && pComp->isSceneComponent() && pComp->getComponentID() != keepID;
                if ( bToggleSceneComponent )
                    pComp->setActive( bActive );
            }
        } );
    }

    optional<float3> GimmickUtil::findBodyVelocity( const GameObject& object )
    {
        if ( const RigidBodyComponent* const pBody = object.getComponent<RigidBodyComponent>() )
            return pBody->getLinearVelocity();
        if ( const CharacterControllerComponent* const pCharacter = object.getComponent<CharacterControllerComponent>() )
            return pCharacter->getVelocity();
        return nullopt;
    }

    void GimmickUtil::launchBody( GameObject& object, const float3& velocity )
    {
        if ( RigidBodyComponent* const pBody = object.getComponent<RigidBodyComponent>() )
            pBody->setLinearVelocity( velocity );
        else if ( CharacterControllerComponent* const pCharacter = object.getComponent<CharacterControllerComponent>() )
            pCharacter->launch( velocity );
    }

    void GimmickUtil::setInteractableEnabled( GameObject& object, bool bEnabled )
    {
        const GameObjectManager* pManager = object.getManager(); // 틱에서도 부른다 — 명령 버퍼로 틱 뒤에 한다
        if ( pManager == nullptr )
            return;
        const GameObjectHandle handle = object.getHandle();
        pManager->executeOrDeferPostTickOnScene( [handle, bEnabled]( GameObjectManager& sceneManager )
        {
            GameObject*            pObject       = sceneManager.resolveGameObject( handle );
            InteractableComponent* pInteractable = pObject != nullptr ? pObject->getComponent<InteractableComponent>() : nullptr;
            if ( pInteractable != nullptr )
                pInteractable->setEnabled( bEnabled );
        } );
    }

    bool GimmickUtil::giveItem( const GameObject& giver, const GameObject& target, const hashed_string& item, int32 count )
    {
        if ( item.empty() || count <= 0 )
            return false;
        IItemCollector* const pReceiver = IItemCollector::findForTarget( target );
        if ( pReceiver != nullptr && pReceiver->receiveItem( item, count ) == ItemGrantResult::Granted )
            return true;
        const utf8* pWhy = pReceiver == nullptr ? "no bag on it or its controller" : "its bag is full"; // 가방 없음은 받는 쪽(가방 컴포넌트)이 없는 것이다
        SW_LOG_WARNING_ID( "GimmickUtil.ItemNotGranted", "'%#' could not give %# x '%#' to '%#' (%#) - the item stays", giver.getName().c_str(), count, item.c_str(), target.getName().c_str(), pWhy );
        return false;
    }

    optional<float32> GimmickUtil::findNearestTaggedDistance( const GameObjectManager& manager, const TagContainer& tags, const float3& origin, uint64 excludeObjectID, bool bPlanar,
                                                              vector<GameObject*>& inoutListTagged )
    {
        optional<float32> nearest;
        // 태그를 가진 것만 태그 색인에서 받는다(씬을 훑지 않는다).
        manager.getTagIndex().findObjectsWithTags( tags, inoutListTagged );
        for ( const GameObject* pObject : inoutListTagged )
        {
            const SceneComponent* pOther         = pObject->getPrimarySceneComponent();
            const bool            bSkipCandidate = pOther == nullptr || pObject->getObjectID() == excludeObjectID || pObject->isActiveInHierarchy() == false;
            if ( bSkipCandidate )
                continue; // 꺼진 것(주운 열쇠 · 풀에 돌아간 것)은 앞에 서 있지 않다
            float3 offset = pOther->getWorldPosition() - origin;
            if ( bPlanar )
                offset._z = 0.0f;
            const float32 distance = offset.getLength();
            nearest                = nearest.has_value() ? MathUtil::min( *nearest, distance ) : distance;
        }
        return nearest;
    }

    void GimmickUtil::sendCue( const GameObject& source, const hashed_string& cue, const float3& position, float32 magnitude, GameObjectHandle target )
    {
        GimmickCueEvent event;
        event._source    = source.getHandle();
        event._target    = target;
        event._cue       = cue;
        event._position  = position;
        event._magnitude = magnitude;
        GameEventUtil::send( event );
        const GameObjectManager* pManager = source.getManager(); // 폭발 · 파괴 단계는 틱에서 부른다 — 서비스 조회와 스폰은 틱 뒤 게임 스레드에서 한다
        if ( pManager == nullptr || cue.empty() )
            return;
        pManager->executeOrDeferPostTickOnScene( [cue, position, owner = source.getHandle()]( GameObjectManager& sceneManager )
        {
            // 연출은 클라이언트 전용 창구가 낸다 — 전용 서버는 창구가 없어 이벤트만 낸다(`AbilitySystemComponent::playCueDef` 와 같은 길).
            IAbilityCueSink* const pCueSink = GameInstanceSubsystem::findSubsystem<IAbilityCueSink>();
            const AbilityCatalog*  pCatalog = pCueSink != nullptr ? GameInstanceSubsystem::findSubsystem<const AbilityCatalog>() : nullptr;
            if ( pCatalog == nullptr )
                return;
            // 큐 이름은 데이터가 적은 태그다 — 선언되지 않았으면 오류 로그를 남기고 연출 없이 끝난다(이벤트는 위에서 이미 냈다).
            const expected<TagID> cueTag  = TagRegistry::resolve( cue.view(), "gimmick cue" );
            const AbilityCueDef*  pCueDef = cueTag.has_value() ? pCatalog->findCue( *cueTag ) : nullptr;
            if ( pCueDef != nullptr )
                pCueSink->presentCue( sceneManager, *pCueDef, AbilityCueTarget{ owner, position, ActiveEffectHandle{} } );
        } );
    }

    void GimmickUtil::applyDamage( const GameObject& target, const GameObject* pSource, const hashed_string& type, float32 amount )
    {
        if ( amount <= 0.0f )
            return;
        const GameObjectManager* pManager = target.getManager(); // 틱에서도 부른다 — 피해는 명령 버퍼로 틱 뒤에 넣는다
        if ( pManager == nullptr )                               // 씬 밖 — 맞음 구독(`onRegister`)이 없으니 트리거만 받는다
        {
            GimmickTriggerComponent* pTrigger = target.getComponent<GimmickTriggerComponent>();
            if ( pTrigger != nullptr )
                pTrigger->applyDamage( amount );
            return;
        }
        const GameObjectHandle targetHandle = target.getHandle();
        const GameObjectHandle sourceHandle = pSource != nullptr ? pSource->getHandle() : GameObjectHandle{};
        pManager->executeOrDeferPostTickOnScene( [targetHandle, sourceHandle, type, amount]( GameObjectManager& sceneManager )
        {
            GameObject* pTarget = sceneManager.resolveGameObject( targetHandle );
            if ( pTarget == nullptr )
                return;
            GimmickTriggerComponent* pTrigger = pTarget->getComponent<GimmickTriggerComponent>();
            if ( pTrigger != nullptr )
                pTrigger->applyDamage( amount );
            // 체력은 무기 · 근접과 같은 맞음 길로 깎는다(언리얼 ApplyDamage → TakeDamage) — 받는 체력 원천(`AbilitySystemComponent::receiveHit`)이 피해를 정한다.
            // 받는 쪽이 없으면(체력도 트리거도 없는 소품) 조용히 지나간다: 범위 · 점유자 피해는 대상을 영역이 고르고, 무기 광선이 벽을 맞힌 것과 같다.
            HitInfo hit;
            hit._pInstigator = sceneManager.resolveGameObject( sourceHandle );
            hit._type        = type;
            hit._damage      = amount;
            CharacterHitResult::deliverHit( *pTarget, hit );
            // 맞은 쪽에 격자 변형이 있으면 때린 쪽에서 눌린다(그림만)
            LatticeDeformComponent* pLattice = pTarget->getComponent<LatticeDeformComponent>();
            const SceneComponent*   pSource  = hit._pInstigator != nullptr ? hit._pInstigator->getPrimarySceneComponent() : nullptr;
            if ( pLattice != nullptr && pSource != nullptr )
                pLattice->applyHit( pSource->getWorldPosition() );
        } );
    }

    void GimmickUtil::publishBlast( GameObjectManager& manager, const float3& center, float32 radius, float32 windSpeed )
    {
        // 폭풍은 힘장 하나다 — 이펙트 · 천 · 바디 · 캐릭터가 같은 충격을 읽는다(언리얼 `RadialForceComponent`). 속도 0 이면 게시하지 않는다.
        manager.getSubsystem<ForceFieldSubsystem>().addRadialImpulse( center, radius, windSpeed );
        SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeBlast( center, radius ) );
    }

    void GimmickUtil::breakAtCenter( FractureBaseComponent& fracture, const float3& center, float32 strain, float32 impulse )
    {
        const FractureAsset* pAsset = fracture.findAsset();
        const float32        radius = pAsset != nullptr ? float3::getDistance( pAsset->_boundsMin, pAsset->_boundsMax ) : 2.0f;
        fracture.applyRadialDamageAtWorld( center, radius, strain, impulse );
    }
} // namespace sw
