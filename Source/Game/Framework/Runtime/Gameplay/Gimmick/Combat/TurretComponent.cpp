#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Environment/SurfaceReaction/SurfaceReactionSubsystem.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Link/SceneLinkSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ResolvedShot.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/Ballistics.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    namespace
    {
        struct TurretComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "TURT" };

            /** @brief 맞음의 출처 이름입니다. 맞을 때마다 intern 표를 찾지 않게 한 번만 만든다. */
            static const hashed_string& getDamageType()
            {
                static const hashed_string s_type( "Turret" );
                return s_type;
            }
        };

        const StatefulComponentAutoRegister<TurretComponent> s_turretComponentStateRegistration{ "TurretComponent" };
    } // namespace

    TurretShotWorld::TurretShotWorld( const vector<TurretShotTarget>& listTarget, float32 hitRadius, const IRaycastQuery& blockers, uint64 ownerID )
        : _listTarget{ listTarget }
        , _blockers{ blockers }
        , _pManager{ nullptr }
        , _pTable{ nullptr }
        , _pShotTags{ nullptr }
        , _ownerID{ ownerID }
        , _hitRadius{ hitRadius }
        , _blastWindSpeed{ 0.0f }
    {
    }

    void TurretShotWorld::publishSmokeHoles( const GameObjectManager& manager, const ProjectileSimulation& simulation, const vector<ProjectileEvent>& listEvent )
    {
        // shortcut: 걸음마다 구멍 하나라 오래 나는 탄의 앞 구간은 구름의 상한(`kMaxHoleCount`)에 밀린다. 눈에 띄면 구간을 이어 붙인다.
        for ( const ProjectileState& projectile : simulation.getProjectiles() )
        {
            if ( projectile._bStuck == SW_FALSE )
                SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeTracer( projectile._previousPosition, projectile._position ) );
        }
        for ( const ProjectileEvent& event : listEvent )
        {
            // 끝난 탄은 목록에서 빠졌다. 마지막 구간은 사건에 실려 온다.
            if ( event._projectile._bAlive == SW_FALSE && event._projectile._bStuck == SW_FALSE )
                SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeTracer( event._projectile._previousPosition, event._projectile._position ) );
        }
    }

    void TurretShotWorld::setSurfaceContext( const GameObjectManager& manager, const SurfaceTypeCatalog& table, const TagContainer& shotTags )
    {
        _pManager  = &manager;
        _pTable    = &table;
        _pShotTags = &shotTags;
    }

    bool TurretShotWorld::tryGetTargetPoint( const ProjectileState& projectile, float3& outPoint ) const
    {
        // 유도하는 탄(붙잡는 힘장이 되돌려 보낸 것)만 묻는다. 대상 번호를 들지 않고 걸음마다 진행 방향에 가장 가까운 앞쪽 대상을 고른다 — 목록이 바뀌어도 어긋나지 않는다.
        if ( projectile._bReflected == SW_FALSE )
            return false; // 포탑이 쏜 탄은 유도하지 않는다
        const float3 heading = float3{ projectile._velocity }.normalized();
        float32      best    = 0.0f;
        bool         bFound  = false;
        for ( const TurretShotTarget& target : _listTarget )
        {
            const float32 ahead = heading.dot( ( target._position - projectile._position ).normalized() );
            if ( ahead > best )
            {
                best     = ahead;
                outPoint = target._position;
                bFound   = true;
            }
        }
        return bFound;
    }

    bool TurretShotWorld::sweep( const ProjectileState& projectile, const float3& from, const float3& to, ProjectileHit& outHit ) const
    {
        const bool   bSolid = sweepSolid( projectile, from, to, outHit );
        const float3 end    = bSolid ? outHit._position : to;
        return tryHitWater( from, end, outHit ) || bSolid; // 막는 것보다 앞에 수면이 있으면 수면이 먼저다
    }

    bool TurretShotWorld::tryHitWater( const float3& from, const float3& to, ProjectileHit& outHit ) const
    {
        if ( _pManager == nullptr || to._y >= from._y )
            return false;
        float32                         height{ 0.0f };
        float3                          flowVelocity{};
        const WaterBodyComponent* const pWater   = WaterBodyComponent::findSurfaceAt( *_pManager, to, height, flowVelocity );
        const bool                      bCrosses = pWater != nullptr && from._y > height && to._y <= height;
        if ( bCrosses == false )
            return false;
        outHit           = ProjectileHit{};
        outHit._position = from + ( to - from ) * ( ( from._y - height ) / ( from._y - to._y ) );
        outHit._normal   = float3{ 0.0f, 1.0f, 0.0f };
        outHit._surface  = pWater->getSurfaceType().empty() ? _pTable->_waterType : pWater->getSurfaceType();
        outHit._type     = ProjectileHitType::Surface;
        outHit._bWater   = true;
        return true;
    }

    const SurfaceReactionDef* TurretShotWorld::findSurfaceReaction( const ProjectileState& /*projectile*/, const ProjectileHit& hit, const SurfaceContact& contact ) const
    {
        // 대상(캐릭터)의 몸은 표면 이름이 없으면 반응 없이 그대로 피해만 준다.
        const bool bNoSurface = hit._type != ProjectileHitType::Surface && hit._surface.empty();
        if ( _pTable == nullptr || bNoSurface )
            return nullptr;
        const SurfaceTypeDef* const pType = _pTable->findType( SurfaceSample::resolveMaterialName( *_pManager, hit._surface ) );
        return pType != nullptr ? pType->findReaction( SurfaceEvent::ProjectileHit, false, *_pShotTags, contact ) : nullptr;
    }

    bool TurretShotWorld::trySampleField( const float3& position, PhysicsFieldSample& outSample ) const
    {
        if ( _pManager == nullptr )
            return false;
        float32                         depth{ 0.0f };
        const WaterBodyComponent* const pWater = WaterBodyComponent::findUnderwaterAt( *_pManager, position, depth );
        if ( pWater == nullptr )
            return false;
        outSample               = PhysicsFieldSample{};
        outSample._fluidDensity = 1.0f;
        outSample._immersion    = 1.0f;
        (void)pWater->tryComputeFlowVelocity( position._x, position._z, outSample._flowVelocity ); // 못 구하면 고인 물이다
        return true;
    }

    bool TurretShotWorld::tryGetAnchorTransform( uint64 objectID, float4x4& outWorld ) const
    {
        const GameObject* const     pObject = _pManager != nullptr ? _pManager->findGameObjectByID( objectID ) : nullptr;
        const SceneComponent* const pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return false;
        outWorld = pScene->getWorldMatrix();
        return true;
    }

    bool TurretShotWorld::sweepSolid( const ProjectileState& projectile, const float3& from, const float3& to, ProjectileHit& outHit ) const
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
            outHit._type     = ProjectileHitType::Target;
            outHit._objectID = _listTarget[targetIndex]._objectID;
        }
        // 비행 중에도 막는 것을 본다 — 쏜 뒤 생긴 벽 · 닫힌 문에 탄이 맞는다. 대상(태그를 가진 것)의 몸은 막지 않는다(그 대상은 구로 맞힌다).
        WorldRayHit  blocker;
        const float3 end = from + ray._direction * best;
        if ( _blockers.raycast( from, end, PhysicsLayerMask::makeAll(), _ownerID, blocker ) == false || isTarget( blocker._objectID ) )
            return bFound;
        outHit._other    = ProjectileTargetID{};
        outHit._position = blocker._point;
        outHit._normal   = blocker._normal;
        outHit._type     = ProjectileHitType::Surface;
        outHit._objectID = blocker._objectID;
        outHit._surface  = blocker._material;
        return true;
    }

    bool TurretShotWorld::isTarget( uint64 objectID ) const
    {
        return objectID != 0 && ContainerUtil::containsIf( _listTarget, [objectID]( const TurretShotTarget& target )
        { return target._objectID == objectID; } );
    }

    bool TurretComponent::hasRider( const GameObject& owner )
    {
        bool bOccupied = false;
        owner.forEachComponentOfType<VehicleSeatComponent>( [&bOccupied]( const VehicleSeatComponent* pSeat )
        { bOccupied = bOccupied || pSeat->isFree() == false; } );
        return bOccupied;
    }

    TurretComponent::TurretComponent( GameObject& owner )
        : Component{ owner }
        , _bFireForward{ SW_FALSE }
        , _bNeedsRider{ SW_FALSE }
        , _listCandidate{}
        , _listTagged{}
        , _listShotTarget{}
        , _projectiles{}
        , _targetTeleport{}
        , _previousTargetPosition{}
    {
    }

    void TurretComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _projectileSpeed > 0.0f )
            _surfaceTableRef = SurfaceTypeCatalog::findDefault(); // 못 읽으면 `findDefault` 가 오류를 남긴다
        if ( _bFireForward == SW_TRUE && _projectileSpeed <= 0.0f )
            SW_LOG_ERROR_ID( "Turret.FireForwardWithoutSpeed", "Turret '%#' sets _bFireForward without _projectileSpeed - it fires nothing", getOwner().getName().c_str() );
    }

    void TurretComponent::recoverStuck()
    {
        const SceneComponent* const pScene = findOwnerScene();
        if ( pScene == nullptr )
            return;
        vector<ProjectileState> listRecovered;
        _recoveredCount += static_cast<int32>( _projectiles.takeStuck( pScene->getWorldPosition(), _recoverRadius, listRecovered ) );
    }

    bool TurretComponent::tryComputeAim( const float3& origin, const float3& targetPosition, const float3& targetVelocity, float32 projectileSpeed, float32 gravityScale,
                                         float3& outAimPoint, float3& outDirection )
    {
        outAimPoint = targetPosition;
        if ( projectileSpeed > 0.0f && Ballistics::tryComputeInterceptPoint( origin, targetPosition, targetVelocity, projectileSpeed, outAimPoint ) == false )
            return false;
        if ( projectileSpeed > 0.0f && gravityScale > 0.0f )
            return Ballistics::tryComputeLaunchDirection( origin, outAimPoint, projectileSpeed, gravityScale, false, outDirection );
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
        const SceneLinkSubsystem& links = pManager->getSubsystem<SceneLinkSubsystem>();
        for ( const GameObject* pObject : _listTagged )
        {
            // 다른 세계의 몸은 탄이 지나간다 — 세계는 같은 공간에 떨어져 놓여 긴 탄이 닿을 수 있다
            const SceneComponent* pScene = pObject->getPrimarySceneComponent();
            if ( pScene != nullptr && links.areInSameWorld( owner, *pObject ) )
                _listShotTarget.push_back( TurretShotTarget{ pScene->getWorldPosition(), pObject->getObjectID() } );
        }
        const ScenePhysicsRaycastQuery sceneQuery{ *pManager };
        TurretShotWorld                world{ _listShotTarget, _hitRadius, sceneQuery, owner.getObjectID() };
        if ( _surfaceTableRef != nullptr )
            world.setSurfaceContext( *pManager, *_surfaceTableRef, _shotTags );
        world.setBlastWindSpeed( _projectileBlastWindSpeed );
        const vector<ProjectileEvent>& listEvent = _projectiles.step( constant::time::kDefaultFixedStepSeconds, world );
        TurretShotWorld::publishSmokeHoles( *pManager, _projectiles, listEvent );
        for ( const ProjectileEvent& event : listEvent )
        {
            handleProjectileEvent( owner, world, event );
        }
    }

    void TurretComponent::handleProjectileEvent( GameObject& owner, const TurretShotWorld& world, const ProjectileEvent& event )
    {
        const GameObjectManager* const pManager = owner.getManager();
        if ( event._type == ProjectileEvent::Type::Expired || pManager == nullptr )
            return;
        // 결과마다 세는 칸이다. 세지 않는 결과(`Default`)는 줄이 없다.
        struct ResultCounter
        {
            SurfaceProjectileResult _result;
            int32 TurretComponent::* _pCount;
        };
        static constexpr ResultCounter kArrResultCounter[] = {
            {  SurfaceProjectileResult::Stick,   &TurretComponent::_stickCount},
            { SurfaceProjectileResult::Bounce,  &TurretComponent::_bounceCount},
            { SurfaceProjectileResult::Pierce,  &TurretComponent::_pierceCount},
            {   SurfaceProjectileResult::Sink,    &TurretComponent::_sinkCount},
            {SurfaceProjectileResult::Destroy, &TurretComponent::_destroyCount},
            {SurfaceProjectileResult::Explode, &TurretComponent::_explodeCount},
        };
        for ( const ResultCounter& counter : kArrResultCounter )
        {
            if ( counter._result == event._result )
                ++( this->*counter._pCount );
        }
        _hitCount += static_cast<int32>( world.applyEvent( *pManager, owner, event, TurretComponentInternal::getDamageType() ) );
    }

    uint32 TurretShotWorld::applyEvent( const GameObjectManager& manager, GameObject& instigator, const ProjectileEvent& event, const hashed_string& damageType ) const
    {
        if ( event._type == ProjectileEvent::Type::Expired )
            return 0;
        if ( event._pReaction != nullptr && _pTable != nullptr )
        {
            // 소리 · 효과 · 데칼은 틱 뒤에 낸다. 줄은 부르는 쪽이 쥔 표 안을 가리킨다.
            const SurfaceReactionDef* const pReaction = event._pReaction;
            const float3                    point     = event._hit._position;
            const float3                    normal    = event._hit._normal;
            const uint32                    poolSize  = _pTable->_stepEffectPoolSize;
            manager.executeOrDeferPostTickOnScene( [pReaction, point, normal, poolSize]( GameObjectManager& sceneManager )
            { sceneManager.getSubsystem<SurfaceReactionSubsystem>().play( *pReaction, SurfaceReactionSubsystem::PlayDesc{ point, normal, nullptr, poolSize } ); } );
        }
        if ( event._type != ProjectileEvent::Type::Hit )
            return 0;
        uint32            hitCount      = 0;
        const GameObject* pDirectVictim = nullptr;
        if ( event._hit._type == ProjectileHitType::Target )
            pDirectVictim = manager.findGameObjectByID( _listTarget[static_cast<size_t>( event._hit._other._value )]._objectID );
        if ( pDirectVictim != nullptr )
        {
            ++hitCount;
            GimmickUtil::applyDamage( *pDirectVictim, &instigator, damageType, event._projectile._damage );
        }
        const float32 blastRadius = event._projectile._blastRadius;
        if ( event._projectile._bAlive == SW_TRUE || blastRadius <= 0.0f )
            return hitCount;
        const float3  center    = event._hit._position;
        const float32 windSpeed = _blastWindSpeed;
        manager.executeOrDeferPostTickOnScene( [center, blastRadius, windSpeed]( GameObjectManager& sceneManager )
        { GimmickUtil::publishBlast( sceneManager, center, blastRadius, windSpeed ); } );
        for ( const TurretShotTarget& target : _listTarget )
        {
            if ( float3::isWithinDistance( target._position, event._hit._position, blastRadius ) == false )
                continue;
            const GameObject* const pVictim = manager.findGameObjectByID( target._objectID );
            if ( pVictim == nullptr || pVictim == pDirectVictim )
                continue;
            ++hitCount;
            GimmickUtil::applyDamage( *pVictim, &instigator, damageType, event._projectile._damage );
        }
        return hitCount;
    }

    void TurretComponent::fireAt( GameObject& owner, const GameObject& victim, const float3& origin, const float3& direction )
    {
        ++_shotCount;
        if ( _projectileSpeed <= 0.0f )
        {
            const SceneComponent*    pVictimScene = victim.getPrimarySceneComponent();
            const GameObjectManager* pManager     = owner.getManager(); // 틱에서 부른다
            if ( pManager != nullptr && pVictimScene != nullptr )
                SmokeHoleQueueSubsystem::addHole( *pManager, SmokeHole::makeTracer( origin, pVictimScene->getWorldPosition() ) );
            ++_hitCount;
            GimmickUtil::applyDamage( victim, &owner, TurretComponentInternal::getDamageType(), _damage );
            return;
        }
        launchShot( origin, direction );
    }

    void TurretComponent::launchShot( const float3& origin, const float3& direction )
    {
        ResolvedShot shot;
        shot._damage       = _damage;
        shot._speed        = _projectileSpeed;
        shot._gravityScale = _projectileGravityScale;
        shot._range        = _range * 2.0f; // 앞을 겨눈 자리는 사거리 밖일 수 있다 — 탄은 대상이 달아난 곳까지 간다
        shot._density      = _projectileDensity;
        shot._blastRadius  = _projectileBlastRadius;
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
        if ( _bNeedsRider == SW_TRUE && hasRider( owner ) == false )
        {
            _target         = GameObjectHandle{};
            _previousTarget = GameObjectHandle{};
            stepProjectiles( owner ); // 내리기 전에 쏜 탄은 날아간다
            return;
        }

        // 대상 고르기: 태그를 가진 것들을 후보로 삼고, 상호작용과 같은 방식(거리, 시야각, 시야)으로 고른다.
        const float3    origin = pScene->getWorldPosition();
        InteractionView viewer;
        viewer._position = origin;
        viewer._forward  = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
        viewer._objectID = owner.getObjectID();
        if ( _bFireForward == SW_TRUE )
        {
            pManager->getTagIndex().findObjectsWithTags( _targetTags, _listTagged );
            stepProjectiles( owner );
            if ( _cooldownSteps > 0 || _projectileSpeed <= 0.0f )
                return;
            _cooldownSteps = TickSchedule::computeIntervalCount( kTickInterval, _fireInterval, 1 );
            ++_shotCount;
            launchShot( origin, float3{ viewer._forward }.normalized() );
            return;
        }
        // 후보는 태그 색인에서만 모은다(씬을 훑지 않는다). 대상 태그가 비면 색인이 아무것도 돌려주지 않는다.
        vector<InteractionCandidate>& listCandidate = _listCandidate;
        listCandidate.clear();
        pManager->getTagIndex().findObjectsWithTags( _targetTags, _listTagged );
        for ( const GameObject* pObject : _listTagged )
        {
            const SceneComponent* pOther = pObject->getPrimarySceneComponent();
            if ( pOther == nullptr || TargetFilter::isSelectableBy( owner, *pObject ) == false ) // 다른 세계(영역 선포)로 간 대상은 놓는다
                continue;
            InteractionCandidate candidate;
            candidate._position    = pOther->getWorldPosition();
            candidate._objectID    = pObject->getObjectID();
            candidate._maxDistance = _range;
            candidate._maxAngle    = _viewAngle.radians();
            float32 distance{ 0.0f };
            if ( InteractionView::isInReach( viewer, candidate, distance ) == false )
                continue;
            // 연막에 가린 대상은 겨누지 못한다(총알 · 폭발이 낸 구멍으로는 보인다). 연막을 도는 값이 커서 사거리 · 각 안의 것만 잰다.
            if ( SmokeCloudComponent::computeTransmittance( *pManager, origin, candidate._position ) < SmokeCloudComponent::kBlockingTransmittance )
                continue;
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
        const bool    bCanHit    = tryComputeAim( origin, targetPosition, targetVelocity, _projectileSpeed, _projectileGravityScale, aimPoint, direction );
        const float3  toTarget   = ( bCanHit ? aimPoint : targetPosition ) - origin;
        const float32 desiredYaw = OrientationUtil::computeYaw( toTarget );
        float3        rotation   = pScene->getLocalRotation();
        const float32 delta      = MathUtil::wrapAngle( desiredYaw - rotation._y );
        const float32 maxTurn    = _turnSpeed * constant::time::kDefaultFixedStepSeconds;
        rotation._y += MathUtil::clamp( delta, -maxTurn, maxTurn );
        if ( maxTurn > 0.0f ) // 붙박이 총(`_turnSpeed` 0)은 몸을 돌리지 않는다
            pScene->setLocalRotation( rotation );

        const bool bAimed   = MathUtil::abs( delta ) <= _aimTolerance.radians() + maxTurn;
        const bool bCanFire = bAimed && bCanHit;
        if ( bCanFire == false || _cooldownSteps > 0 )
            return;
        _cooldownSteps = TickSchedule::computeIntervalCount( kTickInterval, _fireInterval, 1 );
        if ( pTarget != nullptr )
            fireAt( owner, *pTarget, origin, direction );
    }
} // namespace sw
