#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/CollapseComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/TagProximityUtil.h"

namespace sw
{
    namespace
    {
        struct CollapseComponentInternal
        {
            /** @brief 속도 0 의 앞선 — 반경 안 모든 것이 뒤에 든다. */
            static constexpr float32 kWholeFront = 1.0e9f;

            static const hashed_string& getCatchKind()
            {
                static const hashed_string s_name( "Collapse" );
                return s_name;
            }
        };
    } // namespace

    CollapseComponent::CollapseComponent( GameObject& owner )
        : Component{ owner }
        , _bStarted{ SW_FALSE }
        , _bFinished{ SW_FALSE }
    {
    }

    bool CollapseComponent::collapse()
    {
        if ( _bStarted )
            return false;
        _bStarted = SW_TRUE;
        return true;
    }

    float32 CollapseComponent::computeFrontSpeed( float32 speed, const optional<float32>& nearestLead, float32 maxLead, float32 catchUpScale )
    {
        const bool bFarAhead = maxLead > 0.0f && nearestLead.has_value() && *nearestLead > maxLead;
        return bFarAhead ? speed * catchUpScale : speed;
    }

    void CollapseComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &CollapseComponent::queueStep );
        context.deferPostTickOnComponent( *this, []( CollapseComponent& self, GameObjectManager& manager )
        { self.advance( manager ); } );
    }

    void CollapseComponent::advance( GameObjectManager& manager )
    {
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            advanceStep( manager );
        }
    }

    bool CollapseComponent::pollLostSupports( GameObjectManager& manager )
    {
        if ( _minSupports <= 0 )
            return false;
        TagProximityUtil::collectWithin( manager, _supportTags, getOwner(), _radius, _foundList );
        int32 standing = 0;
        for ( const GameObject* const pSupport : _foundList )
        {
            const SceneComponent* const pScene = pSupport->getPrimarySceneComponent();
            if ( pScene != nullptr && pScene->isActiveInHierarchy() )
                ++standing;
        }
        return standing < _minSupports;
    }

    bool CollapseComponent::pollRunnerPassed( GameObjectManager& manager )
    {
        const SceneComponent* const pScene = getOwner().getPrimarySceneComponent();
        if ( _startDistance <= 0.0f || pScene == nullptr )
            return false;
        const float3 origin    = pScene->getWorldPosition();
        float3       direction = _direction;
        direction              = direction.normalized();
        TagProximityUtil::collectWithin( manager, _runnerTags, getOwner(), _radius, _foundList );
        for ( const GameObject* const pRunner : _foundList )
        {
            if ( ( pRunner->getPrimarySceneComponent()->getWorldPosition() - origin ).dot( direction ) >= _startDistance )
                return true;
        }
        return false;
    }

    void CollapseComponent::advanceStep( GameObjectManager& manager )
    {
        if ( _bStarted == SW_FALSE )
            _bStarted = pollLostSupports( manager ) || pollRunnerPassed( manager ) ? SW_TRUE : SW_FALSE;
        const bool                  bIdle  = _bStarted == SW_FALSE || _bFinished == SW_TRUE;
        const SceneComponent* const pScene = getOwner().getPrimarySceneComponent();
        if ( bIdle || pScene == nullptr )
            return;
        const float3 origin    = pScene->getWorldPosition();
        float3       direction = _direction;
        direction              = direction.normalized();

        TagProximityUtil::collectWithin( manager, _runnerTags, getOwner(), _radius, _foundList );
        optional<float32> nearestLead;
        for ( const GameObject* const pRunner : _foundList )
        {
            const float32 lead = ( pRunner->getPrimarySceneComponent()->getWorldPosition() - origin ).dot( direction ) - _front;
            if ( nearestLead.has_value() == false || lead < *nearestLead )
                nearestLead = lead;
        }
        if ( _speed > 0.0f )
            _front += computeFrontSpeed( _speed, nearestLead, _maxLead, _catchUpScale ) * kTickInterval.toSecondsFloat32();
        else
            _front = CollapseComponentInternal::kWholeFront;

        for ( const GameObject* const pRunner : _foundList )
        {
            const float32 along = ( pRunner->getPrimarySceneComponent()->getWorldPosition() - origin ).dot( direction );
            if ( along <= _front )
            {
                GimmickUtil::applyDamage( *pRunner, &getOwner(), CollapseComponentInternal::getCatchKind(), _catchDamage );
                ++_caughtCount;
                _bFinished = SW_TRUE;
            }
            else if ( _escapeDistance > 0.0f && along >= _escapeDistance )
            {
                ++_escapedCount;
                _bFinished = SW_TRUE;
            }
        }

        const bool bNoRunner = _foundList.empty();
        const bool bAllDown  = dropPieces( manager, origin, direction ) == 0;
        if ( bNoRunner && bAllDown )
            _bFinished = SW_TRUE;
    }

    uint32 CollapseComponent::dropPieces( GameObjectManager& manager, const float3& origin, const float3& direction )
    {
        TagProximityUtil::collectWithin( manager, _pieceTags, getOwner(), _radius, _foundList );
        uint32 standing = 0;
        for ( GameObject* const pPiece : _foundList )
        {
            RigidBodyComponent* const pBody = pPiece->getComponent<RigidBodyComponent>();
            if ( pBody == nullptr || pBody->getBodyType() != PhysicsBodyType::Kinematic )
                continue;
            if ( ( pPiece->getPrimarySceneComponent()->getWorldPosition() - origin ).dot( direction ) > _front )
            {
                ++standing;
                continue;
            }
            pBody->setBodyType( PhysicsBodyType::Dynamic );
            ++_fallenCount;
        }
        return standing;
    }
} // namespace sw
