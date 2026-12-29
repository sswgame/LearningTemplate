#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterTraversalDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"

namespace sw
{
    namespace
    {
        struct CharacterTraversalDefInternal
        {
            /** @brief 벽으로 보는 법선의 위 성분 상한 · 디딜 면으로 보는 하한입니다. */
            static constexpr float32 kMaxWallNormalY  = 0.3f;
            static constexpr float32 kMinFloorNormalY = 0.7f;
            /** @brief 몸에서 벽을 더 뻗어 찾는 거리입니다. */
            static constexpr float32 kWallReach = 0.5f;
            /** @brief 고정점은 손보다 이만큼은 높아야 합니다(발밑 바닥에 걸지 않는다). */
            static constexpr float32 kMinAnchorRise   = 1.0f;
            static constexpr float32 kMinRopeLength   = 2.0f;
            static constexpr float32 kZipStopDistance = 1.0f;
            static constexpr float32 kZipExitRatio    = 0.5f;
            /** @brief 조준 보조 — 조준선에서 위 · 좌우로 벌려 가며 고정점을 찾습니다(rad). */
            static constexpr float32 kArrAimPitch[]       = { 0.0f, 0.35f, 0.7f };
            static constexpr float32 kArrAimYaw[]         = { 0.0f, -0.26f, 0.26f };
            static constexpr float32 kMaxAimPitch         = 1.4f;
            static constexpr float32 kStickSpeed          = 0.5f;
            static constexpr float32 kHeadOnDot           = 0.7f;
            static constexpr float32 kMoveInput           = 0.5f;
            static constexpr float32 kWallRunMinRatio     = 0.6f;
            static constexpr float32 kWallRunMaxFall      = 2.0f;
            static constexpr float32 kWallJumpCarry       = 0.6f;
            static constexpr float32 kHangDrop            = 0.35f;
            static constexpr float32 kHangSpeed           = 4.0f;
            static constexpr float32 kVaultSpeedRatio     = 1.1f;
            static constexpr float32 kVaultTimeRatio      = 0.7f;
            static constexpr float32 kVaultDistance       = 1.0f;
            static constexpr float32 kMantleExitSpeed     = 2.0f;
            static constexpr float32 kSlideExitSpeed      = 2.0f;
            static constexpr float32 kAscendingSpeed      = 0.5f; ///< 이보다 빨리 오르면 접지 표시가 남아도 공중이다
            static constexpr float32 kRailSide            = 0.35f;
            static constexpr float32 kRailProbe           = 0.8f;
            static constexpr float32 kRailDrop            = 0.25f;
            static constexpr float32 kSkylineReach        = 2.0f; ///< 손 아래 탐침에서 머리 위 레일까지 닿는 거리
            static constexpr float32 kWobbleRate          = 3.1f;
            static constexpr float32 kWobbleStrength      = 1.8f; ///< 조작이 없으면 약 1 초 안에 떨어진다
            static constexpr float32 kBalanceControl      = 2.0f;
            static constexpr float32 kGrindFrictionRatio  = 0.3f;
            static constexpr float32 kGrindMinSpeed       = 2.0f;
            static constexpr float32 kFallenDrag          = 6.0f;
            static constexpr float32 kSkydiveResponse     = 4.0f;
            static constexpr float32 kPitchLiftRange      = 0.5f;
            static constexpr float32 kMaxLiftGravityRatio = 3.0f;
            /** @brief 손 높이의 절반(가슴) · 시간의 절반에 씁니다. */
            static constexpr float32 kHalf = 0.5f;
            /** @brief 난간 찾기의 여유 — 내려 쏘는 점을 벽 안으로 넣는 깊이와 손 높이 아래 허용치입니다. */
            static constexpr float32 kLedgeMargin            = 0.2f;
            static constexpr float32 kArrivedDistanceSquared = 0.01f;
            static constexpr float32 kMantleDepth            = 0.25f;
            static constexpr float32 kMantleRise             = 0.05f;
            static constexpr float32 kGroundProbeRise        = 0.5f;
            static constexpr float32 kGroundProbeLength      = 1.0f;
            static constexpr float32 kRailProbeRise          = 0.3f;
            static constexpr float32 kVaultProbeHeight       = 0.5f;
            static constexpr float32 kVaultClearance         = 0.15f;
            static constexpr float32 kVaultDepth             = 0.3f;
            static constexpr float32 kVaultInset             = 0.1f;
            /** @brief 손 · 발 접점의 간격과 높이입니다(m). */
            static constexpr float32 kLedgeHandSpread  = 0.25f;
            static constexpr float32 kWallOffset       = 0.35f;
            static constexpr float32 kWallHandSpread   = 0.3f;
            static constexpr float32 kWallFootRise     = 0.2f;
            static constexpr float32 kWallFootSpread   = 0.15f;
            static constexpr float32 kRopeGripDistance = 0.5f;
            static constexpr float32 kRopeHandSpread   = 0.05f;
            static constexpr float32 kBarRise          = 0.5f;
            static constexpr float32 kBarHandSpread    = 0.35f;

            /** @brief 한 걸음의 인자 묶음입니다. */
            struct Context
            {
                const CharacterTraversalDef&         _tuning;
                const CharacterTraversalDef::IWorld& _world;
                const CharacterTraversalDef::Input&  _input;
                const CharacterTraversalDef::Body&   _body;
                CharacterTraversalState&             _state;
                CharacterTraversalDef::Output&       _output;
                float32                              _deltaTime;
            };

            static float3 makeUp( float32 height ) { return float3{ 0.0f, height, 0.0f }; }
            /** @brief 벽 · 모서리를 더듬는 광선이 나가는 가슴 자리(손 높이의 절반)입니다. */
            static float3 makeChest( const Context& context ) { return context._body._position + makeUp( context._tuning._handHeight * kHalf ); }

            static void drive( Context& context, const float3& velocity )
            {
                context._state._velocity  = velocity;
                context._output._velocity = velocity;
                context._output._bDrive   = true;
            }

            static void face( Context& context, const float3& direction )
            {
                if ( direction.getHorizontal().getLengthSquared() <= MathUtil::kEpsilon )
                    return;
                context._output._facingYaw = OrientationUtil::computeYaw( direction );
                context._output._bFaceYaw  = true;
            }

            /** @brief 방식을 끝내고 @p velocity 를 몸에 넘깁니다 — 컨트롤러가 그 값을 공중 관성 · 수직 속도로 이어 갑니다. */
            static void leave( Context& context, const float3& velocity, Duration cooldown )
            {
                context._state.release( cooldown );
                drive( context, velocity );
            }

            static bool tryWall( const Context& context, const float3& origin, const float3& direction, float32 distance, CharacterTraversalDef::IWorld::Hit& outHit )
            {
                return context._world.tryRaycast( origin, direction, distance, outHit ) && MathUtil::abs( outHit._normal._y ) <= kMaxWallNormalY;
            }

            static bool tryGround( const Context& context, const float3& origin, float32 distance, CharacterTraversalDef::IWorld::Hit& outHit )
            {
                return context._world.tryRaycast( origin, float3{ 0.0f, -1.0f, 0.0f }, distance, outHit ) && outHit._normal._y >= kMinFloorNormalY;
            }

            /** @brief 앞 벽 위의 모서리를 찾습니다. 높이는 발에서 손 높이 ~ `_ledgeReach` 입니다. */
            static bool tryLedge( const Context& context, float32 yaw, float32 wallDistance, float3& outLedge )
            {
                const CharacterTraversalDef&       tuning = context._tuning;
                const float3                       above  = context._body._position + makeUp( tuning._ledgeReach + kLedgeMargin ) + OrientationUtil::computeForward( yaw ) * ( wallDistance + kLedgeMargin );
                CharacterTraversalDef::IWorld::Hit top;
                if ( tryGround( context, above, tuning._ledgeReach, top ) == false )
                    return false;
                const float32 height = top._point._y - context._body._position._y;
                if ( height < tuning._handHeight - kLedgeMargin || tuning._ledgeReach < height )
                    return false;
                outLedge = top._point - OrientationUtil::computeForward( yaw ) * kLedgeMargin; // 광선은 면 안쪽을 짚는다 — 모서리로 당긴다
                return true;
            }

            /** @brief 벽 속으로 향하는 수평 속도 몫을 지웁니다. */
            static float3 clipAgainstWall( const Context& context, const float3& velocity )
            {
                const float3  flat  = velocity.getHorizontal();
                const float32 speed = flat.getLength();
                if ( speed <= MathUtil::kEpsilon )
                    return velocity;
                CharacterTraversalDef::IWorld::Hit hit;
                const float3                       chest = makeChest( context );
                const float32                      reach = context._body._radius + speed * context._deltaTime;
                if ( tryWall( context, chest, flat * ( 1.0f / speed ), reach, hit ) == false )
                    return velocity;
                const float32 into = MathUtil::min( 0.0f, velocity.dot( hit._normal ) );
                return velocity - hit._normal * into;
            }

            static bool tryAnchor( const Context& context, float3& outAnchor )
            {
                const CharacterTraversalDef& tuning = context._tuning;
                const float3                 origin = context._body._position + makeUp( tuning._handHeight );
                const float32                aimYaw = tuning._bAimAlongFacing ? context._body._facingYaw : context._input._yaw;
                for ( const float32 pitchOffset : kArrAimPitch )
                {
                    for ( const float32 yawOffset : kArrAimYaw )
                    {
                        const float32                      pitch = MathUtil::clamp( context._input._pitch + pitchOffset, -kMaxAimPitch, kMaxAimPitch );
                        const float32                      yaw   = aimYaw + yawOffset;
                        const float3                       aim   = OrientationUtil::computeLookDirection( yaw, pitch );
                        CharacterTraversalDef::IWorld::Hit hit;
                        if ( context._world.tryRaycast( origin, aim, tuning._ropeRange, hit ) && hit._point._y >= origin._y + kMinAnchorRise )
                        {
                            outAnchor = hit._point;
                            return true;
                        }
                    }
                }
                return false;
            }

            /** @brief 머리 위의 좁은 보(레일)인지 — 가운데는 닿고 @p railDirection 의 양옆은 비거나 훨씬 높습니다. */
            static bool tryOverheadRail( const Context& context, const float3& railDirection, float3& outPoint )
            {
                const float3                       origin = context._body._position + makeUp( context._tuning._handHeight - kRailProbeRise );
                const float3                       up{ 0.0f, 1.0f, 0.0f };
                CharacterTraversalDef::IWorld::Hit middle;
                if ( context._world.tryRaycast( origin, up, kSkylineReach, middle ) == false || middle._normal._y > -kMinFloorNormalY )
                    return false;
                const float3 side{ railDirection._z * kRailSide, 0.0f, -railDirection._x * kRailSide };
                for ( const float32 sign : { -1.0f, 1.0f } )
                {
                    CharacterTraversalDef::IWorld::Hit edge;
                    if ( context._world.tryRaycast( origin + side * sign, up, kSkylineReach, edge ) && edge._point._y < middle._point._y + kRailDrop )
                        return false;
                }
                outPoint = middle._point;
                return true;
            }

            /** @brief 로프 단추가 눌렸고 머리 위에 레일이 있으면 매달립니다. 레일 방향은 몸의 앞 · 옆 가운데 보가 뻗은 쪽입니다. */
            static bool tryStartSkyline( Context& context )
            {
                if ( context._tuning._bSkyline == false || context._input._bRopePressed == false )
                    return false;
                const float32 yaw = context._body._facingYaw;
                for ( const float3& direction : { OrientationUtil::computeForward( yaw ), OrientationUtil::computeRight( yaw ) } )
                {
                    float3 point{};
                    if ( tryOverheadRail( context, direction, point ) == false )
                        continue;
                    const float3 velocity = ( context._state._mode == TraversalMode::None ? context._body._velocity : context._state._velocity ).getHorizontal();
                    context._state.enter( TraversalMode::Skyline );
                    context._state._anchor   = point;
                    context._state._normal   = velocity.dot( direction ) < 0.0f ? direction * -1.0f : direction;
                    context._state._velocity = velocity;
                    return true;
                }
                return false;
            }

            static void stepSkyline( Context& context )
            {
                const CharacterTraversalDef&        tuning    = context._tuning;
                const CharacterTraversalDef::Input& input     = context._input;
                CharacterTraversalState&            state     = context._state;
                const float3                        direction = state._normal;
                float32                             speed     = state._velocity.getHorizontal().dot( direction );
                if ( MathUtil::abs( input._localMove._y ) > kMoveInput )
                    speed += input._localMove._y * tuning._skylineAcceleration * context._deltaTime;
                speed                 = MathUtil::clamp( speed, -tuning._skylineSpeed, tuning._skylineSpeed );
                const float3 velocity = direction * speed;
                if ( input._bJumpPressed )
                {
                    context._output._bConsumedJump = true;
                    leave( context, velocity + makeUp( tuning._releaseBoost ), tuning._releaseCooldown );
                    return;
                }
                float3 point{};
                if ( input._bRopePressed || tryOverheadRail( context, direction, point ) == false )
                {
                    leave( context, velocity, tuning._releaseCooldown );
                    return;
                }
                state._anchor        = point;
                const float32 rise   = ( point._y - tuning._handHeight - context._body._position._y ) / context._deltaTime;
                float3        motion = velocity;
                motion._y            = MathUtil::clamp( rise, -kHangSpeed, kHangSpeed );
                drive( context, motion );
                face( context, direction );
            }

            static bool tryStartRope( Context& context )
            {
                if ( tryStartSkyline( context ) )
                    return true;
                const CharacterTraversalDef::Input& input = context._input;
                if ( input._bRopePressed == false && input._bZipPressed == false )
                    return false;
                float3 anchor{};
                if ( tryAnchor( context, anchor ) == false )
                    return false;
                const float3 velocity = context._state._mode == TraversalMode::None ? context._body._velocity : context._state._velocity;
                context._state.enter( input._bZipPressed ? TraversalMode::Zip : TraversalMode::Swing );
                context._state._anchor   = anchor;
                context._state._velocity = velocity;
                context._state._length   = ( anchor - context._body._position - makeUp( context._tuning._handHeight ) ).getLength();
                return true;
            }

            static void stepSwing( Context& context )
            {
                const CharacterTraversalDef&        tuning   = context._tuning;
                const CharacterTraversalDef::Input& input    = context._input;
                CharacterTraversalState&            state    = context._state;
                float3                              velocity = state._velocity;
                const bool                          bJump    = input._bJumpPressed;
                if ( input._bRopeHeld == false || bJump )
                {
                    if ( bJump )
                    {
                        velocity._y                    = MathUtil::max( velocity._y, 0.0f ) + tuning._releaseBoost;
                        context._output._bConsumedJump = true;
                    }
                    leave( context, velocity, tuning._releaseCooldown );
                    return;
                }
                const float3 pivot = context._body._position + makeUp( tuning._handHeight );
                velocity._y -= context._body._gravity * context._deltaTime;
                velocity += input._worldMove.getHorizontal() * ( tuning._swingAcceleration * context._deltaTime );
                state._length          = MathUtil::clamp( state._length - input._worldMove._y * tuning._reelSpeed * context._deltaTime, kMinRopeLength, MathUtil::max( kMinRopeLength, tuning._ropeRange ) );
                float3        next     = pivot + velocity * context._deltaTime;
                const float3  offset   = next - state._anchor;
                const float32 distance = offset.getLength();
                if ( distance > state._length )
                {
                    next     = state._anchor + offset * ( state._length / distance );
                    velocity = ( next - pivot ) * ( 1.0f / context._deltaTime );
                }
                velocity = clipAgainstWall( context, velocity );
                drive( context, velocity );
                face( context, velocity );
            }

            static void stepZip( Context& context )
            {
                const CharacterTraversalDef& tuning   = context._tuning;
                CharacterTraversalState&     state    = context._state;
                const float3                 to       = state._anchor - context._body._position - makeUp( tuning._handHeight );
                const float32                distance = to.getLength();
                if ( context._input._bJumpPressed )
                {
                    context._output._bConsumedJump = true;
                    leave( context, state._velocity + makeUp( tuning._releaseBoost ), tuning._releaseCooldown );
                    return;
                }
                if ( distance <= kZipStopDistance )
                {
                    // 세키로의 갈고리: 고정점 바로 위가 설 수 있는 턱(지붕 · 들보 · 가지)이면 그 위로 올라선다. 아니면(높은 벽 · 두꺼운 천장) 절반 속도로 놓는다
                    float3 ledge{};
                    if ( tryZipLedge( context, to, ledge ) )
                        startMantle( context, TraversalMode::Mantle, ledge );
                    else
                        leave( context, state._velocity * kZipExitRatio, tuning._releaseCooldown );
                    return;
                }
                const float3 velocity = to * ( MathUtil::min( tuning._zipSpeed, distance / context._deltaTime ) / distance );
                drive( context, velocity );
                face( context, velocity );
            }

            static void startMantle( Context& context, TraversalMode mode, const float3& target )
            {
                context._state.enter( mode );
                context._state._anchor = target;
            }

            /** @brief 당겨 붙기가 닿은 고정점 위 `_zipLedgeReach` 안에 설 수 있는 윗면이 있으면 그 자리입니다. 광선은 고정점에서 가던 쪽으로 조금 들어간 곳을 위에서 내려 쏩니다. */
            static bool tryZipLedge( const Context& context, const float3& toAnchor, float3& outLedge )
            {
                const float32 reach = context._tuning._zipLedgeReach;
                if ( reach <= 0.0f )
                    return false;
                const float3                       flat   = toAnchor.getHorizontal();
                const float32                      length = flat.getLength();
                const float3                       inward = length > MathUtil::kEpsilon ? flat * ( kLedgeMargin / length ) : float3{};
                const float3                       above  = context._state._anchor + inward + makeUp( reach );
                CharacterTraversalDef::IWorld::Hit top;
                if ( tryGround( context, above, reach + kLedgeMargin, top ) == false )
                    return false;
                outLedge = top._point;
                return true;
            }

            static void stepMantle( Context& context )
            {
                CharacterTraversalState& state    = context._state;
                const bool               bVault   = state._mode == TraversalMode::Vault;
                const float32            duration = context._tuning._mantleTime * ( bVault ? kVaultTimeRatio : 1.0f );
                const float3             to       = state._anchor - context._body._position;
                if ( state._elapsed >= duration || to.getLengthSquared() <= kArrivedDistanceSquared )
                {
                    leave( context, OrientationUtil::computeForward( context._body._facingYaw ) * kMantleExitSpeed, context._tuning._releaseCooldown );
                    return;
                }
                // 앞 절반은 위로만(모서리를 걸치지 않게), 뒤 절반은 목표로.
                const float32 half = duration * kHalf;
                if ( state._elapsed < half && to._y > 0.0f )
                    drive( context, makeUp( to._y / MathUtil::max( context._deltaTime, half - state._elapsed + context._deltaTime ) ) );
                else
                    drive( context, to * ( 1.0f / MathUtil::max( context._deltaTime, duration - state._elapsed + context._deltaTime ) ) );
            }

            static void stepLedge( Context& context )
            {
                const CharacterTraversalDef& tuning = context._tuning;
                CharacterTraversalState&     state  = context._state;
                face( context, state._normal * -1.0f );
                const float32 forward = context._input._localMove._y;
                if ( context._input._bJumpPressed || forward > kMoveInput )
                {
                    context._output._bConsumedJump = true;
                    startMantle( context, TraversalMode::Mantle, state._anchor - state._normal * ( context._body._radius + kMantleDepth ) + makeUp( kMantleRise ) );
                    drive( context, float3{} );
                    return;
                }
                if ( forward < -kMoveInput )
                {
                    leave( context, float3{}, tuning._releaseCooldown );
                    return;
                }
                const float3  hang     = state._anchor + state._normal * context._body._radius - makeUp( tuning._handHeight + kHangDrop );
                float3        velocity = ( hang - context._body._position ) * ( 1.0f / context._deltaTime );
                const float32 speed    = velocity.getLength();
                if ( speed > kHangSpeed )
                    velocity = velocity * ( kHangSpeed / speed );
                drive( context, velocity );
            }

            static void stepWallRun( Context& context )
            {
                const CharacterTraversalDef&       tuning = context._tuning;
                CharacterTraversalState&           state  = context._state;
                const float3                       chest  = makeChest( context );
                CharacterTraversalDef::IWorld::Hit wall;
                const bool                         bWall   = tryWall( context, chest, state._normal * -1.0f, context._body._radius + kWallReach, wall );
                const float3                       flat    = state._velocity.getHorizontal();
                const float3                       along   = flat - state._normal * flat.dot( state._normal );
                const float32                      speed   = along.getLength();
                const float3                       tangent = speed > MathUtil::kEpsilon ? along * ( 1.0f / speed ) : OrientationUtil::computeForward( context._body._facingYaw );
                if ( context._input._bJumpPressed )
                {
                    context._output._bConsumedJump = true;
                    const float3 jump              = state._normal * tuning._wallJumpSpeed + tangent * ( speed * kWallJumpCarry ) + makeUp( context._body._jumpSpeed );
                    leave( context, jump, tuning._releaseCooldown );
                    return;
                }
                state._staminaSpent += context._deltaTime;
                const bool bSpent   = state._elapsed >= tuning._wallRunTime || state._staminaSpent >= tuning._stamina;
                const bool bOffWall = bWall == false || context._body._bGrounded;
                if ( bOffWall || bSpent )
                {
                    leave( context, state._velocity, tuning._releaseCooldown );
                    return;
                }
                state._normal   = wall._normal;
                float3 velocity = tangent * MathUtil::max( tuning._wallRunSpeed, speed ) - state._normal * kStickSpeed;
                velocity._y     = MathUtil::max( state._velocity._y - context._body._gravity * tuning._wallRunGravityScale * context._deltaTime, -kWallRunMaxFall );
                drive( context, velocity );
                face( context, tangent );
            }

            static void stepWallClimb( Context& context )
            {
                const CharacterTraversalDef&       tuning = context._tuning;
                CharacterTraversalState&           state  = context._state;
                const float32                      yaw    = OrientationUtil::computeYaw( state._normal * -1.0f );
                const float3                       chest  = makeChest( context );
                CharacterTraversalDef::IWorld::Hit wall;
                const bool                         bWall = tryWall( context, chest, state._normal * -1.0f, context._body._radius + kWallReach, wall );
                if ( context._input._bJumpPressed )
                {
                    context._output._bConsumedJump = true;
                    leave( context, state._normal * tuning._wallJumpSpeed + makeUp( context._body._jumpSpeed ), tuning._releaseCooldown );
                    return;
                }
                state._staminaSpent += context._deltaTime;
                const float32 climb        = context._input._localMove._y;
                const float32 wallDistance = bWall ? wall._distance : context._body._radius;
                float3        ledge{};
                if ( climb > 0.0f && tryLedge( context, yaw, wallDistance, ledge ) )
                {
                    state.enter( TraversalMode::LedgeHang );
                    state._anchor = ledge;
                    drive( context, float3{} );
                    return;
                }
                const bool bSteppedDown = context._body._bGrounded && climb < 0.0f;
                const bool bReleased    = bWall == false || bSteppedDown;
                if ( bReleased || state._staminaSpent >= tuning._stamina )
                {
                    leave( context, float3{}, tuning._releaseCooldown );
                    return;
                }
                state._normal   = wall._normal;
                float3 velocity = OrientationUtil::computeRight( yaw ) * ( context._input._localMove._x * tuning._wallClimbSpeed ) - state._normal * kStickSpeed;
                velocity._y     = climb * tuning._wallClimbSpeed;
                drive( context, velocity );
                face( context, state._normal * -1.0f );
            }

            /** @brief 발밑 면을 따라가는 속도입니다 — 경사 가속을 더하고 수직 몫은 면에 붙입니다. */
            static float3 applySlope( const Context& context, const float3& velocity, const float3& normal, float32 slopeScale )
            {
                const float3 gravity{ 0.0f, -context._body._gravity, 0.0f };
                const float3 pull = gravity - normal * gravity.dot( normal );
                return velocity.getHorizontal() + pull.getHorizontal() * ( slopeScale * context._deltaTime );
            }

            static float32 computeFollowSpeed( const float3& velocity, const float3& normal )
            {
                return -( normal._x * velocity._x + normal._z * velocity._z ) / MathUtil::max( normal._y, kMinFloorNormalY ) - kStickSpeed;
            }

            static float3 readGroundNormal( const Context& context, hashed_string& outSurface )
            {
                CharacterTraversalDef::IWorld::Hit ground;
                if ( tryGround( context, context._body._position + makeUp( kGroundProbeRise ), kGroundProbeLength, ground ) == false )
                    return float3{ 0.0f, 1.0f, 0.0f };
                outSurface = ground._surface;
                return ground._normal;
            }

            /** @brief 딛은 땅이 미끄럼 재질이고 충분히 가파르면 그 마찰 배율을 냅니다. */
            [[nodiscard]] static bool tryGetSlipFriction( const CharacterTraversalDef& tuning, const float3& normal, const hashed_string& surface, float32& outScale )
            {
                if ( normal._y > MathUtil::cos( tuning._slipSlopeAngle ) )
                    return false;
                for ( const SurfaceGripDef& grip : tuning._listSlipSurface )
                {
                    if ( grip._surface == surface )
                    {
                        outScale = grip._frictionScale;
                        return true;
                    }
                }
                return false;
            }

            static float3 slowDown( const float3& velocity, float32 amount )
            {
                const float32 speed = velocity.getLength();
                if ( speed <= amount )
                    return float3{};
                return velocity * ( ( speed - amount ) / speed );
            }

            static void stepSlide( Context& context )
            {
                const CharacterTraversalDef& tuning = context._tuning;
                hashed_string                surface{};
                const float3                 normal = readGroundNormal( context, surface );
                float32                      slipScale{ 1.0f };
                const bool                   bOnSlip  = tryGetSlipFriction( tuning, normal, surface, slipScale );
                const float32                drag     = tuning._slideFriction * slipScale * context._body._friction * context._deltaTime;
                const float3                 slowed   = slowDown( context._state._velocity.getHorizontal(), drag );
                float3                       velocity = applySlope( context, slowed, normal, 1.0f );
                velocity                              = clipAgainstWall( context, velocity );
                if ( context._input._bJumpPressed )
                {
                    context._output._bConsumedJump = true;
                    velocity                       = velocity * tuning._longJumpBoost;
                    velocity._y                    = context._body._jumpSpeed;
                    leave( context, velocity, Duration::zero() );
                    return;
                }
                // 비탈 위의 미끄럼 재질은 단추를 놓거나 느려도 이어진다(막 시작해 속도가 0 일 때도)
                const bool bStopped = bOnSlip == false && ( context._input._bSlideHeld == false || velocity.getLength() < kSlideExitSpeed );
                if ( bStopped || context._body._bGrounded == false )
                {
                    leave( context, velocity, Duration::zero() );
                    return;
                }
                face( context, velocity );
                velocity._y = computeFollowSpeed( velocity, normal );
                drive( context, velocity );
            }

            static void fall( Context& context, const float3& velocity )
            {
                context._state.enter( TraversalMode::Fallen );
                context._state._airTime = 0.0f;
                drive( context, velocity );
            }

            /** @brief 발밑이 좁은 턱(레일)인지 — 가운데는 닿고 양옆은 비거나 훨씬 낮습니다. */
            static bool tryRail( const Context& context, float32 yaw, float32& outTop )
            {
                const float3                       origin = context._body._position + makeUp( kRailProbeRise );
                CharacterTraversalDef::IWorld::Hit middle;
                if ( tryGround( context, origin, kRailProbe, middle ) == false )
                    return false;
                const float3 side = OrientationUtil::computeRight( yaw ) * kRailSide;
                for ( const float32 sign : { -1.0f, 1.0f } )
                {
                    CharacterTraversalDef::IWorld::Hit edge;
                    if ( tryGround( context, origin + side * sign, kRailProbe, edge ) && edge._point._y > middle._point._y - kRailDrop )
                        return false;
                }
                outTop = middle._point._y;
                return true;
            }

            static void stepRide( Context& context )
            {
                const RideGearDef&                  gear  = context._tuning.getRideGear( context._state._gearIndex );
                const CharacterTraversalDef::Input& input = context._input;
                CharacterTraversalState&            state = context._state;
                if ( input._bRidePressed )
                {
                    leave( context, state._velocity.getHorizontal(), Duration::zero() );
                    return;
                }
                const float32 steer = input._localMove._x;
                // 오르막을 타는 속도도 위를 향한다. 접지 표시가 남은 동안 공중으로 보는 것은 뛴 뒤(`_airTime` > 0)뿐이다.
                const bool bJumpRising = state._airTime > 0.0f && state._velocity._y > kAscendingSpeed;
                const bool bAirborne   = context._body._bGrounded == false || bJumpRising;
                float3     velocity    = state._velocity;
                if ( bAirborne )
                {
                    state._airTime += context._deltaTime;
                    state._trickSpin += steer * gear._spinRate * context._deltaTime;
                    velocity._y -= context._body._gravity * context._deltaTime;
                    velocity                  = clipAgainstWall( context, velocity );
                    const float32 heading     = velocity.getHorizontal().getLengthSquared() > MathUtil::kEpsilon ? OrientationUtil::computeYaw( velocity ) : context._body._facingYaw;
                    float32       top         = 0.0f;
                    const bool    bDescending = gear._bCanGrind && velocity._y <= 0.0f;
                    if ( bDescending && tryRail( context, heading, top ) )
                    {
                        state.enter( TraversalMode::Grind );
                        state._airTime = 0.0f;
                    }
                    drive( context, velocity );
                    context._output._facingYaw = MathUtil::wrapAngle( heading + state._trickSpin );
                    context._output._bFaceYaw  = true;
                    return;
                }
                if ( state._airTime > 0.0f )
                {
                    // 착지: 보드가 진행 방향(앞이든 뒤든)에서 너무 벗어났거나 너무 세게 내리면 넘어진다.
                    const float32 turned = MathUtil::abs( MathUtil::wrapAngle( state._trickSpin ) );
                    const float32 off    = MathUtil::min( turned, MathUtil::kPi - turned );
                    if ( off > gear._landingTolerance || -state._velocity._y > gear._fallImpactSpeed )
                    {
                        fall( context, velocity.getHorizontal() );
                        return;
                    }
                    if ( MathUtil::abs( state._trickSpin ) >= MathUtil::kPi - gear._landingTolerance )
                        ++state._trickCount;
                    state._trickSpin = 0.0f;
                    state._airTime   = 0.0f;
                }
                hashed_string surface{};
                const float3  normal  = readGroundNormal( context, surface );
                state._normal         = normal;
                const float32 yaw     = MathUtil::wrapAngle( context._body._facingYaw + steer * gear._turnRate * context._deltaTime );
                const float3  heading = OrientationUtil::computeForward( yaw );
                float32       speed   = velocity.getHorizontal().dot( heading );
                const float3  lateral = ( velocity.getHorizontal() - heading * speed ) * MathUtil::max( 0.0f, 1.0f - gear._gripRate * context._deltaTime );
                const float32 drag    = gear._friction * gear.computeSurfaceFriction( surface ) * context._body._friction * context._deltaTime;
                speed                 = speed > 0.0f ? MathUtil::max( 0.0f, speed - drag ) : MathUtil::min( 0.0f, speed + drag );
                if ( input._localMove._y > kMoveInput && speed < gear._pushSpeed )
                    speed = MathUtil::min( gear._pushSpeed, speed + gear._pushAcceleration * context._deltaTime );
                else if ( input._localMove._y < -kMoveInput )
                    speed = MathUtil::max( 0.0f, speed - gear._brakeDeceleration * context._deltaTime );
                velocity             = applySlope( context, heading * speed + lateral, normal, gear._slopeScale );
                const float32 planar = velocity.getLength();
                if ( planar > gear._maxSpeed )
                    velocity = velocity * ( gear._maxSpeed / planar );
                CharacterTraversalDef::IWorld::Hit wall;
                const float3                       chest = makeChest( context );
                if ( planar > gear._fallImpactSpeed && tryWall( context, chest, heading, context._body._radius + planar * context._deltaTime, wall ) )
                {
                    fall( context, float3{} );
                    return;
                }
                if ( input._bJumpPressed )
                {
                    context._output._bConsumedJump = true;
                    velocity._y                    = gear._jumpSpeed;
                    state._airTime                 = context._deltaTime;
                }
                else
                {
                    velocity._y = computeFollowSpeed( velocity, normal );
                }
                drive( context, velocity );
                context._output._facingYaw = yaw;
                context._output._bFaceYaw  = true;
            }

            static void stepGrind( Context& context )
            {
                const RideGearDef&       gear     = context._tuning.getRideGear( context._state._gearIndex );
                CharacterTraversalState& state    = context._state;
                const float3             flat     = state._velocity.getHorizontal();
                const float32            speed    = flat.getLength();
                const float32            yaw      = speed > MathUtil::kEpsilon ? OrientationUtil::computeYaw( flat ) : context._body._facingYaw;
                float3                   velocity = OrientationUtil::computeForward( yaw ) * MathUtil::max( kGrindMinSpeed, speed - gear._friction * kGrindFrictionRatio * context._deltaTime );
                state._balance += ( MathUtil::sin( state._elapsed * kWobbleRate ) * kWobbleStrength - context._input._localMove._x * kBalanceControl ) * context._deltaTime;
                if ( MathUtil::abs( state._balance ) > 1.0f )
                {
                    fall( context, velocity );
                    return;
                }
                float32    top   = 0.0f;
                const bool bRail = tryRail( context, yaw, top );
                const bool bHop  = context._input._bJumpPressed;
                if ( bRail == false || bHop )
                {
                    velocity._y                    = bHop ? gear._jumpSpeed : 0.0f;
                    context._output._bConsumedJump = bHop;
                    state.enter( TraversalMode::Ride );
                    state._airTime = context._deltaTime;
                }
                else
                {
                    velocity._y = ( top - context._body._position._y ) / context._deltaTime;
                }
                drive( context, velocity );
                face( context, velocity );
            }

            static void stepFallen( Context& context )
            {
                const float3 velocity = context._state._velocity;
                float3       next     = velocity.getHorizontal() * MathUtil::max( 0.0f, 1.0f - kFallenDrag * context._deltaTime );
                next._y               = context._body._bGrounded ? -kStickSpeed : velocity._y - context._body._gravity * context._deltaTime;
                if ( context._state._elapsed >= context._tuning._fallenTime )
                {
                    leave( context, next.getHorizontal(), Duration::zero() );
                    return;
                }
                drive( context, next );
            }

            static float32 measureHeight( const Context& context )
            {
                CharacterTraversalDef::IWorld::Hit ground;
                const float32                      range = context._tuning._skydive._autoOpenHeight + 1.0f;
                return tryGround( context, context._body._position, range, ground ) ? ground._distance : range;
            }

            static void stepSkydive( Context& context )
            {
                const CharacterTraversalDef& tuning = context._tuning;
                CharacterTraversalState&     state  = context._state;
                if ( context._body._bGrounded )
                {
                    leave( context, state._velocity.getHorizontal(), Duration::zero() );
                    return;
                }
                const bool bFreeFall = state._mode == TraversalMode::FreeFall;
                const bool bJump     = context._input._bJumpPressed;
                if ( bFreeFall )
                {
                    const bool bAutoOpen = tuning._bParachute && measureHeight( context ) <= tuning._skydive._autoOpenHeight;
                    if ( bJump || bAutoOpen )
                    {
                        context._output._bConsumedJump = bJump;
                        state.enter( tuning._bParachute ? TraversalMode::Parachute : TraversalMode::Glide );
                        drive( context, state._velocity );
                        return;
                    }
                }
                else if ( bJump )
                {
                    context._output._bConsumedJump = true;
                    state.enter( TraversalMode::FreeFall );
                    drive( context, state._velocity );
                    return;
                }
                const float2 steer{ context._input._worldMove._x, context._input._worldMove._z };
                const float3 target   = SkydiveBody::computeVelocity( tuning._skydive, steer, bFreeFall ? SkydivePhase::FreeFall : SkydivePhase::Parachute );
                float3       velocity = float3::lerp( state._velocity, target + context._body._wind, MathUtil::saturate( kSkydiveResponse * context._deltaTime ) );
                velocity              = clipAgainstWall( context, velocity );
                drive( context, velocity );
                face( context, velocity );
            }

            static void stepGlide( Context& context )
            {
                const CharacterTraversalDef& tuning   = context._tuning;
                CharacterTraversalState&     state    = context._state;
                const bool                   bJump    = context._input._bJumpPressed;
                const bool                   bUpdraft = context._body._wind._y > 0.0f;
                if ( bUpdraft == false )
                    state._staminaSpent += context._deltaTime;
                const bool bEnded = context._body._bGrounded || bJump;
                if ( bEnded || state._staminaSpent >= tuning._stamina )
                {
                    context._output._bConsumedJump = bJump;
                    leave( context, state._velocity, tuning._releaseCooldown );
                    return;
                }
                const float32 turn     = context._input._localMove._x * tuning._glideAero._turnRate * context._deltaTime;
                const float32 sinTurn  = MathUtil::sin( turn );
                const float32 cosTurn  = MathUtil::cos( turn );
                const float3  velocity = float3{ state._velocity._x * cosTurn + state._velocity._z * sinTurn, state._velocity._y, -state._velocity._x * sinTurn + state._velocity._z * cosTurn };
                const float3  air      = velocity - context._body._wind;
                const float32 lift     = 1.0f - context._input._localMove._y * kPitchLiftRange;
                float3        next     = air + tuning._glideAero.computeAcceleration( air, lift, context._body._gravity ) * context._deltaTime + context._body._wind;
                next                   = clipAgainstWall( context, next );
                drive( context, next );
                face( context, next );
            }

            /** @brief 공중에서 시작할 수 있는 것: 난간 → 벽 타기 → 벽 달리기 → 펴기 → 자유 낙하. */
            static void startAirborne( Context& context )
            {
                const CharacterTraversalDef&        tuning   = context._tuning;
                const CharacterTraversalDef::Input& input    = context._input;
                CharacterTraversalState&            state    = context._state;
                const float3&                       velocity = context._body._velocity;
                const float32                       yaw      = context._body._facingYaw;
                const float3                        chest    = makeChest( context );
                const bool                          bGrab    = tuning._bParkour && state._releaseLeft <= 0.0f && state._staminaSpent < tuning._stamina;
                CharacterTraversalDef::IWorld::Hit  wall;
                if ( bGrab && tryWall( context, chest, OrientationUtil::computeForward( yaw ), context._body._radius + kWallReach, wall ) )
                {
                    float3 ledge{};
                    if ( velocity._y <= 0.0f && tryLedge( context, yaw, wall._distance, ledge ) )
                    {
                        state.enter( TraversalMode::LedgeHang );
                        state._anchor = ledge;
                        state._normal = wall._normal;
                        drive( context, float3{} );
                        return;
                    }
                    if ( input._localMove._y > kMoveInput && -OrientationUtil::computeForward( yaw ).dot( wall._normal ) >= kHeadOnDot )
                    {
                        state.enter( TraversalMode::WallClimb );
                        state._normal = wall._normal;
                        drive( context, float3{} );
                        return;
                    }
                }
                const float32 speed     = velocity.getHorizontal().getLength();
                const bool    bRunInput = bGrab && input._localMove._y > kMoveInput;
                if ( bRunInput && speed >= tuning._wallRunSpeed * kWallRunMinRatio )
                {
                    const float3 right = OrientationUtil::computeRight( yaw );
                    for ( const float32 sign : { -1.0f, 1.0f } )
                    {
                        if ( tryWall( context, chest, right * sign, context._body._radius + kWallReach, wall ) )
                        {
                            state.enter( TraversalMode::WallRun );
                            state._normal   = wall._normal;
                            state._velocity = float3{ velocity._x, MathUtil::max( velocity._y, 0.0f ), velocity._z };
                            drive( context, state._velocity );
                            return;
                        }
                    }
                }
                const bool bCanOpen = tuning._bParachute || ( tuning._bGlide && state._staminaSpent < tuning._stamina );
                if ( bCanOpen && input._bJumpPressed )
                {
                    context._output._bConsumedJump = true;
                    state.enter( tuning._bParachute ? TraversalMode::Parachute : TraversalMode::Glide );
                    float3 start = velocity;
                    if ( state._mode == TraversalMode::Glide && speed < tuning._glideAero._stallSpeed )
                        start = OrientationUtil::computeForward( yaw ) * tuning._glideAero._stallSpeed + makeUp( velocity._y );
                    drive( context, start );
                    return;
                }
                if ( bCanOpen && -velocity._y >= tuning._freeFallEnterSpeed )
                {
                    state.enter( TraversalMode::FreeFall );
                    drive( context, velocity );
                }
            }

            static void startGrounded( Context& context )
            {
                const CharacterTraversalDef&        tuning = context._tuning;
                const CharacterTraversalDef::Input& input  = context._input;
                CharacterTraversalState&            state  = context._state;
                const float3                        flat   = context._body._velocity.getHorizontal();
                const float32                       speed  = flat.getLength();
                if ( input._bRidePressed )
                {
                    state.enter( TraversalMode::Ride );
                    state._velocity   = flat;
                    state._trickCount = 0;
                    drive( context, flat );
                    return;
                }
                if ( tuning._listSlipSurface.empty() == false )
                {
                    hashed_string surface{};
                    const float3  normal = readGroundNormal( context, surface );
                    float32       slipScale{ 1.0f };
                    if ( tryGetSlipFriction( tuning, normal, surface, slipScale ) )
                    {
                        state.enter( TraversalMode::Slide );
                        drive( context, flat );
                        return;
                    }
                }
                if ( tuning._bParkour == false )
                    return;
                if ( input._bSlideHeld && speed >= tuning._slideEnterSpeed )
                {
                    state.enter( TraversalMode::Slide );
                    drive( context, flat );
                    return;
                }
                if ( input._localMove._y <= kMoveInput || speed < context._body._walkSpeed * kVaultSpeedRatio )
                    return;
                const float3                       forward = OrientationUtil::computeForward( context._body._facingYaw );
                CharacterTraversalDef::IWorld::Hit low;
                if ( tryWall( context, context._body._position + makeUp( kVaultProbeHeight ), forward, context._body._radius + kVaultDistance, low ) == false )
                    return;
                CharacterTraversalDef::IWorld::Hit high;
                if ( tryWall( context, context._body._position + makeUp( tuning._vaultHeight + kVaultClearance ), forward, low._distance + kVaultDepth, high ) )
                    return;
                CharacterTraversalDef::IWorld::Hit top;
                const float3                       above = context._body._position + makeUp( tuning._vaultHeight + kVaultClearance ) + forward * ( low._distance + kVaultInset );
                if ( tryGround( context, above, tuning._vaultHeight, top ) == false )
                    return;
                startMantle( context, TraversalMode::Vault, top._point + forward * kVaultDistance + makeUp( kVaultClearance ) );
                drive( context, flat );
            }
        };
    } // namespace

    float3 AeroDef::computeAcceleration( const float3& airVelocity, float32 liftScale, float32 gravity ) const
    {
        float3        acceleration{ 0.0f, -gravity, 0.0f };
        const float32 speed = airVelocity.getLength();
        if ( speed <= MathUtil::kEpsilon )
            return acceleration;
        const float3  direction = airVelocity * ( 1.0f / speed );
        const float3  upward    = float3{ 0.0f, 1.0f, 0.0f } - direction * direction._y;
        const float32 length    = upward.getLength();
        if ( length > MathUtil::kEpsilon )
            acceleration += upward * ( computeLiftAcceleration( speed, liftScale, gravity ) / length );
        acceleration += direction * ( -_dragCoefficient * speed * speed );
        return acceleration;
    }

    float32 AeroDef::computeLiftAcceleration( float32 speed, float32 liftScale, float32 gravity ) const
    {
        const float32 stall = _stallSpeed > 0.0f ? MathUtil::saturate( speed / _stallSpeed ) : 1.0f;
        return MathUtil::min( _liftCoefficient * speed * speed * liftScale * stall, gravity * CharacterTraversalDefInternal::kMaxLiftGravityRatio );
    }

    const hashed_string& TraversalContacts::getLeftHandTarget()
    {
        static const hashed_string kName( "TraversalHandL" );
        return kName;
    }

    void TraversalContacts::applyTo( PoseModifierComponent& modifier ) const
    {
        static const hashed_string kRightHandTarget( "TraversalHandR" );
        static const hashed_string kLeftFootTarget( "TraversalFootL" );
        static const hashed_string kRightFootTarget( "TraversalFootR" );
        modifier.setTargetPoint( getLeftHandTarget(), _leftHand, _bHands );
        modifier.setTargetPoint( kRightHandTarget, _rightHand, _bHands );
        modifier.setTargetPoint( kLeftFootTarget, _leftFoot, _bFeet );
        modifier.setTargetPoint( kRightFootTarget, _rightFoot, _bFeet );
    }

    float32 RideGearDef::computeSurfaceFriction( const hashed_string& surface ) const
    {
        const SurfaceGripDef* const pGrip = VectorUtil::findBy<&SurfaceGripDef::_surface>( _listSurfaceGrip, surface );
        return pGrip != nullptr ? pGrip->_frictionScale : 1.0f;
    }

    void CharacterTraversalState::enter( TraversalMode mode )
    {
        _mode      = mode;
        _elapsed   = 0.0f;
        _balance   = 0.0f;
        _trickSpin = 0.0f;
    }

    void CharacterTraversalState::release( Duration cooldown )
    {
        enter( TraversalMode::None );
        _releaseLeft = cooldown.toSecondsFloat32();
        _airTime     = 0.0f;
    }

    bool CharacterTraversalState::isHolding() const
    {
        switch ( _mode )
        {
#define SW_TRAVERSAL_MODE_HOLDING( id, bHolding ) \
    case TraversalMode::id:                       \
        return bHolding;
            SW_TRAVERSAL_MODE_LIST( SW_TRAVERSAL_MODE_HOLDING ) // NOLINT(bugprone-branch-clone): 목록 매크로가 낸 갈래다 — 칸 값이 같은 줄이 이웃한다
#undef SW_TRAVERSAL_MODE_HOLDING
        }
        return false; // 열거 밖 값
    }

    const RideGearDef& CharacterTraversalDef::getRideGear( int32 index ) const
    {
        const bool bListed = 0 < index && index < getRideGearCount();
        return bListed ? _listRideGear[static_cast<size_t>( index - 1 )] : _rideGear;
    }

    CharacterTraversalDef::Output CharacterTraversalDef::step( const IWorld& world, const Input& input, const Body& body, CharacterTraversalState& inoutState,
                                                               float32 deltaTime ) const
    {
        using Internal = CharacterTraversalDefInternal;
        Output output;
        output._facingYaw = body._facingYaw;
        if ( deltaTime <= 0.0f )
            return output;
        Internal::Context context{ *this, world, input, body, inoutState, output, deltaTime };
        inoutState._releaseLeft = MathUtil::max( 0.0f, inoutState._releaseLeft - deltaTime );
        inoutState._elapsed += deltaTime;
        if ( input._bGearPressed && inoutState._mode == TraversalMode::None )
            inoutState._gearIndex = ( inoutState._gearIndex + 1 ) % getRideGearCount();
        const bool bResting = inoutState._mode == TraversalMode::None && body._bGrounded;
        if ( bResting || body._wind._y > 0.0f )
            inoutState._staminaSpent = MathUtil::max( 0.0f, inoutState._staminaSpent - _staminaRecovery * deltaTime );
        switch ( inoutState._mode )
        {
            case TraversalMode::None:
            {
                if ( Internal::tryStartRope( context ) )
                    Internal::drive( context, inoutState._velocity );
                else if ( body._bGrounded && body._velocity._y <= Internal::kAscendingSpeed )
                    Internal::startGrounded( context );
                else
                    Internal::startAirborne( context );
                break;
            }
            case TraversalMode::ZoneClimb:
            {
                break;
            }
            case TraversalMode::FreeFall:
            case TraversalMode::Parachute:
            {
                if ( Internal::tryStartRope( context ) )
                    Internal::drive( context, inoutState._velocity );
                else
                    Internal::stepSkydive( context );
                break;
            }
            case TraversalMode::Glide:
            {
                if ( Internal::tryStartRope( context ) )
                    Internal::drive( context, inoutState._velocity );
                else
                    Internal::stepGlide( context );
                break;
            }
            case TraversalMode::Swing:
            {
                Internal::stepSwing( context );
                break;
            }
            case TraversalMode::Zip:
            {
                Internal::stepZip( context );
                break;
            }
            case TraversalMode::WallRun:
            {
                if ( Internal::tryStartRope( context ) )
                    Internal::drive( context, inoutState._velocity );
                else
                    Internal::stepWallRun( context );
                break;
            }
            case TraversalMode::WallClimb:
            {
                Internal::stepWallClimb( context );
                break;
            }
            case TraversalMode::LedgeHang:
            {
                Internal::stepLedge( context );
                break;
            }
            case TraversalMode::Mantle:
            case TraversalMode::Vault:
            {
                Internal::stepMantle( context );
                break;
            }
            case TraversalMode::Slide:
            {
                if ( Internal::tryStartRope( context ) )
                    Internal::drive( context, inoutState._velocity );
                else
                    Internal::stepSlide( context );
                break;
            }
            case TraversalMode::Ride:
            {
                Internal::stepRide( context );
                break;
            }
            case TraversalMode::Grind:
            {
                Internal::stepGrind( context );
                break;
            }
            case TraversalMode::Fallen:
            {
                Internal::stepFallen( context );
                break;
            }
            case TraversalMode::Skyline:
            {
                Internal::stepSkyline( context );
                break;
            }
        }
        return output;
    }

    TraversalContacts CharacterTraversalDef::computeContacts( const CharacterTraversalState& state, const float3& feet, float32 facingYaw ) const
    {
        using Internal = CharacterTraversalDefInternal;
        TraversalContacts contacts;
        const float3      right    = OrientationUtil::computeRight( facingYaw );
        const float3      forward  = OrientationUtil::computeForward( facingYaw );
        const auto        setHands = [&contacts, &right]( const float3& center, float32 spread )
        {
            contacts._leftHand  = center - right * spread;
            contacts._rightHand = center + right * spread;
            contacts._bHands    = true;
        };
        const auto setFeet = [&contacts]( const float3& center, const float3& spread )
        {
            contacts._leftFoot  = center - spread;
            contacts._rightFoot = center + spread;
            contacts._bFeet     = true;
        };
        switch ( state._mode )
        {
            case TraversalMode::LedgeHang:
            case TraversalMode::Mantle:
            {
                setHands( state._anchor, Internal::kLedgeHandSpread );
                break;
            }
            case TraversalMode::WallRun:
            case TraversalMode::WallClimb:
            {
                const float3 surface = feet - state._normal * Internal::kWallOffset;
                setHands( surface + Internal::makeUp( _handHeight ), Internal::kWallHandSpread );
                setFeet( surface + Internal::makeUp( Internal::kWallFootRise ), right * Internal::kWallFootSpread );
                break;
            }
            case TraversalMode::Swing:
            case TraversalMode::Zip:
            {
                const float3  pivot    = feet + Internal::makeUp( _handHeight );
                const float3  to       = state._anchor - pivot;
                const float32 distance = to.getLength();
                setHands( distance > MathUtil::kEpsilon ? pivot + to * ( Internal::kRopeGripDistance / distance ) : pivot, Internal::kRopeHandSpread );
                break;
            }
            case TraversalMode::Ride:
            case TraversalMode::Grind:
            {
                // 두 발은 딛은 경사를 따라 놓는다. 높이는 발 디딤이 올린 만큼이라 IK 가 다시 내리지 않는다.
                const float3       slope     = forward - state._normal * forward.dot( state._normal );
                const float3       along     = slope.getLengthSquared() > MathUtil::kEpsilon ? slope.normalized() : forward;
                const RideGearDef& gear      = getRideGear( state._gearIndex );
                const float3       footShift = along * gear._stanceLength + right * gear._stanceWidth;
                setFeet( feet + Internal::makeUp( gear._footLift ), footShift );
                break;
            }
            case TraversalMode::Parachute:
            case TraversalMode::Glide:
            {
                setHands( feet + Internal::makeUp( _handHeight + Internal::kBarRise ), Internal::kBarHandSpread );
                break;
            }
            case TraversalMode::Skyline:
            {
                setHands( state._anchor, Internal::kRopeHandSpread );
                break;
            }
            default: // 나머지 방식은 손 · 발 접점이 없다
            {
                break;
            }
        }
        return contacts;
    }
} // namespace sw
