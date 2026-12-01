#include "pch.h"

#include "GameFramework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"

#include "Core/Foundation/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/DeterministicMathUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Runtime/Character/Combat/Projectile/ResolvedShot.h"

namespace sw
{
    namespace
    {
        struct ProjectileSimulationInternal
        {
            static constexpr float32 kTiny          = 1.0e-5f;
            static constexpr float32 kBounceLift    = 1.0e-3f; ///< 튕긴 탄을 표면에서 띄우는 거리(같은 표면에 다시 닿지 않게)
            static constexpr uint8   kFlagAlive     = 1u;
            static constexpr uint8   kFlagReflected = 2u;

            /** @brief 꿰뚫은 대상 목록에 같은 번호가 두 번 없으면 true 입니다(`rememberHit` 은 겹쳐 넣지 않는다 — 겹치면 깨진 바이트다). */
            static bool hasNoDuplicate( const vector<ProjectileTargetID>& listTarget )
            {
                for ( size_t index = 1; index < listTarget.size(); ++index )
                {
                    if ( std::find( listTarget.begin(), listTarget.begin() + static_cast<ptrdiff_t>( index ), listTarget[index] ) != listTarget.begin() + static_cast<ptrdiff_t>( index ) )
                        return false;
                }
                return true;
            }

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
                const float32 angle    = DeterministicMathUtil::acos( cosAngle );
                if ( angle <= maxRadian || angle < kTiny )
                    return desired;
                const float32 sinAngle = DeterministicMathUtil::sin( angle );
                if ( sinAngle < kTiny )
                {
                    if ( planeNormal.getLengthSquared() <= 0.0f )
                        return direction;
                    // 평면 안에서 법선을 축으로 돈다: d' = d cos θ + (n × d) sin θ
                    const float3 side = planeNormal.cross( direction );
                    return ( direction * DeterministicMathUtil::cos( maxRadian ) + side * DeterministicMathUtil::sin( maxRadian ) ).normalizeOr( direction, kTiny );
                }
                const float32 ratio    = maxRadian / angle;
                const float32 fromPart = DeterministicMathUtil::sin( ( 1.0f - ratio ) * angle ) / sinAngle;
                const float32 toPart   = DeterministicMathUtil::sin( ratio * angle ) / sinAngle;
                return ( direction * fromPart + desired * toPart ).normalizeOr( direction, kTiny );
            }

            static void pushEvent( vector<ProjectileEvent>& outListEvent, const ProjectileState& projectile, const ProjectileHit& hit, ProjectileEvent::Kind kind )
            {
                ProjectileEvent event;
                event._projectile = projectile;
                event._hit        = hit;
                event._kind       = kind;
                outListEvent.push_back( event );
            }

            /** @brief 탄 하나를 한 걸음 진행합니다. */
            static void stepOne( ProjectileState& projectile, float32 deltaTime, const float3& planeNormal, const IProjectileWorld& world, vector<ProjectileEvent>& outListEvent )
            {
                projectile._previousPosition = projectile._position;
                projectile._age += deltaTime;
                // float32 누적기와 견주는 자리는 여기 하나다(같은 바이트면 같은 걸음에 끝난다).
                if ( projectile._lifetimeSeconds > Duration::zero() && projectile._age >= static_cast<float32>( projectile._lifetimeSeconds.toSeconds() ) )
                {
                    projectile._bAlive = SW_FALSE;
                    ProjectileHit none;
                    none._position = projectile._position;
                    pushEvent( outListEvent, projectile, none, ProjectileEvent::Kind::Expired );
                    return;
                }

                // 유도: 속력은 그대로 두고 방향만 꺾는다.
                float3 targetPoint{};
                if ( projectile._turnRate > 0.0f && world.findTargetPoint( projectile, targetPoint ) )
                {
                    const float32 speed = projectile.getSpeed();
                    if ( speed > kTiny )
                    {
                        const float3 direction = projectile._velocity / speed;
                        const float3 desired   = constrain( targetPoint - projectile._position, planeNormal ).normalizeOr( direction, kTiny );
                        projectile._velocity   = rotateToward( direction, desired, projectile._turnRate * deltaTime, planeNormal ) * speed;
                    }
                }
                if ( projectile._drag > 0.0f )
                    projectile._velocity = projectile._velocity * MathUtil::max( 0.0f, 1.0f - projectile._drag * deltaTime );
                projectile._velocity._y -= projectile._gravity * deltaTime;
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
                // 매번 관통 수가 줄어 끝난다. 튕김은 방향이 바뀌므로 그 걸음을 거기서 끝낸다(남은 길은 다음 걸음).
                ProjectileHit hit;
                while ( world.sweep( projectile, projectile._position, to, hit ) )
                {
                    projectile._travelled += float3::getDistance( projectile._position, hit._position );
                    projectile._position = hit._position;
                    const bool bBounce   = hit._kind == ProjectileHitKind::Surface && projectile._bounceLeft > 0;
                    if ( bBounce && hit._normal.getLengthSquared() <= kTiny )
                        SW_LOG_ERROR_ID( "Projectile.BounceNormalMissing", "Projectile '%#' hit a surface without a normal - it ends there instead of bouncing", projectile._defID.c_str() );
                    else if ( bBounce )
                    {
                        --projectile._bounceLeft;
                        projectile._velocity = constrain( float3::reflect( projectile._velocity, hit._normal ) * projectile._restitution, planeNormal );
                        projectile._position = hit._position + hit._normal * kBounceLift;
                        projectile.clearHits();
                        pushEvent( outListEvent, projectile, hit, ProjectileEvent::Kind::Bounced );
                        return;
                    }
                    if ( hit._kind == ProjectileHitKind::Target && projectile._pierceLeft > 0 )
                    {
                        --projectile._pierceLeft;
                        projectile.rememberHit( hit._other );
                        pushEvent( outListEvent, projectile, hit, ProjectileEvent::Kind::Hit );
                        hit = ProjectileHit{}; // 다음 답이 채우지 않은 칸(법선)을 이 답에서 물려받지 않는다
                        continue;
                    }
                    projectile._bAlive = SW_FALSE;
                    pushEvent( outListEvent, projectile, hit, ProjectileEvent::Kind::Hit );
                    return;
                }
                projectile._travelled = bRangeEnd ? projectile._range : projectile._travelled + float3::getDistance( projectile._position, to );
                projectile._position  = to;
                if ( bRangeEnd )
                {
                    projectile._bAlive = SW_FALSE;
                    ProjectileHit none;
                    none._position = projectile._position;
                    pushEvent( outListEvent, projectile, none, ProjectileEvent::Kind::Expired );
                }
            }
        };
    } // namespace

    ProjectileState::ProjectileState()
        : _defID{}
        , _position{}
        , _previousPosition{}
        , _velocity{}
        , _damage{ 0.0f }
        , _age{ 0.0f }
        , _travelled{ 0.0f }
        , _lifetimeSeconds{}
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
        , _reserved{ 0 }
    {
    }

    bool ProjectileState::hasHit( ProjectileTargetID other ) const
    {
        return other.isValid() && std::find( _listHitTarget.begin(), _listHitTarget.end(), other ) != _listHitTarget.end();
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
        projectile._defID            = shot._projectileID;
        projectile._position         = origin;
        projectile._previousPosition = origin;
        projectile._velocity         = direction * shot._speed;
        projectile._damage           = shot._damage;
        projectile._lifetimeSeconds  = shot._lifetimeSeconds;
        projectile._range            = shot._range;
        projectile._gravity          = gravity * shot._gravityScale;
        projectile._drag             = shot._drag;
        projectile._turnRate         = MathUtil::toRadian( shot._homingRate );
        projectile._radius           = shot._radius;
        projectile._blastRadius      = shot._blastRadius;
        projectile._restitution      = shot._restitution;
        projectile._pierceLeft       = shot._pierceCount;
        projectile._bounceLeft       = shot._bounceCount;
        return projectile;
    }

    void ProjectileState::deflect( int32 team, float32 speedScale, float32 damageScale )
    {
        _velocity   = _velocity * -speedScale;
        _damage     = _damage * damageScale;
        _team       = team;
        _bReflected = SW_TRUE;
        clearHits();
    }

    ProjectileSimulation::ProjectileSimulation()
        : _listProjectile{}
        , _listEventScratch{}
        , _planeNormal{}
        , _projectileIDAllocator{}
    {
    }

    void ProjectileSimulation::setPlaneNormal( const float3& normal )
    {
        _planeNormal = normal.normalizeOr( float3{}, ProjectileSimulationInternal::kTiny );
    }

    uint32 ProjectileSimulation::spawn( const ProjectileState& projectile )
    {
        ProjectileState added = projectile;
        added._id             = _projectileIDAllocator.allocate();
        added._bAlive         = SW_TRUE;
        added._velocity       = ProjectileSimulationInternal::constrain( added._velocity, _planeNormal );
        _listProjectile.push_back( added );
        return added._id;
    }

    const vector<ProjectileEvent>& ProjectileSimulation::step( float32 deltaTime, const IProjectileWorld& world )
    {
        _listEventScratch.clear();
        if ( deltaTime <= 0.0f )
            return _listEventScratch;
        for ( ProjectileState& projectile : _listProjectile )
        {
            if ( projectile._bAlive == SW_TRUE )
                ProjectileSimulationInternal::stepOne( projectile, deltaTime, _planeNormal, world, _listEventScratch );
        }
        removeDead();
        return _listEventScratch;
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
        size_t writeIndex = 0;
        for ( size_t readIndex = 0; readIndex < _listProjectile.size(); ++readIndex )
        {
            if ( _listProjectile[readIndex]._bAlive == SW_TRUE )
                _listProjectile[writeIndex++] = _listProjectile[readIndex];
        }
        _listProjectile.resize( writeIndex );
    }

    void ProjectileSimulation::clear()
    {
        _listProjectile.clear();
    }

    void ProjectileSimulation::serializeState( StateIO& io )
    {
        using Internal = ProjectileSimulationInternal;
        // 쓰는 쪽이 끝냈지만 아직 빼지 않은 탄(`removeDead` 전)은 싣지 않는다 — 읽기는 살아 있는 탄만 받는다.
        uint32 projectileCount = 0;
        for ( const ProjectileState& projectile : _listProjectile )
        {
            projectileCount += projectile._bAlive == SW_TRUE ? 1u : 0u;
        }
        uint32 nextID = _projectileIDAllocator.getNextValue();
        io.value( nextID );
        if ( io.check( nextID != 0 ) && io.isReading() ) // 0 은 무효 id 라 할당기가 받지 않는다
            _projectileIDAllocator.restore( nextID );
        // 탄마다 이름(4) + 위치 · 속도(24) + 실수 10 개(40) + 수명 나노초(8) + id · 반응 번호(8) + 정수 5 개(20) + 맞힌 대상 수(4) + 깃발(1) 바이트(+ 맞힌 대상마다 4)
        io.count( static_cast<uint32>( StateOffsetFromEnd::kNameLength ), projectileCount );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            _listProjectile.clear();
            _listProjectile.resize( projectileCount );
        }
        for ( ProjectileState& projectile : _listProjectile )
        {
            if ( io.isWriting() && projectile._bAlive == SW_FALSE )
                continue;
            uint8 flags = static_cast<uint8>( ( projectile._bAlive == SW_TRUE ? Internal::kFlagAlive : 0u ) | ( projectile._bReflected == SW_TRUE ? Internal::kFlagReflected : 0u ) );
            io.value( projectile._defID );
            io.value( projectile._position );
            io.value( projectile._velocity );
            io.value( projectile._damage );
            io.value( projectile._age );
            io.value( projectile._travelled );
            int64 lifetimeNanoseconds = projectile._lifetimeSeconds.toNanoseconds();
            io.value( lifetimeNanoseconds );
            projectile._lifetimeSeconds = Duration::fromNanoseconds( lifetimeNanoseconds );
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
                io.check( target.isValid() ); // 겹침은 아래에서 본다
            } );
            io.value( projectile._pierceLeft );
            io.value( projectile._bounceLeft );
            io.value( flags );
            if ( io.isWriting() )
                continue;
            // 실수의 유한은 아카이브 읽기가 본다(`readFiniteFloats`).
            const bool bRange = 0.0f <= projectile._age && 0.0f <= projectile._travelled && Duration::zero() <= projectile._lifetimeSeconds && 0.0f <= projectile._range &&
                                ( projectile._range <= 0.0f || projectile._travelled <= projectile._range ) && 0.0f <= projectile._drag && 0.0f <= projectile._turnRate &&
                                0.0f <= projectile._radius && 0.0f <= projectile._blastRadius && 0.0f <= projectile._restitution && projectile._restitution <= 1.0f;
            // 쓰는 때(걸음 사이)에는 끝난 탄이 빠져 있다 — 살아 있지 않은 탄은 깨진 바이트다.
            const bool bCounts = 0 < projectile._id && projectile._id < _projectileIDAllocator.getNextValue() && 0 <= projectile._pierceLeft && 0 <= projectile._bounceLeft &&
                                 Internal::hasNoDuplicate( projectile._listHitTarget ) &&
                                 ( flags & Internal::kFlagAlive ) != 0u && flags <= ( Internal::kFlagAlive | Internal::kFlagReflected );
            if ( io.check( bRange && bCounts ) == false )
                return;
            projectile._previousPosition = projectile._position;
            projectile._bAlive           = ( flags & Internal::kFlagAlive ) != 0u ? SW_TRUE : SW_FALSE;
            projectile._bReflected       = ( flags & Internal::kFlagReflected ) != 0u ? SW_TRUE : SW_FALSE;
        }
    }

} // namespace sw
