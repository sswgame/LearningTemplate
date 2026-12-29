#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"

#include "Game/Framework/Runtime/Character/Combat/Projectile/ResolvedShot.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    namespace
    {
        /** @brief 상태 바이트에 싣는 탄의 비트입니다. */
        ENUM()
        enum class ProjectileStateFlag : uint8
        {
            None      = 0,
            Alive     = 1u << 0,
            Reflected = 1u << 1,
            Stuck     = 1u << 2,
            All       = Alive | Reflected | Stuck
        };

        struct ProjectileSimulationInternal
        {
            static constexpr float32 kTiny       = 1.0e-5f;
            static constexpr float32 kBounceLift = 1.0e-3f; ///< 튕긴 탄을 표면에서 띄우는 거리(같은 표면에 다시 닿지 않게)
            /** @brief 한 걸음에 뚫거나 잠길 수 있는 횟수입니다. 두꺼운 물체 안에서 같은 면을 끝없이 다시 맞히지 않게 한다. */
            static constexpr uint32 kMaxSurfaceHits = 8;

            /** @brief @p value 에서 평면 법선 @p normal(단위 또는 0) 성분을 뺍니다. */
            static float3 constrain( const float3& value, const float3& normal )
            {
                return normal.getLengthSquared() > 0.0f ? value - normal * value.dot( normal ) : value;
            }

            /**
             * @brief @p direction 을 @p desired 쪽으로 최대 @p maxRadian 만큼 돌립니다(구면 보간). 둘 다 단위 벡터여야 합니다.
             * @details 정반대면 돌 축이 정해지지 않는다. 평면 제약이 있으면 그 법선을 축으로 돌고(카트의 뒤쪽 대상), 없으면 그대로 간다.
             */
            static float3 rotateToward( const float3& direction, const float3& desired, float32 maxRadian, const float3& planeNormal )
            {
                const float32 cosAngle = MathUtil::clamp( direction.dot( desired ), -1.0f, 1.0f );
                const float32 angle    = MathUtil::acos( cosAngle );
                if ( angle <= maxRadian || angle < kTiny )
                    return desired;
                const float32 sinAngle = MathUtil::sin( angle );
                if ( sinAngle < kTiny )
                {
                    if ( planeNormal.getLengthSquared() <= 0.0f )
                        return direction;
                    // 평면 안에서 법선을 축으로 돈다: d' = d cos θ + (n × d) sin θ
                    const float3 side = planeNormal.cross( direction );
                    return ( direction * MathUtil::cos( maxRadian ) + side * MathUtil::sin( maxRadian ) ).normalizedOr( direction, kTiny );
                }
                const float32 ratio    = maxRadian / angle;
                const float32 fromPart = MathUtil::sin( ( 1.0f - ratio ) * angle ) / sinAngle;
                const float32 toPart   = MathUtil::sin( ratio * angle ) / sinAngle;
                return ( direction * fromPart + desired * toPart ).normalizedOr( direction, kTiny );
            }

            static void logBounceNormalMissing( const ProjectileState& projectile )
            {
                SW_LOG_ERROR_ID( "Projectile.BounceNormalMissing", "Projectile '%#' hit a surface without a normal - it ends there instead of bouncing", projectile._defID.c_str() );
            }

            static void pushEvent( vector<ProjectileEvent>& outListEvent, const ProjectileState& projectile, const ProjectileHit& hit, ProjectileEvent::Type type,
                                   const SurfaceReactionDef* pReaction = nullptr )
            {
                ProjectileEvent event;
                event._projectile = projectile;
                event._hit        = hit;
                event._pReaction  = pReaction;
                event._result     = pReaction != nullptr ? pReaction->_result : SurfaceProjectileResult::Default;
                event._type       = type;
                outListEvent.push_back( event );
            }

            /** @brief 탄을 끝내고 `Expired` 를 냅니다. */
            static void expire( ProjectileState& projectile, vector<ProjectileEvent>& outListEvent )
            {
                projectile._bAlive = SW_FALSE;
                ProjectileHit none;
                none._position = projectile._position;
                pushEvent( outListEvent, projectile, none, ProjectileEvent::Type::Expired );
            }

            /** @brief 박힌 탄의 걸음입니다. 맞은 물체를 따라가고, 시간이 다하거나 물체가 없어지면 끝납니다. */
            static void stepStuck( ProjectileState& projectile, float32 deltaTime, const IProjectileWorld& world, vector<ProjectileEvent>& outListEvent )
            {
                projectile._stuckAge += deltaTime;
                const bool bTimed  = projectile._stuckLifetime > Duration::zero();
                const bool bTimeUp = bTimed && projectile._stuckAge >= projectile._stuckLifetime.toSecondsFloat32();
                float4x4   anchor{};
                const bool bAnchorLost = projectile._stuckObject != 0 && world.tryGetAnchorTransform( projectile._stuckObject, anchor ) == false;
                if ( bTimeUp || bAnchorLost )
                {
                    expire( projectile, outListEvent );
                    return;
                }
                if ( projectile._stuckObject != 0 )
                    projectile._position = float3::transform( projectile._stuckLocal, anchor );
            }

            static void stick( ProjectileState& projectile, const ProjectileHit& hit, const SurfaceReactionDef& reaction, const IProjectileWorld& world )
            {
                projectile._bStuck        = SW_TRUE;
                projectile._stuckAge      = 0.0f;
                projectile._stuckLifetime = reaction._stickDuration;
                projectile._stuckObject   = 0;
                projectile._stuckLocal    = float3{};
                float4x4 anchor{};
                if ( hit._objectID != 0 && world.tryGetAnchorTransform( hit._objectID, anchor ) )
                {
                    projectile._stuckObject = hit._objectID;
                    projectile._stuckLocal  = float3::transform( projectile._position, anchor.inverseAffine() );
                }
            }

            /** @brief 필드(물 · 바람 · 저중력)를 속도에 얹고 이번 걸음의 중력 가속을 반환합니다. */
            static float32 applyField( ProjectileState& projectile, float32 deltaTime, const IProjectileWorld& world )
            {
                PhysicsFieldSample field;
                if ( world.trySampleField( projectile._position, field ) == false || field.hasEffect() == false )
                    return projectile._gravity;
                projectile._velocity += field._acceleration * deltaTime;
                const float32 drag = field._immersion > 0.0f ? MathUtil::max( field._drag, projectile._fluidDrag ) : field._drag;
                projectile._velocity += ( field._flowVelocity - projectile._velocity ) * MathUtil::min( 1.0f, drag * deltaTime );
                return projectile._gravity * field._gravityScale - field.computeBuoyancy( projectile._gravity, projectile._density );
            }

            /**
             * @brief 표면 반응 확률의 씨앗입니다. 탄 id · 쏜 뒤의 시각(걸음 번호 노릇) · 걸음 안의 맞음 차례로 정합니다.
             * @details 세 값 모두 상태에 실려 있어 되감기 · 리플레이 · 서버가 같은 결과를 뽑습니다.
             */
            static uint32 makeHitSeed( const ProjectileState& projectile, uint32 hitIndex )
            {
                const int32 ageMilliseconds = MathUtil::roundToIntClamped<int32>( projectile._age * static_cast<float32>( constant::time::kMillisecondsPerSecond ), 0, MathUtil::kMaxInt32 );
                return RandomMix::hashCoord( static_cast<int32>( projectile._id ), ageMilliseconds, static_cast<int32>( hitIndex ), RandomMix::kGoldenRatio32 );
            }

            /** @brief 탄 하나를 한 걸음 진행합니다. */
            static void stepOne( ProjectileState& projectile, float32 deltaTime, const float3& planeNormal, const IProjectileWorld& world, vector<ProjectileEvent>& outListEvent )
            {
                projectile._previousPosition = projectile._position;
                if ( projectile._bStuck == SW_TRUE )
                {
                    stepStuck( projectile, deltaTime, world, outListEvent );
                    return;
                }
                projectile._age += deltaTime;
                // float32 누적기와 견주는 자리는 여기 하나다(같은 바이트면 같은 걸음에 끝난다).
                if ( projectile._lifetime > Duration::zero() && projectile._age >= projectile._lifetime.toSecondsFloat32() )
                {
                    expire( projectile, outListEvent );
                    return;
                }

                // 유도: 속력은 그대로 두고 방향만 꺾는다.
                float3 targetPoint{};
                if ( projectile._turnRate > 0.0f && world.tryGetTargetPoint( projectile, targetPoint ) )
                {
                    const float32 speed = projectile.getSpeed();
                    if ( speed > kTiny )
                    {
                        const float3 direction = projectile._velocity / speed;
                        const float3 desired   = constrain( targetPoint - projectile._position, planeNormal ).normalizedOr( direction, kTiny );
                        projectile._velocity   = rotateToward( direction, desired, projectile._turnRate * deltaTime, planeNormal ) * speed;
                    }
                }
                if ( projectile._drag > 0.0f )
                    projectile._velocity = projectile._velocity * MathUtil::max( 0.0f, 1.0f - projectile._drag * deltaTime );
                const float32 gravity = applyField( projectile, deltaTime, world );
                projectile._velocity._y -= gravity * deltaTime;
                projectile._velocity = constrain( projectile._velocity, planeNormal );

                // 사거리 끝에서 선분을 자른다. 자른 걸음은 남은 거리를 정확히 채워 끝난다(실수 합이 사거리에 못 미쳐 남는 탄이 없다).
                float3     segment   = projectile._velocity * deltaTime;
                bool       bRangeEnd = false;
                const bool bRanged   = projectile._range > 0.0f;
                if ( bRanged )
                {
                    const float32 length = segment.getLength();
                    const float32 remain = MathUtil::max( 0.0f, projectile._range - projectile._travelled );
                    if ( length >= remain )
                    {
                        segment   = length > kTiny ? segment * ( remain / length ) : float3{};
                        bRangeEnd = true;
                    }
                }
                const float3 to = projectile._position + segment;

                // 관통하면 같은 걸음의 남은 선분을 다시 묻는다 — 한 걸음에 여럿을 지나는 빠른 탄도 모두를 차례대로 맞힌다(언리얼 SweepMulti 와 같은 자리).
                // 매번 관통 수가 줄어 끝난다(표면이 뚫리는 반응은 `kMaxSurfaceHits` 가 끊는다). 튕김은 방향이 바뀌므로 그 걸음을 거기서 끝낸다(남은 길은 다음 걸음).
                ProjectileHit hit;
                uint32        hitIndex    = 0;
                uint32        surfaceHits = 0;
                while ( world.sweep( projectile, projectile._position, to, hit ) )
                {
                    const float32 distance = float3::getDistance( projectile._position, hit._position );
                    projectile._travelled += distance;
                    projectile._position                      = hit._position;
                    const uint32                    seed      = makeHitSeed( projectile, hitIndex++ );
                    const SurfaceReactionDef* const pReaction = world.findSurfaceReaction( projectile, hit, SurfaceContact::make( projectile._velocity, hit._normal, seed ) );
                    const SurfaceProjectileResult   result    = pReaction != nullptr ? pReaction->_result : SurfaceProjectileResult::Default;
                    const bool                      bNoNormal = hit._normal.getLengthSquared() <= kTiny;
                    // 수면은 벽이 아니다. 줄이 결과를 정하지 않은 탄(태그 없는 총알)은 지나간다.
                    if ( hit._bWater && result == SurfaceProjectileResult::Default )
                    {
                        const float3 direction = projectile._velocity.normalized();
                        projectile._position   = hit._position + direction * kBounceLift;
                        if ( pReaction != nullptr )
                            pushEvent( outListEvent, projectile, hit, ProjectileEvent::Type::Hit, pReaction );
                        if ( ( to - projectile._position ).dot( direction ) <= 0.0f || ++surfaceHits >= kMaxSurfaceHits )
                            return;
                        hit = ProjectileHit{};
                        continue;
                    }
                    // 선분의 시작이 곧 맞은 자리면 뚫던 물체 안이다. 관통 깊이보다 두꺼운 것은 거기서 멈춘다(반응은 처음 맞은 한 번만 낸다).
                    const bool bAtStart = hit._type == ProjectileHitType::Surface && distance <= kTiny;
                    if ( bAtStart && result == SurfaceProjectileResult::Pierce )
                    {
                        projectile._bAlive = SW_FALSE;
                        pushEvent( outListEvent, projectile, hit, ProjectileEvent::Type::Hit );
                        return;
                    }
                    switch ( result )
                    {
                        case SurfaceProjectileResult::Default:
                        {
                            const bool bBounce = hit._type == ProjectileHitType::Surface && projectile._bounceLeft > 0;
                            if ( bBounce && bNoNormal )
                            {
                                logBounceNormalMissing( projectile );
                            }
                            else if ( bBounce )
                            {
                                --projectile._bounceLeft;
                                projectile._velocity = constrain( float3::reflect( projectile._velocity, hit._normal ) * projectile._restitution, planeNormal );
                                projectile._position = hit._position + hit._normal * kBounceLift;
                                projectile.clearHits();
                                pushEvent( outListEvent, projectile, hit, ProjectileEvent::Type::Bounced, pReaction );
                                return;
                            }
                            if ( hit._type == ProjectileHitType::Target && projectile._pierceLeft > 0 )
                            {
                                --projectile._pierceLeft;
                                projectile.rememberHit( hit._other );
                                pushEvent( outListEvent, projectile, hit, ProjectileEvent::Type::Hit, pReaction );
                                hit = ProjectileHit{}; // 다음 답이 채우지 않은 칸(법선)을 이 답에서 물려받지 않는다
                                continue;
                            }
                            break;
                        }
                        case SurfaceProjectileResult::Destroy:
                        {
                            projectile._blastRadius = 0.0f;
                            break;
                        }
                        case SurfaceProjectileResult::Explode:
                        {
                            break;
                        }
                        case SurfaceProjectileResult::Stick:
                        {
                            stick( projectile, hit, *pReaction, world );
                            pushEvent( outListEvent, projectile, hit, ProjectileEvent::Type::Hit, pReaction );
                            return;
                        }
                        case SurfaceProjectileResult::Bounce:
                        {
                            if ( bNoNormal )
                            {
                                logBounceNormalMissing( projectile );
                                break;
                            }
                            projectile._velocity = constrain( float3::reflect( projectile._velocity, hit._normal ) * ( projectile._restitution * pReaction->_speedScale ), planeNormal );
                            projectile._position = hit._position + hit._normal * kBounceLift;
                            projectile.clearHits();
                            pushEvent( outListEvent, projectile, hit, ProjectileEvent::Type::Bounced, pReaction );
                            return;
                        }
                        case SurfaceProjectileResult::Pierce:
                        case SurfaceProjectileResult::Sink:
                        {
                            const bool    bSink     = result == SurfaceProjectileResult::Sink;
                            const float32 advance   = bSink ? kBounceLift : MathUtil::max( kBounceLift, pReaction->_penetrationDepth );
                            const float3  direction = projectile._velocity.normalized();
                            projectile._velocity    = projectile._velocity * pReaction->_speedScale;
                            projectile._damage *= pReaction->_speedScale;
                            projectile._position = hit._position + direction * advance;
                            projectile._travelled += advance;
                            if ( bRanged )
                                projectile._travelled = MathUtil::min( projectile._travelled, projectile._range );
                            if ( bSink )
                                projectile._fluidDrag = pReaction->_fluidDrag;
                            projectile.rememberHit( hit._other );
                            pushEvent( outListEvent, projectile, hit, ProjectileEvent::Type::Hit, pReaction );
                            // 뚫은 두께가 남은 선분보다 길거나 횟수를 다 쓰면 그 걸음은 뚫고 나온 자리에서 끝난다.
                            if ( ( to - projectile._position ).dot( direction ) <= 0.0f || ++surfaceHits >= kMaxSurfaceHits )
                                return;
                            hit = ProjectileHit{};
                            continue;
                        }
                    }
                    projectile._bAlive = SW_FALSE;
                    pushEvent( outListEvent, projectile, hit, ProjectileEvent::Type::Hit, pReaction );
                    return;
                }
                projectile._travelled = bRangeEnd ? projectile._range : projectile._travelled + float3::getDistance( projectile._position, to );
                projectile._position  = to;
                if ( bRangeEnd )
                    expire( projectile, outListEvent );
            }
        };
    } // namespace

    ProjectileState::ProjectileState()
        : _defID{}
        , _stuckLocal{}
        , _stuckObject{ 0 }
        , _fluidDrag{ 0.0f }
        , _density{ 0.0f }
        , _stuckAge{ 0.0f }
        , _stuckLifetime{}
        , _position{}
        , _previousPosition{}
        , _velocity{}
        , _damage{ 0.0f }
        , _age{ 0.0f }
        , _travelled{ 0.0f }
        , _lifetime{}
        , _range{ 0.0f }
        , _gravity{ 0.0f }
        , _drag{ 0.0f }
        , _turnRate{ 0.0f }
        , _radius{ 0.0f }
        , _blastRadius{ 0.0f }
        , _restitution{ 1.0f }
        , _id{ 0 }
        , _payload{ 0 }
        , _owner{}
        , _team{ constant::invalid_index::kInt32 }
        , _target{}
        , _pierceLeft{ 0 }
        , _bounceLeft{ 0 }
        , _listHitTarget{}
        , _bAlive{ SW_TRUE }
        , _bReflected{ SW_FALSE }
        , _bStuck{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool ProjectileState::hasHit( ProjectileTargetID other ) const
    {
        return other.isValid() && VectorUtil::contains( _listHitTarget, other );
    }

    void ProjectileState::rememberHit( ProjectileTargetID other )
    {
        if ( other.isValid() && hasHit( other ) == false )
            _listHitTarget.push_back( other );
    }

    void ProjectileState::clearHits()
    {
        _listHitTarget.clear();
    }

    ProjectileState ProjectileState::launch( const ResolvedShot& shot, const float3& origin, const float3& direction, float32 gravity )
    {
        ProjectileState projectile;
        projectile._defID            = shot._id;
        projectile._position         = origin;
        projectile._previousPosition = origin;
        projectile._velocity         = direction * shot._speed;
        projectile._damage           = shot._damage;
        projectile._lifetime         = shot._lifetime;
        projectile._range            = shot._range;
        projectile._gravity          = gravity * shot._gravityScale;
        projectile._drag             = shot._drag;
        projectile._turnRate         = MathUtil::toRadian( shot._homingRate );
        projectile._radius           = shot._radius;
        projectile._blastRadius      = shot._blastRadius;
        projectile._restitution      = shot._restitution;
        projectile._pierceLeft       = shot._pierceCount;
        projectile._bounceLeft       = shot._bounceCount;
        projectile._density          = shot._density;
        return projectile;
    }

    void ProjectileState::deflect( int32 team, float32 speedScale, float32 damageScale )
    {
        _velocity   = _velocity * -speedScale;
        _damage     = _damage * damageScale;
        _team       = team;
        _bReflected = SW_TRUE;
        _bStuck     = SW_FALSE;
        clearHits();
    }

    ProjectileSimulation::ProjectileSimulation()
        : _listProjectile{}
        , _listEventScratch{}
        , _planeNormal{}
        , _projectileIDAllocator{}
    {
    }

    optional<float3> ProjectileSimulation::predictImpact( const ProjectileState& projectile, Duration step, Duration horizon, const IProjectileWorld& world )
    {
        const float32 stepSeconds = step.toSecondsFloat32();
        if ( stepSeconds <= 0.0f )
            return nullopt;
        ProjectileState probe = projectile;
        probe._pierceLeft     = 0;
        probe._bounceLeft     = 0;
        ProjectileSimulation simulation;
        (void)simulation.spawn( probe );
        const float32 horizonSeconds = horizon.toSecondsFloat32();
        for ( int32 stepIndex = 0; static_cast<float32>( stepIndex ) * stepSeconds < horizonSeconds && simulation.getProjectiles().empty() == false; ++stepIndex )
        {
            for ( const ProjectileEvent& event : simulation.step( stepSeconds, world ) )
            {
                if ( event._type == ProjectileEvent::Type::Hit )
                    return event._hit._position;
            }
        }
        return nullopt;
    }

    void ProjectileSimulation::setPlaneNormal( const float3& normal )
    {
        _planeNormal = normal.normalizedOr( float3{}, ProjectileSimulationInternal::kTiny );
    }

    uint32 ProjectileSimulation::spawn( const ProjectileState& projectile )
    {
        ProjectileState& added = _listProjectile.emplace_back( projectile );
        added._id              = _projectileIDAllocator.allocate();
        added._bAlive          = SW_TRUE;
        added._velocity        = ProjectileSimulationInternal::constrain( added._velocity, _planeNormal );
        return added._id;
    }

    const vector<ProjectileEvent>& ProjectileSimulation::step( float32 deltaTime, const IProjectileWorld& world )
    {
        _listEventScratch.clear();
        if ( deltaTime <= 0.0f )
            return _listEventScratch;
        uint32 maxStuck = 0;
        for ( ProjectileState& projectile : _listProjectile )
        {
            if ( projectile._bAlive == SW_FALSE )
                continue;
            const size_t eventCount = _listEventScratch.size();
            ProjectileSimulationInternal::stepOne( projectile, deltaTime, _planeNormal, world, _listEventScratch );
            const bool bNewlyStuck = _listEventScratch.size() > eventCount && _listEventScratch.back()._result == SurfaceProjectileResult::Stick;
            if ( bNewlyStuck )
                maxStuck = _listEventScratch.back()._pReaction->_maxStuck;
        }
        if ( maxStuck > 0 )
            limitStuck( maxStuck );
        removeDead();
        return _listEventScratch;
    }

    void ProjectileSimulation::limitStuck( uint32 maxStuck )
    {
        while ( true )
        {
            uint32           stuckCount = 0;
            ProjectileState* pOldest    = nullptr;
            for ( ProjectileState& projectile : _listProjectile )
            {
                if ( projectile._bAlive == SW_FALSE || projectile._bStuck == SW_FALSE )
                    continue;
                ++stuckCount;
                if ( pOldest == nullptr || projectile._stuckAge > pOldest->_stuckAge )
                    pOldest = &projectile;
            }
            if ( stuckCount <= maxStuck )
                return;
            ProjectileSimulationInternal::expire( *pOldest, _listEventScratch );
        }
    }

    uint32 ProjectileSimulation::takeStuck( const float3& center, float32 radius, vector<ProjectileState>& outListProjectile )
    {
        outListProjectile.clear();
        for ( ProjectileState& projectile : _listProjectile )
        {
            const bool bStuck = projectile._bAlive == SW_TRUE && projectile._bStuck == SW_TRUE;
            if ( bStuck && float3::isWithinDistance( projectile._position, center, radius ) )
            {
                outListProjectile.push_back( projectile );
                projectile._bAlive = SW_FALSE;
            }
        }
        removeDead();
        return static_cast<uint32>( outListProjectile.size() );
    }

    uint32 ProjectileSimulation::takeFlying( const float3& center, float32 radius, uint32 maxCount, vector<ProjectileState>& outListProjectile )
    {
        outListProjectile.clear();
        for ( ProjectileState& projectile : _listProjectile )
        {
            const bool bFlying = projectile._bAlive == SW_TRUE && projectile._bStuck == SW_FALSE;
            const bool bRoom   = outListProjectile.size() < maxCount;
            const bool bInside = float3::isWithinDistance( projectile._position, center, radius );
            const bool bTake   = bFlying && bRoom;
            if ( bTake && bInside )
            {
                outListProjectile.push_back( projectile );
                projectile._bAlive = SW_FALSE;
            }
        }
        removeDead();
        return static_cast<uint32>( outListProjectile.size() );
    }

    void ProjectileSimulation::applyWorldOffset( const float3& delta )
    {
        for ( ProjectileState& projectile : _listProjectile )
        {
            projectile._position += delta;
            projectile._previousPosition += delta;
        }
    }

    void ProjectileSimulation::removeDead()
    {
        VectorUtil::removeIf( _listProjectile, []( const ProjectileState& projectile )
        { return projectile._bAlive == SW_FALSE; } );
    }

    void ProjectileSimulation::clear()
    {
        _listProjectile.clear();
    }

    void ProjectileSimulation::serializeState( StateIO& io )
    {
        // 쓰는 쪽이 끝냈지만 아직 빼지 않은 탄(`removeDead` 전)은 싣지 않는다 — 읽기는 살아 있는 탄만 받는다.
        uint32 projectileCount = 0;
        for ( const ProjectileState& projectile : _listProjectile )
        {
            projectileCount += projectile._bAlive == SW_TRUE ? 1u : 0u;
        }
        uint32 nextID = _projectileIDAllocator.getNextValue();
        io.value( nextID );
        if ( io.validate( nextID != 0 ) && io.isReading() ) // 0 은 무효 id 라 할당기가 받지 않는다
            _projectileIDAllocator.restore( nextID );
        // 탄마다 박힘 · 유체(40) + 이름(4) + 위치 · 속도(24) + 실수 10 개(40) + 수명 나노초(8) + id · 반응 번호(8) + 정수 5 개(20) + 맞힌 대상 수(4) + 깃발(1) 바이트(+ 맞힌 대상마다 4)
        io.serializeCount( static_cast<uint32>( StateOffsetFromEnd::kNameLength ), projectileCount );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            _listProjectile.clear();
            _listProjectile.resize( projectileCount );
        }
        // 탄은 `spawn` 이 오르는 id 로 뒤에 붙이고 `removeDead` 가 차례를 지켜 빼므로 목록의 id 는 늘 오름차순이다 — 겹치거나 거꾸로인 id 는 깨진 바이트다(id 로 찾는 쪽이 다른 탄을 집는다).
        uint32 previousID = 0;
        for ( ProjectileState& projectile : _listProjectile )
        {
            if ( io.isWriting() && projectile._bAlive == SW_FALSE )
                continue;
            ProjectileStateFlag flags = projectile._bAlive == SW_TRUE ? ProjectileStateFlag::Alive : ProjectileStateFlag::None;
            if ( projectile._bReflected == SW_TRUE )
                flags = EnumUtil::setFlag( flags, ProjectileStateFlag::Reflected );
            if ( projectile._bStuck == SW_TRUE )
                flags = EnumUtil::setFlag( flags, ProjectileStateFlag::Stuck );
            io.value( projectile._defID );
            io.value( projectile._stuckLocal );
            io.objectID( projectile._stuckObject );
            io.value( projectile._fluidDrag );
            io.value( projectile._density );
            io.value( projectile._stuckAge );
            io.value( projectile._stuckLifetime );
            io.value( projectile._position );
            io.value( projectile._velocity );
            io.value( projectile._damage );
            io.value( projectile._age );
            io.value( projectile._travelled );
            io.value( projectile._lifetime );
            io.value( projectile._range );
            io.value( projectile._gravity );
            io.value( projectile._drag );
            io.value( projectile._turnRate );
            io.value( projectile._radius );
            io.value( projectile._blastRadius );
            io.value( projectile._restitution );
            io.value( projectile._id );
            io.value( projectile._payload );
            io.value( projectile._owner._value );
            io.value( projectile._team );
            io.value( projectile._target._value );
            io.list( projectile._listHitTarget, sizeof( uint32 ), [&io]( ProjectileTargetID& target )
            {
                io.value( target._value );
                io.validate( target.isValid() ); // 겹침은 아래에서 본다
            } );
            io.value( projectile._pierceLeft );
            io.value( projectile._bounceLeft );
            io.valueAs<uint8>( flags );
            if ( io.isWriting() )
                continue;
            // 실수의 유한은 아카이브 읽기가 본다(`readFiniteFloats`).
            const bool bRange = 0.0f <= projectile._age && 0.0f <= projectile._travelled && Duration::zero() <= projectile._lifetime && 0.0f <= projectile._range &&
                                ( projectile._range <= 0.0f || projectile._travelled <= projectile._range ) && 0.0f <= projectile._drag && 0.0f <= projectile._turnRate &&
                                0.0f <= projectile._radius && 0.0f <= projectile._blastRadius && 0.0f <= projectile._restitution && projectile._restitution <= 1.0f &&
                                0.0f <= projectile._fluidDrag && 0.0f <= projectile._density && 0.0f <= projectile._stuckAge && Duration::zero() <= projectile._stuckLifetime;
            // 쓰는 때(걸음 사이)에는 끝난 탄이 빠져 있다 — 살아 있지 않은 탄은 깨진 바이트다.
            const bool bCounts = previousID < projectile._id && projectile._id < _projectileIDAllocator.getNextValue() && 0 <= projectile._pierceLeft && 0 <= projectile._bounceLeft &&
                                 VectorUtil::findDuplicate( projectile._listHitTarget ) == nullptr &&
                                 EnumUtil::hasAnyFlag( flags, ProjectileStateFlag::Alive ) && flags <= ProjectileStateFlag::All;
            if ( io.validate( bRange && bCounts ) == false )
                return;
            previousID                   = projectile._id;
            projectile._previousPosition = projectile._position;
            projectile._bAlive           = EnumUtil::hasAnyFlag( flags, ProjectileStateFlag::Alive ) ? SW_TRUE : SW_FALSE;
            projectile._bReflected       = EnumUtil::hasAnyFlag( flags, ProjectileStateFlag::Reflected ) ? SW_TRUE : SW_FALSE;
            projectile._bStuck           = EnumUtil::hasAnyFlag( flags, ProjectileStateFlag::Stuck ) ? SW_TRUE : SW_FALSE;
        }
    }

} // namespace sw

#include "ProjectileSimulation.cpp.gen.inl"
