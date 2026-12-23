#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickTurn.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Smoke/SmokeHoleSubsystem.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ResolvedShot.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/Ballistics.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    namespace
    {
        struct TurretComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "TURT" };

            /** @brief 맞음의 출처 이름입니다. 맞을 때마다 intern 표를 찾지 않게 한 번만 만든다. */
            static const hashed_string& getDamageKind()
            {
                static const hashed_string s_kind( "Turret" );
                return s_kind;
            }
        };

        const StatefulComponentRegistrar<TurretComponent> s_turretComponentStateRegistration{ "TurretComponent" };
    } // namespace

    TurretShotWorld::TurretShotWorld( const vector<TurretShotTarget>& listTarget, float32 hitRadius, const IRaycastQuery& blockers, uint64 ownerID )
        : _listTarget{ listTarget }
        , _blockers{ blockers }
        , _ownerID{ ownerID }
        , _hitRadius{ hitRadius }
    {
    }

    bool TurretShotWorld::findTargetPoint( const ProjectileState& /*projectile*/, float3& /*outPoint*/ ) const
    {
        return false; // 포탑 탄은 유도하지 않는다
    }

    bool TurretShotWorld::sweep( const ProjectileState& projectile, const float3& from, const float3& to, ProjectileHit& outHit ) const
    {
        const float3  path   = to - from;
        const float32 length = path.getLength();
        if ( length <= MathUtil::kEpsilon )
            return false;
        Ray ray;
        ray._origin    = from;
        ray._direction = path * ( 1.0f / length );
        float32 best   = length;
        bool    bFound = false;
        for ( size_t targetIndex = 0; targetIndex < _listTarget.size(); ++targetIndex )
        {
            float32 hit = 0.0f;
            if ( Ray::intersectSphere( ray, _listTarget[targetIndex]._position, _hitRadius + projectile._radius, best, hit ) == false )
                continue;
            best             = hit;
            bFound           = true;
            outHit._other    = ProjectileTargetID{ static_cast<uint32>( targetIndex ) };
            outHit._position = from + ray._direction * hit;
            outHit._normal   = ProjectileHit::makeBodyNormal( outHit._position, _listTarget[targetIndex]._position, ray._direction );
            outHit._kind     = ProjectileHitKind::Target;
        }
        // 비행 중에도 막는 것을 본다 — 쏜 뒤 생긴 벽 · 닫힌 문에 탄이 맞는다. 대상(태그를 가진 것)의 몸은 막지 않는다(그 대상은 구로 맞힌다).
        WorldRayHit  blocker;
        const float3 end = from + ray._direction * best;
        if ( _blockers.raycast( from, end, _ownerID, blocker ) == false || isTarget( blocker._objectID ) )
            return bFound;
        outHit._other    = ProjectileTargetID{};
        outHit._position = blocker._point;
        outHit._normal   = blocker._normal;
        outHit._kind     = ProjectileHitKind::Surface;
        return true;
    }

    bool TurretShotWorld::isTarget( uint64 objectID ) const
    {
        return objectID != 0 && ContainerUtil::containsIf( _listTarget, [objectID]( const TurretShotTarget& target )
        { return target._objectID == objectID; } );
    }

    TurretComponent::TurretComponent( GameObject& owner )
        : Component{ owner }
        , _listCandidate{}
        , _listTagged{}
        , _listShotTarget{}
        , _projectiles{}
        , _targetTeleport{}
        , _previousTargetPosition{}
    {
    }

    bool TurretComponent::computeAim( const float3& origin, const float3& targetPosition, const float3& targetVelocity, float32 projectileSpeed, float32 gravityScale,
                                      float3& outAimPoint, float3& outDirection )
    {
        outAimPoint = targetPosition;
        if ( projectileSpeed > 0.0f && Ballistics::computeInterceptPoint( origin, targetPosition, targetVelocity, projectileSpeed, outAimPoint ) == false )
            return false;
        if ( projectileSpeed > 0.0f && gravityScale > 0.0f )
            return Ballistics::computeLaunchDirection( origin, outAimPoint, projectileSpeed, gravityScale, false, outDirection );
        const float3  toAim  = outAimPoint - origin;
        const float32 length = toAim.getLength();
        if ( length <= MathUtil::kEpsilon )
            return false;
        outDirection = toAim * ( 1.0f / length );
        return true;
    }

    void TurretComponent::stepProjectiles( GameObject& owner )
    {
        const GameObjectManager* pManager = owner.getManager(); // 틱에서 부른다 — 읽기 · 피해는 명령 버퍼(`GimmickUtil`)
        if ( _projectiles.getProjectiles().empty() || pManager == nullptr )
            return;
        _listShotTarget.clear();
        for ( const GameObject* pObject : _listTagged )
        {
            const SceneComponent* pScene = pObject->getPrimarySceneComponent();
            if ( pScene != nullptr )
                _listShotTarget.push_back( TurretShotTarget{ pScene->getWorldPosition(), pObject->getObjectID() } );
        }
        const ScenePhysicsRaycastQuery sceneQuery{ *pManager };
        const TurretShotWorld          world{ _listShotTarget, _hitRadius, sceneQuery, owner.getObjectID() };
        for ( const ProjectileEvent& event : _projectiles.step( constant::time::kDefaultFixedStepSeconds, world ) )
        {
            if ( event._kind != ProjectileEvent::Kind::Hit || event._hit._kind != ProjectileHitKind::Target )
                continue;
            const GameObject* pVictim = pManager->findGameObjectByID( _listShotTarget[static_cast<size_t>( event._hit._other._value )]._objectID );
            if ( pVictim == nullptr )
                continue;
            ++_hitCount;
            GimmickUtil::applyDamage( *pVictim, &owner, TurretComponentInternal::getDamageKind(), event._projectile._damage );
        }
    }

    void TurretComponent::fireAt( GameObject& owner, const GameObject& victim, const float3& origin, const float3& direction )
    {
        ++_shotCount;
        if ( _projectileSpeed <= 0.0f )
        {
            const SceneComponent*    pVictimScene = victim.getPrimarySceneComponent();
            const GameObjectManager* pManager     = owner.getManager(); // 틱에서 부른다
            if ( pManager != nullptr && pVictimScene != nullptr )
                SmokeHoleSubsystem::addHole( *pManager, SmokeHole::makeTracer( origin, pVictimScene->getWorldPosition() ) );
            ++_hitCount;
            GimmickUtil::applyDamage( victim, &owner, TurretComponentInternal::getDamageKind(), _damage );
            return;
        }
        ResolvedShot shot;
        shot._damage       = _damage;
        shot._speed        = _projectileSpeed;
        shot._gravityScale = _projectileGravityScale;
        shot._range        = _range * 2.0f; // 앞을 겨눈 자리는 사거리 밖일 수 있다 — 탄은 대상이 달아난 곳까지 간다
        (void)_projectiles.spawn( ProjectileState::launch( shot, origin, direction, PhysicsSubsystem::getConfiguredGravityMagnitude() ) );
    }

    void TurretComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &TurretComponent::stepOnce );
    }

    void TurretComponent::onWorldOriginShifted( const float3& delta )
    {
        _previousTargetPosition += delta;
        _projectiles.applyWorldOffset( delta );
    }

    void TurretComponent::serializeState( StateIO& io )
    {
        const GameObjectManager* pManager = findManager();
        // 지난 대상이 있으면 탄이 없어도 싣는다 — 다음 스텝이 그 자리와의 차이로 대상 속도를 잰다.
        const bool bNothingToCarry = io.isWriting() && _projectiles.getProjectiles().empty() && _previousTarget.isValid() == false;
        if ( bNothingToCarry || pManager == nullptr )
            return;
        // 뜬 때와 되돌릴 때의 월드 원점이 다를 수 있다 — 자리는 절대로 싣는다.
        const WorldOrigin&   origin      = pManager->getWorldOrigin();
        ProjectileSimulation projectiles = _projectiles;
        projectiles.applyWorldOffset( origin.toAbsolute( float3{} ) );
        float3 previousPosition = origin.toAbsolute( _previousTargetPosition );
        // 순간이동 횟수는 저장하지 않으므로 "아직 안 읽은 순간이동이 있나" 를 싣는다(사본으로 읽어 커서는 그대로다).
        const GameObject* const     pTarget          = pManager->resolveGameObject( _previousTarget );
        const SceneComponent* const pTargetScene     = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        SceneTeleportCursor         peek             = _targetTeleport;
        bool                        bTeleportPending = pTargetScene != nullptr && peek.consume( *pTargetScene ).has_value();
        io.header( TurretComponentInternal::kStateFormat );
        io.value( projectiles );
        io.value( previousPosition );
        io.value( bTeleportPending );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() == false )
            return;
        projectiles.applyWorldOffset( origin.toLocal( float3{} ) );
        _projectiles            = std::move( projectiles );
        _previousTargetPosition = origin.toLocal( previousPosition );
        _restoredTeleport       = bTeleportPending;
    }

    void TurretComponent::stepOnce()
    {
        GameObject&              owner    = getOwner();
        const GameObjectManager* pManager = findManager();
        SceneComponent*          pScene   = findOwnerScene();
        if ( pManager == nullptr || pScene == nullptr )
            return;
        if ( _cooldownSteps > 0 )
            --_cooldownSteps;

        // 대상 고르기: 태그를 가진 것들을 후보로 삼고, 상호작용과 같은 방식(거리, 시야각, 시야)으로 고른다.
        const float3    origin = pScene->getWorldPosition();
        InteractionView viewer;
        viewer._position = origin;
        viewer._forward  = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
        viewer._objectID = owner.getObjectID();
        // 후보는 태그 색인에서만 모은다(씬을 훑지 않는다). 대상 태그가 비면 색인이 아무것도 돌려주지 않는다.
        vector<InteractionCandidate>& listCandidate = _listCandidate;
        listCandidate.clear();
        pManager->getTagIndex().findObjectsWithTags( _targetTags, _listTagged );
        for ( const GameObject* pObject : _listTagged )
        {
            const SceneComponent* pOther = pObject->getPrimarySceneComponent();
            if ( pOther == nullptr || TargetFilter::isSelectable( *pObject ) == false )
                continue;
            // 연막에 가린 대상은 겨누지 못한다(총알 · 폭발이 낸 구멍으로는 보인다).
            if ( SmokeCloudComponent::computeTransmittance( *pManager, origin, pOther->getWorldPosition() ) < SmokeCloudComponent::kBlockingTransmittance )
                continue;
            InteractionCandidate candidate;
            candidate._position    = pOther->getWorldPosition();
            candidate._objectID    = pObject->getObjectID();
            candidate._maxDistance = _range;
            candidate._maxAngle    = _viewAngle.radians();
            listCandidate.push_back( candidate );
        }
        const optional<int32>   pick    = InteractionView::selectBest( viewer, listCandidate, pManager );
        const GameObject* const pTarget = pick.has_value() ? pManager->findGameObjectByID( listCandidate[static_cast<size_t>( *pick )]._objectID ) : nullptr;
        _target                         = pTarget != nullptr ? pTarget->getHandle() : GameObjectHandle{};
        stepProjectiles( owner ); // 대상을 놓쳐도 이미 쏜 탄은 날아간다
        if ( pick.has_value() == false )
        {
            _previousTarget = GameObjectHandle{};
            return;
        }

        // 조준: 요를 겨눌 곳 쪽으로 돌린다. 날아가는 탄은 대상이 움직인 만큼 앞을 겨눈다 — 처음 본 스텝은 속도를 모르므로 멈춘 것으로 본다.
        const float3                targetPosition = listCandidate[static_cast<size_t>( *pick )]._position;
        const SceneComponent* const pTargetScene   = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        const bool                  bSerialMoved   = pTargetScene != nullptr && _targetTeleport.consume( *pTargetScene ).has_value();
        const bool                  bTeleported    = _restoredTeleport.has_value() ? *_restoredTeleport : bSerialMoved; // 되돌린 뒤 첫 스텝의 커서는 새 것이다
        _restoredTeleport.reset();
        const float3 targetVelocity = _previousTarget == _target && bTeleported == false ? ( targetPosition - _previousTargetPosition ) * ( 1.0f / constant::time::kDefaultFixedStepSeconds ) : float3{};
        _previousTarget             = _target;
        _previousTargetPosition     = targetPosition;
        float3        aimPoint{};
        float3        direction{};
        const bool    bCanHit    = computeAim( origin, targetPosition, targetVelocity, _projectileSpeed, _projectileGravityScale, aimPoint, direction );
        const float3  toTarget   = ( bCanHit ? aimPoint : targetPosition ) - origin;
        const float32 desiredYaw = OrientationUtil::computeYaw( toTarget );
        float3        rotation   = pScene->getLocalRotation();
        const float32 delta      = MathUtil::wrapAngle( desiredYaw - rotation._y );
        const float32 maxTurn    = _turnSpeed * constant::time::kDefaultFixedStepSeconds;
        rotation._y += MathUtil::clamp( delta, -maxTurn, maxTurn );
        pScene->setLocalRotation( rotation );

        const bool bAimed   = MathUtil::abs( delta ) <= _aimTolerance.radians() + maxTurn;
        const bool bCanFire = bAimed && bCanHit;
        if ( bCanFire == false || _cooldownSteps > 0 )
            return;
        _cooldownSteps = TickTurn::countIntervals( kTickInterval, _fireInterval, 1 );
        if ( pTarget != nullptr )
            fireAt( owner, *pTarget, origin, direction );
    }
} // namespace sw
