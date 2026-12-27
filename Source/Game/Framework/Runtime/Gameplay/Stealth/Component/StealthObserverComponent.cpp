#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthObserverComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/HidingSpotComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthCorpseComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthDisguiseComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<StealthObserverComponent> s_stealthObserverStateRegistration{ "StealthObserverComponent" };

        struct StealthObserverComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "STOB" };
            static constexpr float32         kArrivalDistance  = 0.2f;     ///< 이 안이면 순찰 · 수색 지점에 닿았다
            static constexpr float32         kGoldenAngle      = 2.39996f; ///< 수색 지점을 마지막 자리 둘레에 고르게 흩는 각(라디안)
            static constexpr int32           kSearchPointCount = 6;
            static constexpr float3          kCautionColor{ 1.0f, 0.8f, 0.1f }; ///< 의심 · 수색 외곽선
            static constexpr float3          kAlertColor{ 1.0f, 0.15f, 0.1f };  ///< 발각 외곽선

            static void face( SceneComponent& scene, const float3& target )
            {
                const float3 position = scene.getWorldPosition();
                const float3 toTarget{ target._x - position._x, 0.0f, target._z - position._z };
                if ( toTarget.getLength() > MathUtil::kLooseEpsilon )
                    scene.setLocalRotation( float3{ 0.0f, MathUtil::atan2( toTarget._x, toTarget._z ), 0.0f } );
            }

            static bool isDown( const GameObject& object ) { return object.getTags().hasTag( TargetFilter::getDeadTag(), TagMatch::Exact ); }
        };
    } // namespace

    StealthObserverComponent::StealthObserverComponent( GameObject& owner )
        : Component{ owner }
        , _perception{}
    {
    }

    void StealthObserverComponent::serializeState( StateIO& io )
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        const WorldOrigin& origin       = pManager->getWorldOrigin();
        AwarenessState     awareness    = _awareness;
        float3             homePosition = origin.toAbsolute( _homePosition );
        awareness._lastKnownPosition    = origin.toAbsolute( awareness._lastKnownPosition );
        io.header( StealthObserverComponentInternal::kStateFormat );
        io.reflected( awareness );
        io.value( homePosition );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() == false )
            return;
        awareness._lastKnownPosition = origin.toLocal( awareness._lastKnownPosition );
        _awareness                   = awareness;
        _homePosition                = origin.toLocal( homePosition );
    }

    void StealthObserverComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription = InteractableComponent::registerCompleted<&StealthObserverComponent::handleUsed>( *this ); // 상호작용이 없으면 빈 구독이다
    }

    void StealthObserverComponent::onEndPlay()
    {
        _usedSubscription.reset();
        Component::onEndPlay();
    }

    void StealthObserverComponent::handleUsed( const GameObject& /*user*/ )
    {
        disable();
    }

    void StealthObserverComponent::showStage()
    {
        const AwarenessLevel stage = _awareness._stage;
        if ( stage == _shownStage )
            return;
        _shownStage                        = stage;
        const InstanceHighlightStyle style = stage == AwarenessLevel::Unaware ? InstanceHighlightStyle::None : InstanceHighlightStyle::Outline;
        const float3                 color = stage == AwarenessLevel::Alerted ? StealthObserverComponentInternal::kAlertColor : StealthObserverComponentInternal::kCautionColor;
        getOwner().forEachComponentOfType<MeshComponent>( [style, &color]( MeshComponent* pMesh )
        { pMesh->setHighlight( style, color, 1.0f ); } );
    }

    void StealthObserverComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _frameTime = context.getDeltaTime().count();
        // 남의 빛 · 태그 · 은신처를 읽고 남의 관찰자 · 몸을 고치므로 틱 뒤에 게임 스레드에서 한다
        context.deferPostTickOnComponent( *this, []( StealthObserverComponent& component, GameObjectManager& manager )
        { component.observe( manager ); } );
    }

    void StealthObserverComponent::onWorldOriginShifted( const float3& delta )
    {
        _homePosition += delta; // 처음 감지 전의 값은 `observe` 가 덮는다
        _awareness._lastKnownPosition += delta;
    }

    void StealthObserverComponent::disable()
    {
        _bDisabled  = SW_TRUE;
        _awareness  = AwarenessState{};
        _stageName  = _awareness.getStageName();
        _targetName = hashed_string{};
        _perception.clearAll();
        showStage();
    }

    void StealthObserverComponent::chase( const float3& position )
    {
        if ( _bDisabled != SW_FALSE )
            return;
        if ( _awareness._stage == AwarenessLevel::Searching )
            _awareness._lastKnownPosition = position;
        else
            _awareness.investigate( _awarenessSettings, position );
        _stageName = _awareness.getStageName();
    }

    void StealthObserverComponent::observe( GameObjectManager& manager )
    {
        GameObject&     owner  = getOwner();
        SceneComponent* pScene = owner.getPrimarySceneComponent();
        const bool      bOff   = pScene == nullptr || _bDisabled != SW_FALSE;
        if ( bOff || StealthObserverComponentInternal::isDown( owner ) )
            return;
        if ( _bHomeRead == SW_FALSE )
        {
            _bHomeRead    = SW_TRUE;
            _homePosition = pScene->getWorldPosition();
            _baseYaw      = pScene->getLocalRotation()._y;
        }
        const float3 eye     = pScene->getWorldPosition();
        const float3 forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );

        _perception.setSettings( _senses );
        _perception.sense( manager, static_cast<uint8>( _team ), eye, forward, nullptr, _frameTime );
        const AwarenessInput input       = collectInput( manager, eye );
        const bool           bWasAlerted = _awareness._stage == AwarenessLevel::Alerted;
        _awareness.update( _awarenessSettings, input, _frameTime );
        searchNearby( manager, eye, forward );
        if ( bWasAlerted == false && _awareness._stage == AwarenessLevel::Alerted )
            raiseAlarm( manager, eye );
        _stageName = _awareness.getStageName();
        showStage();
        move( *pScene, _frameTime );
    }

    AwarenessInput StealthObserverComponent::collectInput( const GameObjectManager& manager, const float3& eye )
    {
        AwarenessInput input;
        _targetName                       = hashed_string{};
        float32           nearestDistance = 0.0f;
        const GameObject* pNearest        = nullptr;
        float3            nearestLitAt{};
        for ( const AIPerceivedTarget& target : _perception.getTargets() )
        {
            if ( target._bHeard != SW_FALSE && input._bSeen == SW_FALSE )
            {
                input._bHeard   = SW_TRUE;
                input._position = target._lastKnownPosition;
            }
            if ( target._bSeen == SW_FALSE )
                continue;
            const GameObject* pObject = manager.resolveGameObject( GameObjectHandle::fromValue( target._id ) );
            if ( pObject == nullptr )
                continue;
            const float32                   distance  = float3::getDistance( eye, target._lastKnownPosition );
            const StealthDisguiseComponent* pDisguise = pObject->getComponent<StealthDisguiseComponent>();
            const bool                      bFooled   = pDisguise != nullptr && pDisguise->isFooled( static_cast<uint8>( _team ), distance );
            const bool                      bFarther  = input._bSeen != SW_FALSE && distance >= nearestDistance;
            if ( bFooled || bFarther )
                continue;
            // 링크 너머의 대상은 겉보기 자리에 있다: 가림은 입구까지 보고, 빛은 대상이 선 자리에서 읽는다
            float3                        sightEnd = target._lastKnownPosition;
            float3                        litAt    = target._lastKnownPosition;
            const SceneComponent*         pBody    = pObject->getPrimarySceneComponent();
            const optional<SceneLinkPath> path     = pBody != nullptr ? SceneLinkComponent::findShortestPath( manager, eye, pBody->getWorldPosition() ) : optional<SceneLinkPath>{};
            if ( path.has_value() )
            {
                sightEnd = path->_entryPoint;
                litAt    = pBody->getWorldPosition();
            }
            if ( ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( eye, sightEnd, getOwner().getObjectID(), pObject->getObjectID() ) == false )
                continue;
            nearestDistance = distance;
            pNearest        = pObject;
            nearestLitAt    = litAt;
            input._bSeen    = SW_TRUE;
            input._position = target._lastKnownPosition;
        }
        if ( pNearest == nullptr )
            return input;
        // 빛은 등마다 광선을 쏘므로 고른 대상 하나만 잰다
        input._closeness  = _senses._sightRange > 0.0f ? MathUtil::saturate( 1.0f - nearestDistance / _senses._sightRange ) : 0.0f;
        input._visibility = LightExposure::computeExposure( manager, nearestLitAt, true, pNearest->getObjectID() );
        _targetName       = pNearest->getName();
        return input;
    }

    void StealthObserverComponent::searchNearby( GameObjectManager& manager, const float3& eye, const float3& forward )
    {
        for ( StealthCorpseComponent* pBody : manager.getComponentRegistry().getAll<StealthCorpseComponent>() )
        {
            GameObject&           body   = pBody->getOwner();
            const SceneComponent* pScene = body.getPrimarySceneComponent();
            const bool            bSkip  = pBody->isFound() || &body == &getOwner() || pScene == nullptr || body.isActiveInHierarchy() == false ||
                                           StealthObserverComponentInternal::isDown( body ) == false || HidingSpotComponent::isHidden( body );
            if ( bSkip )
                continue;
            const float3 position = pScene->getWorldPosition();
            // NOLINTNEXTLINE(readability-suspicious-call-argument): ( 눈 자리, 보는 쪽, 볼 대상의 자리 ) 차례가 맞다
            if ( _perception.canSee( eye, forward, position, nullptr, false ) == false ||
                 ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( eye, position, getOwner().getObjectID(), body.getObjectID() ) == false )
                continue;
            pBody->markDiscovered();
            _awareness.investigate( _awarenessSettings, position );
            raiseAlarm( manager, eye );
        }

        if ( _awareness._stage != AwarenessLevel::Searching || _revealRange <= 0.0f )
            return;
        for ( HidingSpotComponent* pSpot : manager.getComponentRegistry().getAll<HidingSpotComponent>() )
        {
            const SceneComponent* pScene = pSpot->getOwner().getPrimarySceneComponent();
            if ( pScene == nullptr || float3::getHorizontalDistance( eye, pScene->getWorldPosition() ) > _revealRange )
                continue;
            const vector<GameObjectHandle> listOccupant = pSpot->getOccupants(); // exit 가 목록을 고친다
            for ( const GameObjectHandle& occupant : listOccupant )
            {
                GameObject* pWho = manager.resolveGameObject( occupant );
                if ( pWho != nullptr )
                    (void)pSpot->exit( *pWho );
            }
        }
    }

    void StealthObserverComponent::raiseAlarm( GameObjectManager& manager, const float3& eye ) const
    {
        for ( StealthObserverComponent* pOther : manager.getComponentRegistry().getAll<StealthObserverComponent>() )
        {
            const SceneComponent* pScene = pOther->getOwner().getPrimarySceneComponent();
            const bool            bSkip  = pOther == this || pOther->_team != _team || pOther->_bDisabled != SW_FALSE || pScene == nullptr ||
                                           StealthObserverComponentInternal::isDown( pOther->getOwner() );
            if ( bSkip || float3::getDistance( eye, pScene->getWorldPosition() ) > _alarmRadius )
                continue;
            pOther->_awareness.investigate( pOther->_awarenessSettings, _awareness._lastKnownPosition );
            pOther->_stageName = pOther->_awareness.getStageName();
        }
    }

    void StealthObserverComponent::move( SceneComponent& scene, float32 deltaTime )
    {
        const AwarenessLevel stage = _awareness._stage;
        if ( stage == AwarenessLevel::Suspicious )
        {
            StealthObserverComponentInternal::face( scene, _awareness._lastKnownPosition );
            return;
        }
        float3 goal{};
        if ( stage == AwarenessLevel::Unaware )
        {
            _searchIndex          = 0;
            const bool    bPatrol = _patrolOffset.getLength() > MathUtil::kLooseEpsilon;
            const float3  post    = bPatrol && _patrolIndex % 2 == 0 ? _homePosition + _patrolOffset : _homePosition;
            const float32 away    = float3::getHorizontalDistance( scene.getWorldPosition(), post );
            const bool    bAtPost = _moveSpeed <= 0.0f || away <= StealthObserverComponentInternal::kArrivalDistance;
            if ( bAtPost )
            {
                const bool bNextLeg = bPatrol && _moveSpeed > 0.0f;
                if ( bNextLeg )
                {
                    ++_patrolIndex;
                    return;
                }
                _sweepTime += deltaTime;
                const float32 phase = MathUtil::kTwoPi * _sweepTime / _sweepPeriod.toSecondsFloat32();
                scene.setLocalRotation( float3{ 0.0f, _baseYaw + _sweepHalfAngle.radians() * MathUtil::sin( phase ), 0.0f } ); // 각이 0 이면 처음 방향이다
                return;
            }
            goal = post; // 순찰 지점이나 수색 뒤 돌아갈 제자리
        }
        else if ( stage == AwarenessLevel::Alerted || _searchIndex == 0 )
        {
            goal = _awareness._lastKnownPosition;
        }
        else
        {
            const float32 angle = StealthObserverComponentInternal::kGoldenAngle * static_cast<float32>( _searchIndex );
            goal                = _awareness._lastKnownPosition + float3{ MathUtil::cos( angle ) * _searchRadius, 0.0f, MathUtil::sin( angle ) * _searchRadius };
        }
        StealthObserverComponentInternal::face( scene, goal );
        if ( _moveSpeed <= 0.0f )
            return;
        const float3  position = scene.getWorldPosition();
        const float3  toGoal{ goal._x - position._x, 0.0f, goal._z - position._z };
        const float32 distance = toGoal.getLength();
        if ( distance <= StealthObserverComponentInternal::kArrivalDistance )
        {
            if ( stage == AwarenessLevel::Searching )
                _searchIndex = ( _searchIndex + 1 ) % StealthObserverComponentInternal::kSearchPointCount;
            return;
        }
        const float32 step = MathUtil::min( distance, _moveSpeed * deltaTime );
        scene.setWorldPosition( position + toGoal * ( step / distance ) );
    }
} // namespace sw
