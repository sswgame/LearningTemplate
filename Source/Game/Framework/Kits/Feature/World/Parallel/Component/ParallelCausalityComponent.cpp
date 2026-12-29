#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Parallel/Component/ParallelCausalityComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"

namespace sw
{
    /** @brief 인과는 남의 두 오브젝트를 읽고 써서 틱 대신 프레임에 한 번 여기서 돕니다. */
    class ParallelCausalitySystem final : public ComponentFrameSystem<ParallelCausalitySystem, ParallelCausalityComponent, &ParallelCausalityComponent::synchronize>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "ParallelCausalitySystem";
    };

    ParallelCausalityComponent::ParallelCausalityComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void ParallelCausalityComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        manager.acquireFrameSystem<ParallelCausalitySystem>();
    }

    void ParallelCausalityComponent::onUnregister( GameObjectManager& manager )
    {
        manager.releaseFrameSystem<ParallelCausalitySystem>();
        Component::onUnregister( manager );
    }

    void ParallelCausalityComponent::synchronize( GameObjectManager& manager )
    {
        GameObject* const pEcho = manager.resolveGameObject( _echo );
        if ( pEcho == nullptr )
            return;
        const GameObject* const pSource = manager.resolveGameObject( _source );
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
