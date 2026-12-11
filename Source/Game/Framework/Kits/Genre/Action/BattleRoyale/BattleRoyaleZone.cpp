#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleZone.h"

#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/Countdown.h"

#include "Engine/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct BattleRoyaleZoneInternal
        {
            static constexpr float32 kMaxStageRemainingSeconds = 1000000000.0f; ///< 받은 남은 시간의 위 경계(다른 원 상태 칸의 `Max` 와 같다)

            static float32 computeDistance( const float2& lhs, const float2& rhs )
            {
                const float32 dx = lhs._x - rhs._x;
                const float32 dy = lhs._y - rhs._y;
                return MathUtil::sqrt( dx * dx + dy * dy );
            }

            /** @brief @p center 둘레의 반지름 @p radius 원판에서 고르게 뽑은 점을 반환합니다. */
            static float2 pickInDisk( GameRandom& random, const float2& center, float32 radius )
            {
                const float32 distance = radius * MathUtil::sqrt( random.nextFloat() );
                const float32 angle    = random.nextFloat() * MathUtil::kPi * 2.0f;
                return float2{ center._x + MathUtil::cos( angle ) * distance, center._y + MathUtil::sin( angle ) * distance };
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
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

    bool BattleRoyaleZone::initialize( const BattleRoyaleZoneDef& settings, float32 mapSize, uint32 seed, const IBrZoneTerrain& terrain )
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
        _center            = float2{ half, half };
        _radius            = _settings._startRadius > 0.0f ? _settings._startRadius : half * MathUtil::sqrt( 2.0f );
        _fromCenter        = _center;
        _fromRadius        = _radius;
        beginPhase( 0 );
        return true;
    }

    void BattleRoyaleZone::update( float32 deltaTime )
    {
        while ( deltaTime > 0.0f && _stage != BattleRoyaleZoneStage::Final )
        {
            // 이 단계에 남은 만큼만 흘려 늦음을 남기지 않는다. 남은 걸음은 다음 단계가 받는다.
            const float32 used = MathUtil::min( deltaTime, _stageRemaining.getRemaining() );
            (void)_stageRemaining.update( GameSeconds{ used } );
            deltaTime -= used;
            const BattleRoyaleZonePhaseDef* pPhase = findPhase();
            if ( _stage == BattleRoyaleZoneStage::Shrinking && pPhase != nullptr )
            {
                const float32 ratio = pPhase->_shrinkTimeSeconds > Duration::zero() ? _stageRemaining.getProgress( pPhase->_shrinkTimeSeconds ) : 1.0f;
                _center             = float2{ MathUtil::lerp( _fromCenter._x, _nextCenter._x, ratio ), MathUtil::lerp( _fromCenter._y, _nextCenter._y, ratio ) };
                _radius             = MathUtil::lerp( _fromRadius, _nextRadius, ratio );
            }
            if ( _stageRemaining.isActive() )
                break;
            if ( _stage == BattleRoyaleZoneStage::Waiting )
            {
                _stage = BattleRoyaleZoneStage::Shrinking;
                _stageRemaining.start( pPhase != nullptr ? pPhase->_shrinkTimeSeconds : Duration::zero() );
                _fromCenter = _center;
                _fromRadius = _radius;
                pushEvent( BattleRoyaleZoneEvent::Kind::ShrinkStarted );
                if ( _stageRemaining.isActive() == false )
                {
                    _center = _nextCenter;
                    _radius = _nextRadius;
                }
                continue;
            }
            // 다 줄었으면 다음 단계로 넘어간다.
            _center = _nextCenter;
            _radius = _nextRadius;
            beginPhase( _phaseIndex + 1 );
        }
    }

    bool BattleRoyaleZone::isInside( const float2& position ) const
    {
        return BattleRoyaleZoneInternal::computeDistance( position, _center ) <= _radius;
    }

    float32 BattleRoyaleZone::computeDistanceOutside( const float2& position ) const
    {
        return MathUtil::max( 0.0f, BattleRoyaleZoneInternal::computeDistance( position, _center ) - _radius );
    }

    float32 BattleRoyaleZone::computeDamagePerSecond( const float2& position ) const
    {
        if ( isInside( position ) )
            return 0.0f;
        if ( const BattleRoyaleZonePhaseDef* pPhase = findPhase() )
            return pPhase->_damagePerSecond;
        return _settings._listPhase.empty() ? 0.0f : _settings._listPhase.back()._damagePerSecond;
    }

    bool BattleRoyaleZone::pickPointInside( GameRandom& random, float2& outPosition ) const
    {
        for ( int32 attempt = 0; attempt < _settings._centerAttempts; ++attempt )
        {
            const float2 candidate = BattleRoyaleZoneInternal::pickInDisk( random, _center, _radius );
            if ( isCenterAllowed( candidate, 0.0f ) )
            {
                outPosition = candidate;
                return true;
            }
        }
        outPosition = _center;
        return false;
    }

    void BattleRoyaleZone::pollEvents( vector<BattleRoyaleZoneEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    bool BattleRoyaleZone::writeState( BitWriter& writer ) const
    {
        return ReplicatedLayout::writeFull( *this, writer );
    }

    bool BattleRoyaleZone::readState( BitReader& reader )
    {
        BattleRoyaleZone loaded = *this; // 단계 검사까지 지난 뒤에만 옮긴다
        if ( ReplicatedLayout::readFull( reader, loaded, nullptr ) != LayoutReadResult::Ok || loaded.isPhaseValid() == false )
            return false;
        *this = std::move( loaded );
        return true;
    }

    void BattleRoyaleZone::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 단계 검사는 `validateRead`, 알림 비우기는 `discardEventsAfterRead` 가 한다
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
        _phaseIndex = phaseIndex;
        if ( phaseIndex >= static_cast<int32>( _settings._listPhase.size() ) )
        {
            _stage = BattleRoyaleZoneStage::Final;
            _stageRemaining.clear();
            _nextCenter = _center;
            _nextRadius = _radius;
            pushEvent( BattleRoyaleZoneEvent::Kind::FinalZone );
            return;
        }
        const BattleRoyaleZonePhaseDef& phase = _settings._listPhase[static_cast<size_t>( phaseIndex )];
        _nextRadius                           = _radius * phase._radiusRatio;
        _nextCenter                           = _center;
        for ( int32 attempt = 0; attempt < _settings._centerAttempts; ++attempt )
        {
            const float2 candidate = BattleRoyaleZoneInternal::pickInDisk( _random, _center, _radius - _nextRadius );
            if ( isCenterAllowed( candidate, _nextRadius ) )
            {
                _nextCenter = candidate;
                break;
            }
        }
        _stage = BattleRoyaleZoneStage::Waiting;
        _stageRemaining.start( phase._waitTimeSeconds );
        pushEvent( BattleRoyaleZoneEvent::Kind::NextZoneRevealed );
    }

    bool BattleRoyaleZone::isPhaseValid() const
    {
        const int32 phaseCount = static_cast<int32>( _settings._listPhase.size() );
        // 음수 남은 시간은 `update` 의 시간을 늘린다. NaN 은 두 비교에 모두 거짓이라 걸리고, 무한대는 위 경계에 걸린다.
        const float32 remaining       = _stageRemaining._remaining;
        const bool    bRemainingValid = 0.0f <= remaining && remaining <= BattleRoyaleZoneInternal::kMaxStageRemainingSeconds;
        return bRemainingValid && _phaseIndex <= phaseCount && ( _stage == BattleRoyaleZoneStage::Final || _phaseIndex < phaseCount );
    }

    const BattleRoyaleZonePhaseDef* BattleRoyaleZone::findPhase() const
    {
        if ( _phaseIndex < 0 || _phaseIndex >= static_cast<int32>( _settings._listPhase.size() ) )
            return nullptr;
        return &_settings._listPhase[static_cast<size_t>( _phaseIndex )];
    }

    void BattleRoyaleZone::pushEvent( BattleRoyaleZoneEvent::Kind kind )
    {
        BattleRoyaleZoneEvent event;
        event._kind   = kind;
        event._phase  = _phaseIndex;
        event._center = _stage == BattleRoyaleZoneStage::Waiting ? _nextCenter : _center;
        event._radius = _stage == BattleRoyaleZoneStage::Waiting ? _nextRadius : _radius;
        _eventBuffer.push( event );
    }
} // namespace sw
