/**
 * @file CharacterTraversalDef.h
 * @brief 3D 캐릭터의 이동 상태(활강 · 낙하 · 로프 · 벽 달리기 · 벽 타기 · 난간 · 넘기 · 슬라이드 · 보드 · 레일) 하나와 그 계산입니다.
 * @details 언리얼 `CharacterMovementComponent` 의 커스텀 이동 모드 자리입니다. 계산은 (상태, 입력, 몸, 세계 광선)만의 함수라 예측 · 되감기가 같은 궤적을 내고, 컨트롤러에는 속도를 통째로 줍니다
 *          (`CharacterMotionInput::_driveVelocity`). 세계는 광선(`CharacterTraversalDef::IWorld`)만 보므로 저작한 구역 없이 벽 · 난간 · 레일 · 고정점을 찾습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Character/Movement/SkydiveBody.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class PoseModifierComponent;
    struct CharacterTraversalState;
    struct TraversalContacts;

    // 이동 방식의 목록이다. 칸은 이름, 고정한 점(로프 · 벽 · 난간 · 구역 · 레일)에 기대는 방식인지(`CharacterTraversalState::isHolding` — 링크를 넘으면 놓는다)다.
    // 열거자(`TraversalMode`)와 기대는 방식 판정이 여기서 나온다 — 방식을 더하면 여기 한 줄이고, 그 방식의 한 걸음은 `CharacterTraversalDef::step` 의 갈래에 적는다
    // (손 · 발 접점이 있으면 `computeContacts` 에도). 차례는 바꾸지 않고 뒤에만 더한다.
    // clang-format off
#define SW_TRAVERSAL_MODE_LIST( X )                                                  \
    X( None,      false ) /* 걷기 · 점프 · 헤엄(컨트롤러의 방식) */                  \
    X( ZoneClimb, true  ) /* 오르기 구역(`ClimbZoneComponent`)에 매달렸다 */         \
    X( FreeFall,  false ) /* 자유 낙하 */                                            \
    X( Parachute, false ) /* 낙하산 */                                               \
    X( Glide,     false ) /* 활강(행글라이더 · 윙수트) */                            \
    X( Swing,     true  ) /* 로프 진자 */                                            \
    X( Zip,       true  ) /* 고정점으로 당겨 붙기 */                                 \
    X( WallRun,   true  )                                                            \
    X( WallClimb, true  )                                                            \
    X( LedgeHang, true  )                                                            \
    X( Mantle,    true  ) /* 난간 올라서기 */                                        \
    X( Vault,     true  ) /* 낮은 장애물 넘기 */                                     \
    X( Slide,     false )                                                            \
    X( Ride,      false ) /* 보드 · 스케이트 */                                      \
    X( Grind,     false ) /* 레일 타기 */                                            \
    X( Fallen,    false ) /* 넘어짐 */                                               \
    X( Skyline,   true  ) /* 머리 위 레일에 매달려 타기 */
    // clang-format on

#define SW_TRAVERSAL_MODE_ENUMERATOR( id, bHolding ) id,
    /** @brief 지금 이동 방식입니다(`SW_TRAVERSAL_MODE_LIST`). 서로 배타적이라 깃발 여럿 대신 값 하나입니다. */
    ENUM()
    enum class TraversalMode : uint8
    {
        SW_TRAVERSAL_MODE_LIST( SW_TRAVERSAL_MODE_ENUMERATOR )
    };
#undef SW_TRAVERSAL_MODE_ENUMERATOR

    /** @brief 공력 값입니다. 가속은 상대 속도 s 에 대해 양력 `_liftCoefficient`·s², 항력 `_dragCoefficient`·s² 입니다(단위 질량). 항공기 비행 모델도 같은 식을 씁니다. */
    REFLECT()
    struct SW_GAME_API AeroDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "lift", Min = 0.0 )
        float32 _liftCoefficient{ 0.08f };
        PROPERTY( Name = "drag", Min = 0.0 )
        float32 _dragCoefficient{ 0.012f };
        PROPERTY( Name = "stallSpeed", Min = 0.0 )
        float32 _stallSpeed{ 6.0f }; ///< 이보다 느리면 양력이 속도 비율만큼 줄어 가라앉는다
        PROPERTY( Name = "turnRate", Min = 0.0 )
        float32 _turnRate{ 1.2f }; ///< 좌우 입력의 선회 속도(rad/s)

        /** @brief 상대 속도 @p airVelocity 에서 중력 · 양력 · 항력의 합입니다. @p liftScale 은 조작(숙이기 < 1 < 들기)입니다. */
        float3 computeAcceleration( const float3& airVelocity, float32 liftScale, float32 gravity ) const;
        /** @brief 속력 @p speed 의 양력 가속 크기입니다. 실속 속력 아래에서 줄고 중력의 몇 배를 넘지 않습니다. */
        float32 computeLiftAcceleration( float32 speed, float32 liftScale, float32 gravity ) const;
    };

    /** @brief 지면 재질별 마찰 배율입니다. */
    REFLECT()
    struct SW_GAME_API SurfaceGripDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "surface" )
        hashed_string _surface{}; ///< 물리 재질 이름
        PROPERTY( Name = "friction", Min = 0.0 )
        float32 _frictionScale{ 1.0f };
    };

    /** @brief 타는 장비(스노우보드 · 스케이트보드 · 인라인 · 아이스 스케이트) 하나의 값입니다. */
    REFLECT()
    struct SW_GAME_API RideGearDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "name" )
        hashed_string _name{};
        PROPERTY( Name = "footLift", Min = 0.0, Units = m )
        float32 _footLift{ 0.1f }; ///< 발바닥이 땅에서 뜨는 높이(데크 · 바퀴 · 날) — 타는 동안 발 디딤 IK 가 쓴다. 신은 아이템의 `Heel.Height` 와 더해지므로 신발이 바퀴인 장비(인라인)는 0
        PROPERTY( Name = "friction", Min = 0.0 )
        float32 _friction{ 1.0f }; ///< 구르며 줄어드는 가속(m/s²)
        PROPERTY( Name = "slope", Min = 0.0 )
        float32 _slopeScale{ 1.0f }; ///< 경사 중력에 곱한다
        PROPERTY( Name = "turnRate", Min = 0.0 )
        float32 _turnRate{ 2.4f };
        PROPERTY( Name = "grip", Min = 0.0 )
        float32 _gripRate{ 8.0f }; ///< 옆 미끄러짐을 죽이는 빠르기(1/s)
        PROPERTY( Name = "push", Min = 0.0 )
        float32 _pushSpeed{ 6.0f }; ///< 발로 밀어 낼 수 있는 빠르기
        PROPERTY( Name = "pushAcceleration", Min = 0.0 )
        float32 _pushAcceleration{ 4.0f };
        PROPERTY( Name = "brake", Min = 0.0 )
        float32 _brakeDeceleration{ 8.0f };
        PROPERTY( Name = "maxSpeed", Min = 0.1 )
        float32 _maxSpeed{ 20.0f };
        PROPERTY( Name = "jump", Min = 0.0 )
        float32 _jumpSpeed{ 4.5f };
        PROPERTY( Name = "spinRate", Min = 0.0 )
        float32 _spinRate{ 7.0f }; ///< 공중에서 좌우 입력의 회전(rad/s)
        PROPERTY( Name = "landingTolerance", Min = 0.0, Max = 1.57 )
        float32 _landingTolerance{ 0.6f }; ///< 착지 때 보드가 진행 방향에서 벗어나도 되는 각(rad)
        PROPERTY( Name = "fallImpact", Min = 0.0 )
        float32 _fallImpactSpeed{ 11.0f }; ///< 이보다 세게 내리거나 벽에 박으면 넘어진다
        PROPERTY( Name = "stanceLength", Min = 0.0, Units = m )
        float32 _stanceLength{ 0.25f }; ///< 두 발의 앞뒤 간격 절반(보드). 왼발이 뒤다
        PROPERTY( Name = "stanceWidth", Min = 0.0, Units = m )
        float32 _stanceWidth{ 0.0f }; ///< 두 발의 좌우 간격 절반(인라인 · 아이스 스케이트)
        PROPERTY( Name = "grind" )
        bool _bCanGrind{ true };
        PROPERTY( Name = "surfaces" )
        vector<SurfaceGripDef> _listSurfaceGrip{};

        /** @brief 재질 @p surface 의 마찰 배율입니다. 적지 않은 재질은 1 입니다. */
        float32 computeSurfaceFriction( const hashed_string& surface ) const;
    };

    /** @brief 이동 방식의 조절 값입니다. 저작 칸이라 `CharacterMovementComponent::copyTuning` 이 서버 몸에 옮깁니다. */
    REFLECT()
    struct SW_GAME_API CharacterTraversalDef
    {
        REFLECT_BODY();
        class IWorld;

        /** @brief 이번 걸음의 조작입니다. */
        struct Input
        {
            float3  _worldMove{};   ///< 조종 요를 돌린 이동(길이 1 이하, y 는 위아래 의도)
            float2  _localMove{};   ///< 화면 기준 (좌우, 앞뒤)
            float32 _yaw{ 0.0f };   ///< 조준 요
            float32 _pitch{ 0.0f }; ///< 조준 피치(위가 +)
            bool    _bJumpPressed{ false };
            bool    _bRopePressed{ false };
            bool    _bRopeHeld{ false };
            bool    _bZipPressed{ false };
            bool    _bSlideHeld{ false };
            bool    _bRidePressed{ false };
            bool    _bGearPressed{ false }; ///< 타지 않을 때 다음 장비를 고른다
        };

        /** @brief 이번 걸음 앞의 몸입니다. */
        struct Body
        {
            float3  _position{}; ///< 발
            float3  _velocity{}; ///< 컨트롤러가 이어 온 속도(수직 포함)
            float3  _wind{};     ///< 지역 물리 필드의 흐름(상승 기류)
            float32 _facingYaw{ 0.0f };
            float32 _radius{ 0.35f };
            float32 _friction{ 1.0f }; ///< 필드의 접지 배율
            float32 _gravity{ 9.8f };  ///< 크기(양수)
            float32 _jumpSpeed{ 5.0f };
            float32 _walkSpeed{ 4.0f };
            bool    _bGrounded{ false };
        };

        /** @brief 계산 결과입니다. `_bDrive` 면 컨트롤러가 `_velocity` 로만 움직입니다. */
        struct Output
        {
            float3  _velocity{};
            float32 _facingYaw{ 0.0f };
            bool    _bDrive{ false };
            bool    _bFaceYaw{ false };
            bool    _bConsumedJump{ false }; ///< 이 걸음의 점프 누름을 썼다(걷기 점프를 막는다)
        };

        PROPERTY( DisplayName = "Parkour" )
        bool _bParkour{ false }; ///< 벽 달리기 · 벽 타기 · 난간 · 넘기 · 슬라이드
        PROPERTY( DisplayName = "Parachute" )
        bool _bParachute{ false }; ///< 켜면 공중 점프 누름이 낙하산, 끄고 `_bGlide` 면 활강
        PROPERTY( DisplayName = "Glide" )
        bool _bGlide{ false };
        PROPERTY( DisplayName = "Skyline", Tooltip = "The rope button grabs a narrow rail overhead and rides it" )
        bool _bSkyline{ false };
        PROPERTY( DisplayName = "Skyline Speed", Min = 0.0, Units = "m/s" )
        float32 _skylineSpeed{ 14.0f };
        PROPERTY( DisplayName = "Skyline Acceleration", Min = 0.0, Units = "m/s2" )
        float32 _skylineAcceleration{ 8.0f };

        PROPERTY( DisplayName = "Skydive" )
        SkydiveDef _skydive{};
        PROPERTY( DisplayName = "Glide Aerodynamics" )
        AeroDef _glideAero{};
        PROPERTY( DisplayName = "Free Fall Enter Speed", Min = 0.0, Units = "m/s" )
        float32 _freeFallEnterSpeed{ 18.0f }; ///< 낙하 속도가 이보다 빠르면(활강 · 낙하산이 있을 때) 자유 낙하 자세

        PROPERTY( DisplayName = "Stamina", Min = 0.0 )
        float32 _stamina{ 8.0f }; ///< 벽 타기 · 벽 달리기 · 활강에 쓰는 초 단위 기력
        PROPERTY( DisplayName = "Stamina Recovery", Min = 0.0 )
        float32 _staminaRecovery{ 2.0f }; ///< 땅에 서거나 상승 기류를 타면 초당 차는 양

        PROPERTY( DisplayName = "Aim Along Facing", Tooltip = "The rope and zip aim where the body faces instead of the control yaw (side view without a look input)" )
        bool _bAimAlongFacing{ false };
        PROPERTY( DisplayName = "Rope Length", Min = 0.0, Units = "m" )
        float32 _ropeRange{ 30.0f };
        PROPERTY( DisplayName = "Hand Height", Min = 0.0, Units = "m" )
        float32 _handHeight{ 1.4f };
        PROPERTY( DisplayName = "Swing Acceleration", Min = 0.0, Units = "m/s2" )
        float32 _swingAcceleration{ 6.0f };
        PROPERTY( DisplayName = "Reel Speed", Min = 0.0, Units = "m/s" )
        float32 _reelSpeed{ 6.0f };
        PROPERTY( DisplayName = "Release Boost", Min = 0.0, Units = "m/s" )
        float32 _releaseBoost{ 4.0f }; ///< 점프로 놓거나 당겨 붙기 중 점프할 때 더하는 위 속도
        PROPERTY( DisplayName = "Zip Speed", Min = 0.0, Units = "m/s" )
        float32 _zipSpeed{ 22.0f };
        PROPERTY( DisplayName = "Zip Ledge Reach", Tooltip = "After a zip, a standable top at most this far above the anchor is climbed onto (Sekiro grapple onto roofs and branches); 0 always lets go", Min = 0.0, Units = "m" )
        float32 _zipLedgeReach{ 1.0f };

        PROPERTY( DisplayName = "Wall Run Speed", Min = 0.0, Units = "m/s" )
        float32 _wallRunSpeed{ 7.5f };
        PROPERTY( DisplayName = "Wall Run Time", Min = 0.0, Units = "s" )
        float32 _wallRunTime{ 1.5f };
        PROPERTY( DisplayName = "Wall Run Gravity", Min = 0.0 )
        float32 _wallRunGravityScale{ 0.15f };
        PROPERTY( DisplayName = "Wall Climb Speed", Min = 0.0, Units = "m/s" )
        float32 _wallClimbSpeed{ 3.0f };
        PROPERTY( DisplayName = "Wall Jump Speed", Min = 0.0, Units = "m/s" )
        float32 _wallJumpSpeed{ 6.0f };
        PROPERTY( DisplayName = "Ledge Reach", Min = 0.0, Units = "m" )
        float32 _ledgeReach{ 2.3f }; ///< 발에서 잡을 수 있는 난간 높이
        PROPERTY( DisplayName = "Vault Height", Min = 0.0, Units = "m" )
        float32 _vaultHeight{ 1.2f };
        PROPERTY( DisplayName = "Mantle Time", Min = 0.05, Units = "s" )
        float32 _mantleTime{ 0.45f };
        PROPERTY( DisplayName = "Slide Speed", Min = 0.0, Units = "m/s" )
        float32 _slideEnterSpeed{ 5.0f };
        PROPERTY( DisplayName = "Slide Friction", Min = 0.0, Units = "m/s2" )
        float32 _slideFriction{ 5.0f };
        PROPERTY( DisplayName = "Long Jump Boost", Min = 0.0 )
        float32 _longJumpBoost{ 1.25f }; ///< 슬라이드 중 점프는 수평 속도에 이 배율
        PROPERTY( DisplayName = "Slip Surfaces", Tooltip = "Surfaces that start a slide by themselves on a slope (Journey sand); friction scales the slide friction" )
        vector<SurfaceGripDef> _listSlipSurface{};
        PROPERTY( DisplayName = "Slip Slope", Min = 0.0, Max = 1.57, Units = rad )
        float32 _slipSlopeAngle{ 0.2f }; ///< 이보다 가파른 `_listSlipSurface` 비탈에서 단추 없이 미끄러진다(rad). `_bParkour` 와 상관없다

        PROPERTY( DisplayName = "Ride Gear" )
        RideGearDef _rideGear{};
        PROPERTY( DisplayName = "More Ride Gear" )
        vector<RideGearDef> _listRideGear{}; ///< 장비 버튼이 `_rideGear` 다음에 차례로 고르는 것(스노우보드 · 인라인 · 아이스 스케이트)
        PROPERTY( DisplayName = "Recovery Time", Min = 0.0, Units = "s" )
        float32 _fallenTime{ 1.2f };
        PROPERTY( DisplayName = "Release Cooldown", Min = 0.0, Units = s )
        Duration _releaseCooldown{ Duration::fromSeconds( 0.3 ) }; ///< 벽 · 난간 · 로프를 놓은 뒤 다시 잡지 않는 시간

        /** @brief @p index 번째 장비입니다(0 = `_rideGear`). 범위 밖이면 `_rideGear` 입니다. */
        const RideGearDef& getRideGear( int32 index ) const;

        /** @brief 상태 @p inoutState 를 한 걸음(@p deltaTime) 나아가고 몸에 줄 속도를 냅니다. 상태 밖을 바꾸지 않습니다. */
        Output step( const IWorld& world, const Input& input, const Body& body, CharacterTraversalState& inoutState, float32 deltaTime ) const;
        /** @brief 상태 @p state 의 손 · 발 접점입니다. */
        TraversalContacts computeContacts( const CharacterTraversalState& state, const float3& feet, float32 facingYaw ) const;

    private:
        /** @brief 고를 수 있는 장비 수입니다(`_rideGear` 포함). */
        int32 getRideGearCount() const { return 1 + static_cast<int32>( _listRideGear.size() ); }
    };

    /** @brief 이동 계산이 세계를 보는 창구입니다(광선 하나). 실제 게임은 물리 씬, 단위 테스트는 상자 목록입니다. */
    class CharacterTraversalDef::IWorld
    {
    public:
        /** @brief 광선 결과입니다. */
        struct Hit
        {
            float3        _point{};
            float3        _normal{};
            float32       _distance{ 0.0f };
            hashed_string _surface{}; ///< 물리 재질 이름
        };

        virtual ~IWorld() = default;

        /** @brief @p origin 에서 단위 벡터 @p direction 으로 @p maxDistance 까지 처음 닿는 면입니다. */
        [[nodiscard]] virtual bool tryRaycast( const float3& origin, const float3& direction, float32 maxDistance, Hit& outHit ) const = 0;
    };

    /** @brief 다음 걸음으로 이어 가는 이동 방식 상태 전부입니다(복제 · 예측 · 스냅샷). */
    REFLECT()
    struct SW_GAME_API CharacterTraversalState
    {
        REFLECT_BODY();

        PROPERTY( Replicated )
        TraversalMode _mode{ TraversalMode::None };
        PROPERTY( Replicated, Min = -1000000, Max = 1000000 )
        float3 _anchor{}; ///< 로프 고정점 · 난간 모서리 · 올라서기 목표
        PROPERTY( Replicated, Min = -1, Max = 1 )
        float3 _normal{}; ///< 잡은 벽의 법선. 보드 · 스케이트를 타는 동안은 딛은 땅의 법선(발 접점이 경사를 따른다), 머리 위 레일에서는 레일 방향
        PROPERTY( Replicated, Min = -10000, Max = 10000 )
        float3 _velocity{}; ///< 이 방식의 속도(수직 포함)
        PROPERTY( Replicated, Min = 0, Max = 100000 )
        float32 _length{ 0.0f }; ///< 로프 길이
        PROPERTY( Replicated, Min = 0, Max = 100000 )
        float32 _elapsed{ 0.0f }; ///< 지금 방식에 머문 시간
        PROPERTY( Replicated, Min = 0, Max = 100000 )
        float32 _staminaSpent{ 0.0f }; ///< 쓴 기력(0 = 가득)
        PROPERTY( Replicated, Min = 0, Max = 100000 )
        float32 _releaseLeft{ 0.0f };
        PROPERTY( Replicated, Min = 0, Max = 100000 )
        float32 _airTime{ 0.0f }; ///< 보드가 땅을 뜬 시간(0 = 딛고 있다) — 착지 판정
        PROPERTY( Replicated, Min = -100000, Max = 100000 )
        float32 _trickSpin{ 0.0f }; ///< 보드를 돌린 누적 회전량(라디안) — 여러 바퀴라 2π 를 넘는다
        PROPERTY( Replicated, Min = -10, Max = 10 )
        float32 _balance{ 0.0f }; ///< 레일 균형(±1 을 넘으면 떨어진다)
        PROPERTY( Replicated, Min = 0, Max = 1000000 )
        int32 _trickCount{ 0 };
        PROPERTY( Replicated, Min = 0, Max = 255 )
        int32 _gearIndex{ 0 }; ///< 장비 버튼으로 고른 타는 장비(`CharacterTraversalDef::getRideGear`)

        /** @brief 방식을 바꾸고 방식 안의 시계 · 균형 · 트릭 각을 지웁니다. */
        void enter( TraversalMode mode );
        /** @brief 잡은 것(로프 · 벽 · 난간)을 놓고 @p cooldown 동안 다시 잡지 않습니다. */
        void release( Duration cooldown );
        /** @brief 지금 방식이 고정한 점(로프 · 벽 · 난간)에 기대는 방식인지입니다(목록 `SW_TRAVERSAL_MODE_LIST` 의 둘째 칸). 링크를 넘으면 놓습니다. */
        bool isHolding() const;
    };

    /** @brief 상태별 손 · 발이 닿아야 하는 점입니다(월드). 표시용이라 복제하지 않고 상태에서 다시 냅니다. 좌석도 핸들 · 발판을 같은 형식으로 냅니다. */
    struct SW_GAME_API TraversalContacts
    {
        float3 _leftHand{};
        float3 _rightHand{};
        float3 _leftFoot{};
        float3 _rightFoot{};
        bool   _bHands{ false };
        bool   _bFeet{ false };

        /** @brief 왼손 접점을 받는 리그의 점 대상 이름입니다(`knight_traversal.rig.xml`). 넣는 쪽과 감시 값이 같이 읽습니다. */
        static const hashed_string& getLeftHandTarget();
        /** @brief 네 접점을 리그의 점 대상에 넣습니다. 없는 쪽은 끕니다. */
        void applyTo( PoseModifierComponent& modifier ) const;
    };

} // namespace sw
