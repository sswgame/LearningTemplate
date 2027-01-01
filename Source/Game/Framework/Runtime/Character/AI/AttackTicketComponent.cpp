#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/AttackTicketComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"

namespace sw
{
    void AttackTicketSeekerComponent::engage( const GameObjectHandle& target )
    {
        if ( target == _target )
            return;
        _target = target;
        _hold.clear();
        _waitTime = 0.0f;
    }

    AttackTicketComponent::AttackTicketComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( true );
    }

    void AttackTicketComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _stepTime = context.getDeltaTime().count();
        // 다른 오브젝트의 표를 고치므로 병렬 틱 밖에서 판정한다.
        context.deferPostTickOnComponent( *this, []( AttackTicketComponent& component, GameObjectManager& manager )
        { component.assignTickets( manager ); } );
    }

    float3 AttackTicketComponent::computeWaitPosition( const float3& from ) const
    {
        const SceneComponent* const pScene = findOwnerScene();
        if ( pScene == nullptr )
            return from;
        const float3 center    = pScene->getWorldPosition();
        const float3 forward   = OrientationUtil::computeForward( OrientationUtil::computeYawFromWorld( pScene->getWorldMatrix() ) );
        const float3 direction = ( from - center ).getHorizontal().normalizedOr( forward, MathUtil::kLooseEpsilon );
        return float3{ center._x + direction._x * _ringRadius, from._y, center._z + direction._z * _ringRadius };
    }

    void AttackTicketComponent::assignTickets( GameObjectManager& manager )
    {
        const SceneComponent* const pScene = findOwnerScene();
        if ( pScene == nullptr )
            return;
        const float3           center  = pScene->getWorldPosition();
        const float3           forward = OrientationUtil::computeForward( OrientationUtil::computeYawFromWorld( pScene->getWorldMatrix() ) );
        const GameObjectHandle self    = getOwner().getHandle();
        const float32          scale   = ContentRulesComponent::computeDifficultyScale( &manager, _listDifficultyScale );
        const int32            limit   = MathUtil::max( 1, MathUtil::roundToInt<int32>( static_cast<float32>( _limit ) * scale ) );
        const GameSeconds      step{ _stepTime };

        // 쥔 표: 시간을 흘리고, 끝났거나 상한(난이도를 낮췄다)을 넘으면 거둔다.
        int32 holderCount = 0;
        for ( AttackTicketSeekerComponent* const pSeeker : manager.getComponentRegistry().getAll<AttackTicketSeekerComponent>() )
        {
            if ( pSeeker->_target != self )
                continue;
            pSeeker->_bReleased = SW_FALSE;
            if ( pSeeker->isPendingDestroy() || TargetFilter::isSelectable( pSeeker->getOwner() ) == false )
            {
                pSeeker->engage( GameObjectHandle{} ); // 죽거나 숨거나 꺼진 몸
                continue;
            }
            if ( pSeeker->_hold.isActive() )
            {
                const bool bExpired = pSeeker->_hold.update( step );
                if ( bExpired == false && holderCount < limit )
                {
                    ++holderCount;
                    continue;
                }
                pSeeker->_hold.clear();
                pSeeker->_bReleased = SW_TRUE;
            }
            pSeeker->_waitTime += step.count();
        }

        // 빈 표: 방금 놓은 몸은 기다리는 몸이 없을 때만 다시 받는다. 그 안에서는 점수가 높은 몸이 먼저이고, 기다린 시간 점수가 쌓여 셋 이상도 차례가 돈다.
        for ( ; holderCount < limit; ++holderCount )
        {
            AttackTicketSeekerComponent* pBest     = nullptr;
            float32                      bestScore = 0.0f;
            for ( AttackTicketSeekerComponent* const pSeeker : manager.getComponentRegistry().getAll<AttackTicketSeekerComponent>() )
            {
                const SceneComponent* const pSeekerScene = pSeeker->findOwnerScene();
                const bool                  bWaiting     = pSeeker->_target == self && pSeeker->_hold.isActive() == false;
                if ( bWaiting == false || pSeekerScene == nullptr )
                    continue;
                const float3  offset    = ( pSeekerScene->getWorldPosition() - center ).getHorizontal();
                const float32 closeness = _ringRadius / ( _ringRadius + offset.getLength() );
                const float32 front     = ( forward.dot( offset.normalizedOr( forward, MathUtil::kLooseEpsilon ) ) + 1.0f ) / 2.0f;
                const float32 score     = _closenessWeight * closeness + _frontWeight * front + _waitWeight * pSeeker->_waitTime;
                const bool    bFirst    = pBest == nullptr || ( pBest->_bReleased == SW_TRUE && pSeeker->_bReleased == SW_FALSE );
                const bool    bHigher   = pBest != nullptr && pBest->_bReleased == pSeeker->_bReleased && score > bestScore;
                if ( bFirst || bHigher )
                {
                    pBest     = pSeeker;
                    bestScore = score;
                }
            }
            if ( pBest == nullptr )
                break;
            pBest->_hold.start( _holdTime );
            pBest->_waitTime = 0.0f;
        }
        _holderCount = holderCount;
    }
} // namespace sw
