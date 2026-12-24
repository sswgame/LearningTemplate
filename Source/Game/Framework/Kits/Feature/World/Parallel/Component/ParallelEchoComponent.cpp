#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Parallel/Component/ParallelEchoComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    ParallelEchoComponent::ParallelEchoComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void ParallelEchoComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 원인 · 결과는 남의 오브젝트라 틱이 읽고 쓸 수 없다.
        context.deferPostTickOnComponent( *this, []( ParallelEchoComponent& self )
        { self.synchronize(); } );
    }

    void ParallelEchoComponent::synchronize()
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pEcho    = pManager != nullptr ? pManager->resolveGameObject( _echo ) : nullptr;
        if ( pEcho == nullptr )
            return;
        const GameObject* const pSource = pManager->resolveGameObject( _source );
        const bool              bSource = pSource != nullptr && pSource->isPendingDestroy() == false && pSource->isActiveInHierarchy();
        if ( _activeRule != ParallelActiveRule::None )
        {
            const bool bEcho = _activeRule == ParallelActiveRule::Same ? bSource : bSource == false;
            if ( pEcho->isActiveSelf() != bEcho )
                pEcho->setActive( bEcho );
        }
        _bEchoActive = pEcho->isActiveSelf();
        if ( _bMirrorPosition == false || bSource == false )
            return;
        const SceneComponent* const pFrom = pSource->getPrimarySceneComponent();
        SceneComponent* const       pTo   = pEcho->getPrimarySceneComponent();
        if ( pFrom == nullptr || pTo == nullptr )
            return;
        if ( _bCaptured == false )
        {
            _offset    = pTo->getWorldPosition() - pFrom->getWorldPosition();
            _bCaptured = true;
        }
        // shortcut: 자리만 옮긴다. 굴러가는 것을 비추는 레벨이 생기면 회전도 옮긴다.
        const float3 target = pFrom->getWorldPosition() + _offset;
        // 같은 자리로 다시 옮기면 몸의 물리 상태가 프레임마다 처음으로 돌아간다.
        if ( ( target - pTo->getWorldPosition() ).getLengthSquared() > MathUtil::kEpsilon )
            pTo->teleportTo( target, TeleportType::ResetPhysics );
    }
} // namespace sw
