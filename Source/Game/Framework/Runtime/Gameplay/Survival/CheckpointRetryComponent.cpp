#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/CheckpointRetryComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Gameplay/Zone/Reaction/TagPostProcessComponent.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<CheckpointRetryComponent> s_retryPointStateRegistration{ "CheckpointRetryComponent" };

        struct CheckpointRetryComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "RTRY" };

            static CheckpointRetryComponent* findOnActivator( const ActionContext& context )
            {
                GameObject* const pTarget = context._world.find<ActionTargetContextKey>();
                return pTarget != nullptr ? pTarget->getComponent<CheckpointRetryComponent>() : nullptr;
            }

            // 재시도 지점이 없는 몸(적 · 상자)이 볼륨에 들어오는 것은 흔한 일이라 경고하지 않는다.
            static ActionResult runCheckpoint( ActionContext& context, const EmptyParams& /*params*/ )
            {
                CheckpointRetryComponent* const pRetry = findOnActivator( context );
                if ( pRetry == nullptr )
                    return ActionResult::Failed;
                pRetry->setCheckpoint();
                return ActionResult::Succeeded;
            }

            static ActionResult runDie( ActionContext& context, const EmptyParams& /*params*/ )
            {
                CheckpointRetryComponent* const pRetry = findOnActivator( context );
                if ( pRetry == nullptr )
                    return ActionResult::Failed;
                pRetry->retry();
                return ActionResult::Succeeded;
            }
        };
    } // namespace

    SW_GAME_ACTION( SurvivalCheckpoint, "survival.checkpoint", EmptyParams, &CheckpointRetryComponentInternal::runCheckpoint );
    SW_GAME_ACTION( SurvivalDie, "survival.die", EmptyParams, &CheckpointRetryComponentInternal::runDie );

    CheckpointRetryComponent::CheckpointRetryComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false ); // 죽는 연출 중에만 켠다
    }

    void CheckpointRetryComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _bHasPoint == SW_FALSE )
            setCheckpoint();
        setCanEverTick( isDying() ); // 연출 중에 되살아났다
    }

    void CheckpointRetryComponent::setCheckpoint()
    {
        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        _point     = pScene->getWorldPosition();
        _bHasPoint = SW_TRUE;
    }

    void CheckpointRetryComponent::retry()
    {
        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr || isDying() )
            return;
        if ( TagPostProcessComponent* pScreen = getOwner().getComponent<TagPostProcessComponent>() )
            pScreen->pulse();
        _deathLeft = _deathDuration.toSecondsFloat32();
        if ( isDying() == false )
        {
            sendBack();
            return;
        }
        _caughtPoint = pScene->getWorldPosition();
        setCanEverTick( true );
    }

    void CheckpointRetryComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _frameTime = context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( CheckpointRetryComponent& self )
        { self.advanceDeath(); } );
    }

    void CheckpointRetryComponent::advanceDeath()
    {
        if ( isDying() == false )
            return;
        _deathLeft = MathUtil::max( 0.0f, _deathLeft - _frameTime );
        if ( isDying() )
        {
            // 잡힌 몸은 입력으로 빠져나가지 못한다.
            if ( SceneComponent* pScene = getOwner().getPrimarySceneComponent() )
                pScene->teleportTo( _caughtPoint, TeleportType::ResetPhysics );
            return;
        }
        sendBack();
        setCanEverTick( false );
    }

    void CheckpointRetryComponent::sendBack()
    {
        SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        pScene->teleportTo( _point, TeleportType::ResetPhysics ); // 잡힌 순간의 속도 · 보간을 잇지 않는다
        ++_retryCount;
    }

    void CheckpointRetryComponent::serializeState( StateIO& io )
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        float3 point = pManager->getWorldOrigin().toAbsolute( _point );
        io.header( CheckpointRetryComponentInternal::kStateFormat );
        io.value( point );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() )
            _point = pManager->getWorldOrigin().toLocal( point );
    }
} // namespace sw
