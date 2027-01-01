#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallDef.h"

#include "Core/Math/MathUtil.h"
#include "Core/Time/Duration.h"

namespace sw
{
    namespace
    {
        /** @brief 바람도 면도 없는 하늘입니다. 겨눌 때 발사 속도를 미리 날려 본다. */
        class OpenAirWorld final : public IBallWorld
        {
        public:
            bool   tryFindContact( const float3& /*position*/, float32 /*radius*/, BallContact& /*outContact*/ ) const override { return false; }
            float3 getWind() const override { return float3{}; }
        };

        /** @struct BallDefInternal @brief 공 걸음의 조각과 그 상수입니다. */
        struct BallDefInternal
        {
            static constexpr float32 kMaxTravelRatio = 0.5f;        ///< 한 조각에 반지름의 이 비율보다 멀리 가지 않는다
            static constexpr float32 kGroundProbe    = 0.002f;      ///< 구르는 공이 땅에 붙어 있는지 이만큼 아래에서 본다(m)
            static constexpr float32 kGroundNormalY  = 0.5f;        ///< 구를 수 있는 땅의 가장 낮은 법선 높이(경사 60 도)
            static constexpr float32 kSlipShare      = 2.0f / 7.0f; ///< 속이 찬 공이 미끄러짐을 구름으로 바꿀 때 잃는 접선 속도의 몫
            static constexpr int32   kMaxContact     = 3;           ///< 한 조각에 푸는 면의 수(모서리 하나는 면 셋이다)
            static constexpr int32   kAimPass        = 6;           ///< 고쳐 겨누는 횟수. 저항이 거리의 절반을 먹어도 오차가 1 % 아래다
            static constexpr int32   kMaxFlightStep  = 1200;        ///< 겨누기가 날려 보는 가장 긴 비행(걸음)

            static float3 computeAcceleration( const BallState& state, const BallDef& def, const float3& wind )
            {
                const float3 airVelocity = state._velocity - wind;
                const float3 gravity{ 0.0f, -def._gravity, 0.0f };
                return gravity - airVelocity * ( def._drag * airVelocity.getLength() ) + state._spin.cross( airVelocity ) * def._spinLift;
            }

            /** @brief 면 @p contact 로 @p normalSpeed(음수)로 들어온 공을 되튕기거나 땅에 앉힙니다. */
            static void bounce( BallState& inoutState, const BallDef& def, const BallContact& contact, float32 normalSpeed )
            {
                const float3  tangent       = inoutState._velocity - contact._normal * normalSpeed;
                const float3  slip          = tangent + inoutState._spin.cross( contact._normal * -def._radius );
                const float3  rolledTangent = tangent - slip * ( contact._pSurface->_friction * kSlipShare );
                const float3  rollingSpin   = contact._normal.cross( rolledTangent ) * ( 1.0f / def._radius );
                const bool    bStaysDown    = -normalSpeed < def._bounceSpeed && contact._normal._y >= kGroundNormalY;
                const float32 returnSpeed   = bStaysDown ? 0.0f : -normalSpeed * contact._pSurface->_restitution;
                inoutState._velocity        = rolledTangent + contact._normal * returnSpeed;
                inoutState._spin            = float3::lerp( inoutState._spin, rollingSpin, contact._pSurface->_friction );
                if ( bStaysDown )
                    inoutState._phase = BallPhase::Rolling;
            }

            /** @brief 파고든 면을 밀어내고 되튕깁니다. 닿은 면이 있었으면 true 입니다. */
            static bool resolveContacts( BallState& inoutState, const BallDef& def, const IBallWorld& world )
            {
                bool        bTouched = false;
                BallContact contact;
                for ( int32 pass = 0; pass < kMaxContact && world.tryFindContact( inoutState._position, def._radius, contact ); ++pass )
                {
                    bTouched                  = true;
                    inoutState._position      = inoutState._position + contact._normal * contact._depth;
                    const float32 normalSpeed = inoutState._velocity.dot( contact._normal );
                    if ( normalSpeed < 0.0f )
                        bounce( inoutState, def, contact, normalSpeed );
                }
                return bTouched;
            }

            static bool advanceFlight( BallState& inoutState, const BallDef& def, const IBallWorld& world, float32 seconds )
            {
                // 가속을 자리에 반 걸음 먼저 넣는다. 저항이 없으면 걸음 길이와 무관하게 포물선 위다.
                const float3 acceleration = computeAcceleration( inoutState, def, world.getWind() );
                inoutState._position      = inoutState._position + ( inoutState._velocity + acceleration * ( seconds * 0.5f ) ) * seconds;
                inoutState._velocity      = inoutState._velocity + acceleration * seconds;
                inoutState._spin          = inoutState._spin * MathUtil::max( 0.0f, 1.0f - def._spinDecay * seconds );
                return resolveContacts( inoutState, def, world );
            }

            static bool advanceRolling( BallState& inoutState, const BallDef& def, const IBallWorld& world, float32 seconds )
            {
                // 아래로 조금 내려 보면 옆 벽보다 땅이 더 깊어 땅이 뽑힌다.
                const float3 probe = inoutState._position - float3::Up * kGroundProbe;
                BallContact  ground;
                const bool   bOnGround = world.tryFindContact( probe, def._radius, ground ) && ground._normal._y >= kGroundNormalY;
                if ( bOnGround == false )
                {
                    inoutState._phase = BallPhase::Flight;
                    return advanceFlight( inoutState, def, world, seconds );
                }
                inoutState._position = probe + ground._normal * ground._depth;

                const float3  gravity{ 0.0f, -def._gravity, 0.0f };
                const float3  slope       = gravity - ground._normal * gravity.dot( ground._normal );
                const float32 rollingDrag = ground._pSurface->_rollingDrag;
                float3        velocity    = inoutState._velocity - ground._normal * inoutState._velocity.dot( ground._normal ) + slope * seconds;
                velocity                  = float3::moveToward( velocity, float3{}, rollingDrag * seconds );
                if ( velocity.getLength() <= def._restSpeed && slope.getLength() <= rollingDrag )
                {
                    inoutState._velocity = float3{};
                    inoutState._spin     = float3{};
                    inoutState._phase    = BallPhase::Rest;
                    return false;
                }
                inoutState._velocity = velocity;
                inoutState._spin     = ground._normal.cross( velocity ) * ( 1.0f / def._radius );
                inoutState._position = inoutState._position + velocity * seconds;
                return resolveContacts( inoutState, def, world );
            }

            /** @brief 저항이 없을 때 꼭대기 높이 @p apexY 를 지나 @p to 에 떨어지는 속도입니다. */
            static float3 computeVacuumVelocity( const float3& from, const float3& to, float32 apexY, float32 gravity )
            {
                const float32 riseSpeed = MathUtil::sqrt( 2.0f * gravity * ( apexY - from._y ) );
                const float32 fallTime  = MathUtil::sqrt( 2.0f * ( apexY - to._y ) / gravity );
                const float32 seconds   = riseSpeed / gravity + fallTime;
                return ( to - from ).getHorizontal() * ( 1.0f / seconds ) + float3::Up * riseSpeed;
            }

            /** @brief @p state 를 하늘에 날려 내려오며 높이 @p targetY 를 지나는 자리입니다. */
            static float3 findLanding( BallState state, const BallDef& def, float32 targetY, StepSeconds stepTime )
            {
                const OpenAirWorld openAir;
                float3             previous = state._position;
                for ( int32 count = 0; count < kMaxFlightStep; ++count )
                {
                    previous = state._position;
                    (void)def.step( state, openAir, stepTime );
                    if ( state._velocity._y < 0.0f && state._position._y <= targetY )
                        break;
                }
                const float32 fall  = previous._y - state._position._y;
                const float32 ratio = fall > MathUtil::kEpsilon ? MathUtil::saturate( ( previous._y - targetY ) / fall ) : 1.0f;
                return float3::lerp( previous, state._position, ratio );
            }
        };
    } // namespace

    bool BallDef::step( BallState& inoutState, const IBallWorld& world, StepSeconds stepTime ) const
    {
        const float32 seconds      = stepTime.count();
        const float32 travel       = ( inoutState._velocity.getLength() + _gravity * seconds ) * seconds;
        const int32   pieceCount   = 1 + static_cast<int32>( travel / ( _radius * BallDefInternal::kMaxTravelRatio ) );
        const float32 pieceSeconds = seconds / static_cast<float32>( pieceCount );
        bool          bTouched     = false;
        for ( int32 piece = 0; piece < pieceCount; ++piece )
        {
            switch ( inoutState._phase )
            {
                case BallPhase::Flight:
                {
                    bTouched = BallDefInternal::advanceFlight( inoutState, *this, world, pieceSeconds ) || bTouched;
                    break;
                }
                case BallPhase::Rolling:
                {
                    bTouched = BallDefInternal::advanceRolling( inoutState, *this, world, pieceSeconds ) || bTouched;
                    break;
                }
                case BallPhase::Rest:
                case BallPhase::Held:
                case BallPhase::Count:
                {
                    return bTouched;
                }
            }
        }
        return bTouched;
    }

    void BallDef::predict( const BallState& state, const IBallWorld& world, StepSeconds stepTime, Duration horizon, vector<float3>& outListPosition ) const
    {
        outListPosition.clear();
        const int32 stepCount = static_cast<int32>( MathUtil::ceil( horizon.toSecondsFloat32() / stepTime.count() ) );
        BallState   ahead     = state;
        for ( int32 count = 0; count < stepCount; ++count )
        {
            if ( ahead._phase == BallPhase::Rest || ahead._phase == BallPhase::Held )
                return;
            (void)step( ahead, world, stepTime );
            outListPosition.push_back( ahead._position );
        }
    }

    bool BallOpening::isCrossedBy( const float3& from, const float3& to ) const
    {
        const float32 before = ( from - _center ).dot( _direction );
        const float32 after  = ( to - _center ).dot( _direction );
        if ( before >= 0.0f || after < 0.0f )
            return false;
        const float3  offset = float3::lerp( from, to, before / ( before - after ) ) - _center;
        const float32 across = offset.dot( _halfWidth ) / _halfWidth.getLengthSquared();
        const float32 up     = offset.dot( _halfHeight ) / _halfHeight.getLengthSquared();
        if ( _bRound == SW_TRUE )
            return across * across + up * up <= 1.0f;
        return MathUtil::abs( across ) <= 1.0f && MathUtil::abs( up ) <= 1.0f;
    }

    float3 BallDef::computeLaunchVelocity( const BallLaunchDesc& desc, StepSeconds stepTime ) const
    {
        const float32 apexY = MathUtil::max( desc._from._y, desc._to._y ) + desc._apexClearance;
        float3        aim   = desc._to;
        BallState     launched;
        launched._position = desc._from;
        launched._spin     = desc._spin;
        launched._phase    = BallPhase::Flight;
        for ( int32 pass = 0; pass < BallDefInternal::kAimPass; ++pass )
        {
            launched._velocity   = BallDefInternal::computeVacuumVelocity( desc._from, aim, apexY, _gravity );
            const float3 landing = BallDefInternal::findLanding( launched, *this, desc._to._y, stepTime );
            aim                  = aim + ( desc._to - landing ).getHorizontal();
        }
        return BallDefInternal::computeVacuumVelocity( desc._from, aim, apexY, _gravity );
    }

    float3 BallDef::computeTimedVelocity( const float3& from, const float3& to, const float3& spin, Duration flightTime, StepSeconds stepTime ) const
    {
        const OpenAirWorld openAir;
        const int32        stepCount = MathUtil::max( 1, MathUtil::roundToIntClamped<int32>( flightTime.toSecondsFloat32() / stepTime.count() ) );
        const float32      seconds   = static_cast<float32>( stepCount ) * stepTime.count();
        float3             velocity  = ( to - from ) * ( 1.0f / seconds ) + float3::Up * ( _gravity * seconds * 0.5f );
        for ( int32 pass = 0; pass < BallDefInternal::kAimPass; ++pass )
        {
            BallState launched;
            launched._position = from;
            launched._velocity = velocity;
            launched._spin     = spin;
            launched._phase    = BallPhase::Flight;
            for ( int32 count = 0; count < stepCount; ++count )
            {
                (void)step( launched, openAir, stepTime );
            }
            velocity = velocity + ( to - launched._position ) * ( 1.0f / seconds );
        }
        return velocity;
    }
} // namespace sw
