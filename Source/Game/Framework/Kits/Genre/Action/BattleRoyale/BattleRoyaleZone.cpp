#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleZone.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/Countdown.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct BattleRoyaleZoneInternal
        {
            static constexpr float32 kMaxStageRemainingSeconds = 1000000000.0f; ///< 받은 남은 시간의 위 경계(다른 원 상태 칸의 `Max` 와 같다)

            /** @brief @p center 둘레의 반지름 @p radius 원판에서 고르게 뽑은 점을 반환합니다. */
            static float2 pickInDisk( DeterministicRandom32& random, const float2& center, float32 radius )
            {
                const float32 distance = radius * MathUtil::sqrt( random.nextFloat() );
                const float32 angle    = random.nextFloat() * MathUtil::kPi * 2.0f;
                return float2{ center._x + MathUtil::cos( angle ) * distance, center._y + MathUtil::sin( angle ) * distance };
            }
        };
    } // namespace

    SW_SERIALIZE_POST_READ( sw::BattleRoyaleZone, BattleRoyaleZone, &BattleRoyaleZone::discardEventsAfterRead );

    BattleRoyaleZone::BattleRoyaleZone()
        : _settings{}
        , _eventBuffer{}
        , _pTerrain{ nullptr }
        , _mapSize{ 1.0f }
    {
    }

    void BattleRoyaleZone::validateRead( ValidationContext& context ) const
    {
        if ( isPhaseValid() == false )
            context.addError( "zone phase is not in the zone settings" );
    }

    void BattleRoyaleZone::discardEventsAfterRead( void* pZone )
    {
        static_cast<BattleRoyaleZone*>( pZone )->_eventBuffer.clear();
    }

    bool BattleRoyaleZone::initialize( const BattleRoyaleZoneDef& settings, float32 mapSize, uint32 seed, const IBattleRoyaleZoneQuery& terrain )
    {
        // 맵 크기가 1 미만이면 맞추지 않고 거절한다(카탈로그의 `_mapSize` 는 `Min = 1` 이다).
        if ( mapSize < 1.0f )
        {
            SW_LOG_ERROR_ID( "BattleRoyaleZone.BattleRoyaleZoneRefusedMapSize", "BattleRoyaleZone: refused map size %# - it must be at least 1", mapSize );
            return false;
        }
        _settings = settings;
        _pTerrain = &terrain;
        _mapSize  = mapSize;
        _random.setSeed( seed );
        _eventBuffer.clear();
        const float32 half = _mapSize * 0.5f;
        _state._center     = float2{ half, half };
        _state._radius     = _settings._startRadius > 0.0f ? _settings._startRadius : half * MathUtil::sqrt( 2.0f );
        _state._fromCenter = _state._center;
        _state._fromRadius = _state._radius;
        beginPhase( 0 );
        return true;
    }

    void BattleRoyaleZone::update( float32 deltaTime )
    {
        while ( deltaTime > 0.0f && _state._stage != BattleRoyaleZonePhase::Final )
        {
            // 이 단계에 남은 만큼만 흘려 늦음을 남기지 않는다. 남은 걸음은 다음 단계가 받는다.
            const float32 used = MathUtil::min( deltaTime, _state._stageRemaining.getRemaining() );
            (void)_state._stageRemaining.update( GameSeconds{ used } );
            deltaTime -= used;
            const BattleRoyaleZonePhaseDef* pPhase = findPhase();
            if ( _state._stage == BattleRoyaleZonePhase::Shrinking && pPhase != nullptr )
            {
                const float32 ratio = pPhase->_shrinkTime > Duration::zero() ? _state._stageRemaining.getProgress( pPhase->_shrinkTime ) : 1.0f;
                _state._center      = float2::lerp( _state._fromCenter, _state._nextCenter, ratio );
                _state._radius      = MathUtil::lerp( _state._fromRadius, _state._nextRadius, ratio );
            }
            if ( _state._stageRemaining.isActive() )
                break;
            if ( _state._stage == BattleRoyaleZonePhase::Waiting )
            {
                _state._stage = BattleRoyaleZonePhase::Shrinking;
                _state._stageRemaining.start( pPhase != nullptr ? pPhase->_shrinkTime : Duration::zero() );
                _state._fromCenter = _state._center;
                _state._fromRadius = _state._radius;
                pushEvent( BattleRoyaleZoneEvent::Kind::ShrinkStarted );
                if ( _state._stageRemaining.isActive() == false )
                {
                    _state._center = _state._nextCenter;
                    _state._radius = _state._nextRadius;
                }
                continue;
            }
            // 다 줄었으면 다음 단계로 넘어간다.
            _state._center = _state._nextCenter;
            _state._radius = _state._nextRadius;
            beginPhase( _state._phaseIndex + 1 );
        }
    }

    bool BattleRoyaleZone::isInside( const float2& position ) const
    {
        return float2::getDistance( position, _state._center ) <= _state._radius;
    }

    float32 BattleRoyaleZone::computeDistanceOutside( const float2& position ) const
    {
        return MathUtil::max( 0.0f, float2::getDistance( position, _state._center ) - _state._radius );
    }

    float32 BattleRoyaleZone::computeDamagePerSecond( const float2& position ) const
    {
        if ( isInside( position ) )
            return 0.0f;
        if ( const BattleRoyaleZonePhaseDef* pPhase = findPhase() )
            return pPhase->_damagePerSecond;
        return _settings._listPhase.empty() ? 0.0f : _settings._listPhase.back()._damagePerSecond;
    }

    bool BattleRoyaleZone::pickPointInside( DeterministicRandom32& random, float2& outPosition ) const
    {
        return pickAllowedCenter( random, _state._radius, 0.0f, outPosition );
    }

    bool BattleRoyaleZone::pickAllowedCenter( DeterministicRandom32& random, float32 diskRadius, float32 zoneRadius, float2& outPosition ) const
    {
        for ( int32 attempt = 0; attempt < _settings._centerAttempts; ++attempt )
        {
            const float2 candidate = BattleRoyaleZoneInternal::pickInDisk( random, _state._center, diskRadius );
            if ( isCenterAllowed( candidate, zoneRadius ) )
            {
                outPosition = candidate;
                return true;
            }
        }
        outPosition = _state._center;
        return false;
    }

    void BattleRoyaleZone::pollEvents( vector<BattleRoyaleZoneEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    bool BattleRoyaleZone::applyState( const BattleRoyaleZoneState& state )
    {
        const BattleRoyaleZoneState previous = std::exchange( _state, state );
        if ( isPhaseValid() )
            return true;
        _state = previous;
        return false;
    }

    bool BattleRoyaleZone::isCenterAllowed( const float2& center, float32 radius ) const
    {
        // 원이 맵 밖으로 나가지 않게 한다. 원이 맵보다 크면 중심이 맵 안에 있기만 하면 된다.
        const float32 margin            = MathUtil::min( radius, _mapSize * 0.5f );
        const bool    bCenterOutsideMap = center._x < margin || center._y < margin || center._x > _mapSize - margin || center._y > _mapSize - margin;
        if ( bCenterOutsideMap )
            return false;
        return _pTerrain->isZoneCenterAllowed( center );
    }

    void BattleRoyaleZone::beginPhase( int32 phaseIndex )
    {
        _state._phaseIndex = phaseIndex;
        if ( phaseIndex >= static_cast<int32>( _settings._listPhase.size() ) )
        {
            _state._stage = BattleRoyaleZonePhase::Final;
            _state._stageRemaining.clear();
            _state._nextCenter = _state._center;
            _state._nextRadius = _state._radius;
            pushEvent( BattleRoyaleZoneEvent::Kind::FinalZone );
            return;
        }
        const BattleRoyaleZonePhaseDef& phase = _settings._listPhase[static_cast<size_t>( phaseIndex )];
        _state._nextRadius                    = _state._radius * phase._radiusRatio;
        (void)pickAllowedCenter( _random, _state._radius - _state._nextRadius, _state._nextRadius, _state._nextCenter ); // 못 찾으면 지금 중심에 머문다
        _state._stage = BattleRoyaleZonePhase::Waiting;
        _state._stageRemaining.start( phase._waitTime );
        pushEvent( BattleRoyaleZoneEvent::Kind::NextZoneRevealed );
    }

    bool BattleRoyaleZone::isPhaseValid() const
    {
        const int32 phaseCount = static_cast<int32>( _settings._listPhase.size() );
        // 음수 남은 시간은 `update` 의 시간을 늘린다. NaN 은 두 비교에 모두 거짓이라 걸리고, 무한대는 위 경계에 걸린다.
        const float32 remaining       = _state._stageRemaining._remaining;
        const bool    bRemainingValid = 0.0f <= remaining && remaining <= BattleRoyaleZoneInternal::kMaxStageRemainingSeconds;
        return bRemainingValid && _state._phaseIndex <= phaseCount && ( _state._stage == BattleRoyaleZonePhase::Final || _state._phaseIndex < phaseCount );
    }

    const BattleRoyaleZonePhaseDef* BattleRoyaleZone::findPhase() const
    {
        return VectorUtil::findAt( _settings._listPhase, _state._phaseIndex );
    }

    void BattleRoyaleZone::pushEvent( BattleRoyaleZoneEvent::Kind kind )
    {
        BattleRoyaleZoneEvent event;
        event._kind   = kind;
        event._phase  = _state._phaseIndex;
        event._center = _state._stage == BattleRoyaleZonePhase::Waiting ? _state._nextCenter : _state._center;
        event._radius = _state._stage == BattleRoyaleZonePhase::Waiting ? _state._nextRadius : _state._radius;
        _eventBuffer.push( event );
    }
} // namespace sw
