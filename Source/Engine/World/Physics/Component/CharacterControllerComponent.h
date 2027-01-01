/**
 * @file CharacterControllerComponent.h
 * @brief 캐릭터 컨트롤러(3D) — 캡슐 하나를 질의로 움직여 벽에 미끄러지고 · 턱을 오르고 · 가파른 비탈에 막힙니다(Jolt `CharacterVirtual`).
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/World/Physics/Component/CharacterControllerBaseComponent.h"
#include "Engine/World/Physics/PhysicsBodyType.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"
#include "Engine/World/Physics/Scene/PhysicsBodyStorageSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 캡슐 키를 바꾸는 까닭입니다. 까닭마다 값 하나를 쥐어, 늪에서 나온 몸이 신은 굽의 높이까지 지우지 않는다(`CharacterControllerComponent::setHeightOffset`). */
    ENUM()
    enum class CharacterHeightSource : uint8
    {
        Sink = 0, ///< 늪 · 모래에 빠진 깊이(음수)
        FootLift, ///< 신발의 발 들림(양수)
        Count,
    };

    /**
     * @struct CharacterCommand3D
     * @brief 3D 캐릭터 컨트롤러가 다음 물리 프레임에 받을 입력입니다 — 이동 요청과 아직 스텝에 넘기지 않은 대기(점프 · 루트 모션 · 면 속도 · 이동 계수 · 발사 · 필드).
     * @details 아무 틱 워커든 칸의 잠금(`PhysicsCommandPage::_arrCommandLock`) 아래에서 쌓고, 물리 프레임(`onPhysicsFrameBegin` · `onPrePhysicsStep`)이 꺼낸다.
     */
    struct CharacterCommand3D
    {
        float3             _moveVelocity{};            ///< 요청된 수평 속도 — 다시 부를 때까지 유지한다
        float3             _pendingRootMotion{};       ///< 아직 스텝에 넘기지 않은 루트 모션 이동
        float3             _pendingSurfaceVelocity{};  ///< 이번 프레임에 쌓인 면 속도
        float3             _pendingLaunch{};           ///< 0 이 아니면 다음 스텝에 쏜다
        PhysicsFieldSample _pendingField{};            ///< 이번 게임 프레임에 모인 물리 필드
        float32            _pendingMoveScale{ 1.0f };  ///< 이번 프레임에 받은 이동 계수의 최솟값
        float32            _pendingJumpSpeed{ 0.0f };  ///< 0 이 아니면 다음 스텝에 준다
        float3             _pendingClimbVelocity{};    ///< 이번 게임 프레임의 오르기 속도(`_bPendingClimb` 일 때)
        float3             _pendingDriveVelocity{};    ///< 이번 게임 프레임의 이동기 지정 속도(`_bPendingDrive` 일 때)
        float32            _verticalMoveSpeed{ 0.0f }; ///< 헤엄칠 때 위아래로 가려는 속도 — 다시 부를 때까지 유지한다
        bool               _bPendingClimb{ false };
        bool               _bPendingDrive{ false };
        bool               _bPendingStop{ false };

        /** @brief 대기(충격 · 루트 모션 · 필드 · 오르기 · 멈춤)만 버리고 유지하는 요청(이동 · 헤엄 세로 속도)은 남깁니다. */
        void discardPending()
        {
            CharacterCommand3D kept{};
            kept._moveVelocity      = _moveVelocity;
            kept._verticalMoveSpeed = _verticalMoveSpeed;
            *this                   = kept;
        }

        /**
         * @brief 칸을 선언 차례로 싣고 되읽습니다(리플레이 키의 물리 입력 — `PhysicsComponent::serializeInputState`). 칸을 더하면 여기에도 더한다.
         * @details @p io 는 `StateIO` 다. 이 헤더가 직렬화 헤더를 끌지 않게 형식을 미룬다.
         */
        template <typename TStateIO>
        void serializeCommand( TStateIO& io )
        {
            io.value( _moveVelocity );
            io.value( _pendingRootMotion );
            io.value( _pendingSurfaceVelocity );
            io.value( _pendingLaunch );
            _pendingField.serializeSample( io );
            io.value( _pendingMoveScale );
            io.value( _pendingJumpSpeed );
            io.value( _pendingClimbVelocity );
            io.value( _pendingDriveVelocity );
            io.value( _verticalMoveSpeed );
            io.value( _bPendingClimb );
            io.value( _bPendingDrive );
            io.value( _bPendingStop );
        }
    };

    /**
     * @struct CharacterMoveSpan
     * @brief 이동 한 번이 덮는 고정 스텝 수와 그 안의 자리입니다 — 중요도가 낮은 캐릭터는 주기만큼의 스텝을 한 번에 가고 나머지 스텝은 쉰다(언리얼 Significance Manager 로 이동 틱 간격을 늘리는 자리).
     * @details 이동은 구간의 첫 스텝에 끝까지 가고 그림이 구간 동안 앞 자리에서 새 자리로 간다. 주기가 1 이면 구간이 늘 한 스텝이라 LOD 가 없을 때와 비트까지 같다.
     */
    struct CharacterMoveSpan
    {
        uint32 _period{ 1 };         ///< 구간을 정할 때의 주기
        uint32 _stepCount{ 1 };      ///< 지금 구간의 스텝 수
        uint32 _olderStepCount{ 1 }; ///< 앞 구간의 스텝 수. 미룬 스텝의 그림이 읽는다
        uint32 _elapsedStep{ 0 };    ///< 구간을 연 뒤 지난 스텝 수

        /** @brief 스텝 하나를 보냅니다. 구간이 아직 남았으면(이번 스텝은 쉰다) true 입니다. */
        [[nodiscard]] bool advance() { return ++_elapsedStep < _stepCount; }
        /** @brief 새 구간을 엽니다. 주기가 바뀐 첫 구간은 @p phase 로 길이를 갈라, 함께 멀어진 캐릭터들이 같은 스텝에 몰리지 않습니다. */
        void begin( uint32 period, uint32 phase )
        {
            _olderStepCount = _stepCount;
            _stepCount      = period == _period ? period : 1 + phase % period;
            _period         = period;
            _elapsedStep    = 0;
        }
        /** @brief 그림이 앞 구간에 있으면 true 입니다(미룬 스텝이 새 구간을 막 열었다). */
        [[nodiscard]] bool isDrawnInOlderSpan( bool bStepBehind ) const { return bStepBehind && _elapsedStep == 0; }
        /** @brief 스텝 사이의 비 @p alpha 를 그림이 있는 구간(`isDrawnInOlderSpan`) 안의 비로 바꿉니다. */
        [[nodiscard]] float32 computeDrawnAlpha( bool bStepBehind, float32 alpha ) const
        {
            if ( isDrawnInOlderSpan( bStepBehind ) )
                return ( static_cast<float32>( _olderStepCount - 1 ) + alpha ) / static_cast<float32>( _olderStepCount );
            return ( static_cast<float32>( _elapsedStep - ( bStepBehind ? 1u : 0u ) ) + alpha ) / static_cast<float32>( _stepCount );
        }
    };

    /**
     * @brief 한 걸음의 이동 입력입니다 — 이동기가 의도에서 만든다. 걸음 하나가 (상태, 입력)만의 함수가 되게, 컨트롤러에 남는 요청(`setMoveVelocity` …)과 같은 값을 걸음마다 통째로 준다.
     */
    struct CharacterMotionInput
    {
        float3  _moveVelocity{};            ///< 원하는 수평 속도(`setMoveVelocity`)
        float3  _launchVelocity{};          ///< 0 이 아니면 이 걸음에 쏜다(`launch`)
        float3  _climbVelocity{};           ///< 오르기 속도(`_bClimb` 일 때, `applyClimbVelocity`)
        float3  _driveVelocity{};           ///< 이동기가 정하는 속도(수직 포함, `_bDrive` 일 때). 중력 · 필드 · 걷기 없이 이것만 쓰고 공중 관성 · 수직 속도로 남는다
        float32 _verticalMoveSpeed{ 0.0f }; ///< 헤엄의 위아래 속도(`setVerticalMoveSpeed`)
        float32 _jumpSpeed{ 0.0f };         ///< 0 보다 크면 이 걸음에 뛴다(`jump`)
        float32 _moveScale{ 1.0f };         ///< 이동 계수(`applyMoveScale`)
        uint8   _bClimb{ SW_FALSE };
        uint8   _bDrive{ SW_FALSE };
    };

    /**
     * @brief 캐릭터가 다음 걸음으로 이어 가는 운동 전부입니다 — 같은 상태 · 입력 · 세계면 같은 다음 상태가 난다(`CharacterControllerComponent::simulateMotion`).
     * @details 언리얼 `FSavedMove_Character` 의 시작 상태(자리 · 속도 · 이동 방식 · 바닥) 자리다. 디딘 바디 · 바닥 법선은 싣지 않는다 — 걸음 앞에 자리에서 다시 찾는다
     *          (`IPhysicsScene::refreshCharacterContacts`). 바디 핸들은 서버와 클라이언트에서 다르다.
     *          칸 선언(`Replicated` · 범위)이 곧 네트워크 바이트다(`ReplicatedLayout`). 예측이 서버와 같은 값에서 시작해야 하므로 실수는 양자화하지 않고, 범위는 NaN · 무한대를 거절하는 경계다.
     */
    REFLECT()
    struct SW_API CharacterMotionState
    {
        REFLECT_BODY();

        PROPERTY( Replicated, Min = -1000000, Max = 1000000 )
        float3 _position{}; ///< 발(월드)

        PROPERTY( Replicated, Min = -10000, Max = 10000 )
        float3 _walkVelocity{}; ///< 지난 걸음에 낸 걷는 속도(빙판 — 접지가 낮으면 천천히 바뀐다)

        PROPERTY( Replicated, Min = -10000, Max = 10000 )
        float3 _fieldVelocity{}; ///< 필드가 쌓은 수평 속도

        PROPERTY( Replicated, Min = -10000, Max = 10000 )
        float3 _airVelocity{}; ///< 발사 · 떠난 바닥의 수평 속도

        PROPERTY( Replicated, Min = -10000, Max = 10000 )
        float32 _verticalSpeed{ 0.0f };

        PROPERTY( Replicated )
        CharacterMovementMode _movementMode{ CharacterMovementMode::Walking }; ///< 범위는 열거자 값 표가 정한다(레이아웃 스키마가 모르는 값을 거절한다)

        PROPERTY( Replicated, Min = 0, Max = 1 )
        uint8 _bGrounded{ SW_FALSE };

        /// 위 방향이 +Y 인 중력 좌표 → 월드 회전(행성 중력). 걷는 · 필드 · 공중 · 수직 속도는 이 좌표의 값이다. 걸음마다 최단 회전을 쌓으므로 상태에 싣는다
        PROPERTY( Replicated, Min = -2, Max = 2 )
        quaternion _gravityFrame{};

        CharacterMovementMode getMovementMode() const { return _movementMode; }
    };

    /**
     * @class CharacterControllerComponent
     * @brief 3D 캐릭터 컨트롤러입니다(유니티 CharacterController · 언리얼 CharacterMovement 의 충돌 부분). 이 컴포넌트의 월드 자리가 발입니다.
     * @details 시뮬레이션 바디가 아닙니다 — 고정 스텝마다 원하는 속도(`setMoveVelocity`) + 중력으로 캡슐을 쓸어 옮깁니다. 서 있으면 수직 속도를 지우고,
     *          `jump` 가 수직 속도를 줍니다. 자리는 마지막 두 스텝 사이를 보간해 씁니다. 코드가 트랜스폼을 옮기면 순간이동입니다.
     *          이동 요청은 어느 틱에서든 부를 수 있습니다(다음 물리 프레임에 든다).
     *          손으로 돌리기(`setManualSimulation`): 네트워크 예측처럼 자기 고정 틱으로 걷는 쪽이 `simulateMotion` 으로 걸음을 돌린다. 켜져 있는 동안 물리 고정 스텝은 이 캐릭터를
     *          옮기지 않고, 트랜스폼에는 부른 쪽이 준 그리기 자리(`setMotionDisplay`)를 쓴다. 두 길이 같은 걸음 계산(`beginStep` · `finishStep`)을 쓴다.
     */
    REFLECT( Category = "Physics", DisplayName = "Character Controller", Tooltip = "Capsule character mover: slides on walls, climbs steps, blocked by steep slopes", Meta = "Icon=Character" )
    class SW_API CharacterControllerComponent : public CharacterControllerBaseComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 입력 칸(`PhysicsBodyStorageSubsystem` 의 캐릭터 저장소)을 받습니다. */
        explicit CharacterControllerComponent( GameObject& owner );
        /** @brief 입력 칸을 놓습니다. */
        ~CharacterControllerComponent() override;

        /** @brief 원하는 수평 이동 속도(미터/초)입니다. 다시 부를 때까지 유지합니다. 중력 좌표(`getGravityFrame`, 평지에서는 월드)의 XZ 이고 Y 는 보지 않습니다(중력 · 점프가 정한다). */
        void setMoveVelocity( const float3& velocity );
        /**
         * @brief 헤엄칠 때 위(+) · 아래(-)로 가려는 속도(미터/초)입니다. 다시 부를 때까지 유지하며, 이동 방식이 `Swimming` 인 스텝만 씁니다(걷기 · 낙하의 수직은 중력 · 점프가 정한다).
         * @details 그 속도보다 느릴 때만 끌어올리거나 내린다 — 부력 · 흐름 · 뛰어오름이 더 빠르면 그대로다. 아무 스레드에서 불러도 됩니다.
         */
        void setVerticalMoveSpeed( float32 speed );
        /**
         * @brief 이번 물리 프레임은 사다리 · 벽을 이 속도(월드, 미터/초 — 수직 포함)로 오릅니다. 중력 · 물리 필드 · 공중 관성을 쓰지 않고 이동 방식이 `Climbing` 이 됩니다.
         * @details 필드(`applyPhysicsField`)처럼 프레임마다 다시 불러야 이어진다 — 부르지 않은 프레임부터 떨어진다(떠날 때 수직 속도는 0). 같은 스텝의 점프 · 발사가 이긴다.
         *          언리얼은 사다리를 `MOVE_Custom` 이동 방식으로 짠다 — 충돌 · 이동은 같은 캡슐 쓸기 한 길이다. 아무 스레드에서 불러도 됩니다.
         */
        void applyClimbVelocity( const float3& velocity );
        /** @brief 위로 @p speed(미터/초)를 줍니다. 다음 스텝에 듭니다. */
        FUNCTION( Category = "Movement", DevCommand )
        void jump( float32 speed );
        /**
         * @brief 애니메이션 루트 모션의 이번 프레임 이동(월드, 미터)을 더합니다. 다음 물리 프레임의 스텝들이 나눠 움직입니다(벽에 막히고 턱을 오른다).
         * @details 수평(XZ)만 씁니다 — 수직은 중력 · 점프가 정합니다. 스텝이 없는 프레임이면 다음 프레임으로 넘깁니다. 아무 스레드에서 불러도 됩니다.
         */
        void addRootMotionDisplacement( const float3& worldDisplacement );
        /**
         * @brief 발사대 · 스프링이 쏩니다 — 수직은 그 속도로 덮고, 수평은 땅에 다시 닿을 때까지 이동 속도에 더합니다. 다음 스텝에 듭니다. 아무 스레드에서 불러도 됩니다.
         */
        void launch( const float3& velocity );
        /**
         * @brief 돌려준 구독을 쥔 동안 캐릭터를 시뮬레이션에서 뺍니다(탑승 · 래그돌 · 연출). 쥔 쪽이 여럿이면 마지막 하나가 놓을 때 돌아옵니다.
         * @details 멈춘 동안 들어온 충격(점프 · 발사 · 루트 모션 · 필드)은 쌓지 않고 버린다 — 돌아온 첫 걸음에 몰아 나가지 않는다(언리얼 `MOVE_None` 이 대기 충격 · 루트 모션을 비우는 것과 같다).
         *          `setActive` 로 끄고 켜면 먼저 끈 쪽의 뜻을 나중에 켠 쪽이 지운다(래그돌이 일어나며 좌석에 앉은 몸의 캡슐을 켰다) — 까닭마다 자기 구독을 쥔다. 게임 스레드, 틱 밖에서 부른다.
         */
        [[nodiscard]] Subscription suspend() { return _suspensionTarget.makeSubscription(); }
        bool                       isSuspended() const { return _suspensionTarget.hasSubscription(); }
        /**
         * @brief 딛고 선 면의 속도(컨베이어 · 흐르는 물, 월드 m/s)를 이번 물리 프레임에 더합니다. 프레임마다 다시 불러야 이어집니다(여럿이면 합).
         * @details 아무 스레드에서 불러도 됩니다. 트랜스폼을 직접 옮기면 순간이동이라 벽을 지나므로, 면이 나르는 것은 이것으로 넘깁니다.
         */
        void addSurfaceVelocity( const float3& velocity );
        /**
         * @brief 이번 물리 프레임의 걷는 속도(요청 속도 · 루트 모션)에 곱할 이동 계수를 얹습니다(눈 · 모래 · 물 · 함몰 구역). 프레임마다 다시 불러야 이어지고, 여럿이면 가장 작은 값입니다.
         * @details 환경이 주는 이동 저항의 한 입력이다 — 표면(`GroundSurfaceComponent`)과 이펙트의 이동 제약(GameFramework `MovementConstraint`)이 각자 부른다.
         *          결정: 곱이 아니라 최솟값이다 — 물리 스텝이 없는 렌더 프레임이 끼면 같은 호출이 두 번 쌓이는데, 최솟값은 몇 번 불러도 같다(곱은 0.8 이 0.64 가 된다).
         *          면 속도 · 발사 · 관성은 곱하지 않는다(걷는 힘이 아니다). 아무 스레드에서 불러도 됩니다. 음수는 0 으로 둡니다.
         */
        void applyMoveScale( float32 scale );
        /**
         * @brief 이번 게임 프레임에 받는 물리 필드(중력 배율 · 가속 · 흐름 · 저항 · 부력 · 마찰)를 얹습니다. 여러 지역이면 `PhysicsFieldSample::combine` 으로 합친다.
         * @details 물리 프레임이 시작할 때(`onPhysicsFrameBegin`) 모은 값을 그 프레임의 필드로 옮기고 비운다 — 프레임마다 다시 받아야 이어지고, 스텝이 없는 프레임이 끼어도
         *          한 프레임의 값이 두 번 쌓이지 않는다. 중립 필드면 이동은 필드가 없을 때와 같다. 아무 스레드에서 불러도 된다.
         */
        void applyPhysicsField( const PhysicsFieldSample& sample );
        /** @brief 지난 물리 프레임에 쓴 필드입니다(진단 · 감시 값). */
        const PhysicsFieldSample& getPhysicsField() const { return _frameField; }
        /** @brief 위가 +Y 인 중력 좌표를 월드로 옮기는 회전입니다. 지역 필드의 `_gravityUp` 을 따라 돌고, 그런 지역을 만난 적이 없으면 항등입니다. */
        const quaternion& getGravityFrame() const { return _gravityFrame; }
        /** @brief 마지막 스텝에 바닥을 딛고 있었는지입니다. */
        bool isGrounded() const { return _bGrounded; }
        /** @brief 마지막 스텝의 바닥 법선입니다. */
        float3 getGroundNormal() const { return _state._groundNormal; }
        /** @brief 마지막 스텝에서 실제로 난 속도입니다(막힌 몫은 빠진다 — 서 있으면 0). */
        float3 getVelocity() const { return _state._velocity; }
        /** @brief 마지막 스텝에 내려 한 속도입니다(걷기 · 필드 · 공중 관성 · 수직 — 막히기 전). 벽에 부딪히는 세기처럼 막힌 몫이 필요한 쪽이 읽는다. 게임 스레드에서 부릅니다. */
        float3 getRequestedStepVelocity() const;
        /** @brief 마지막 스텝 뒤의 발 자리입니다(보간 전). */
        float3 getSimulatedPosition() const { return _state._position; }
        /** @brief 마지막 스텝의 이동 결과 전부입니다(딛은 바디 · 실어 나른 속도 · 바닥 회전 포함). 이동 디버거가 읽는다. */
        const PhysicsCharacterState3D& getCharacterState() const { return _state; }
        /** @brief 조종이 요청한 수평 속도(`setMoveVelocity`)입니다 — 루트 모션 · 면 속도 · 공중 관성을 더하기 전 값이라 "요청 → 실제" 를 비교한다. 아무 스레드에서 읽어도 된다. */
        float3 getRequestedMoveVelocity() const;

        static constexpr float32 kFrictionResponse    = 10.0f; ///< 접지 1 일 때 걷는 속도가 요청으로 가는 빠르기(1/s) — 접지에 곱한다(빙판 0.05 면 0.5/s)
        static constexpr float32 kFieldGroundDamping  = 4.0f;  ///< 디딘 채로 필드가 쌓은 수평 속도가 줄어드는 빠르기(1/s, 접지에 곱한다)
        static constexpr float32 kSpotGroundClearance = 0.05f; ///< 빈 자리를 볼 때 발을 바닥에서 띄우는 높이(m) — 바닥과 겹치지 않게
        static constexpr int32   kSpotDirectionCount  = 8;     ///< 빈 자리를 찾을 때 고리마다 보는 방향 수
        static constexpr float32 kBodyDensity         = 1.0f;  ///< 캐릭터 몸의 밀도(물 = 1) — 유체 밀도가 이보다 크면 떠오른다
        static constexpr float32 kGravityTurnRate     = 6.0f;  ///< 중력 방향이 바뀔 때 몸이 도는 빠르기(rad/s)

        /** @brief 상태 해시에 트랜스폼과 속도 · 접지를 접습니다. */
        void hashCombineState( Hasher& inoutBuilder ) const override;

        /**
         * @brief 월드 배율(마지막 물리 프레임에 읽은 값)을 굽은 충돌 캡슐입니다 — 백엔드 캐릭터가 이 크기로 지어진다. 반지름은 XZ 중 큰 축, 높이는 Y 다.
         * @details 캡슐 크기로 질의 · 판정하는 코드는 속성(`getRadius` · `getHalfHeight`)이 아니라 이것을 읽는다(언리얼 `GetScaledCapsuleRadius` 와 같은 나눔).
         */
        PhysicsShapeDesc3D getScaledCapsule() const;
        /** @brief 굽은 캡슐의 전체 높이(m, 발에서 머리까지)입니다(언리얼 `GetScaledCapsuleHalfHeight` 의 두 배 자리). */
        float32 getScaledCapsuleHeight() const;
        /** @brief 높이 조정(`setHeightOffset`)을 넣지 않은, 선 채의 캡슐 높이(m)입니다. 캐릭터의 크기를 견주는 쪽(카메라 거리 배율)이 읽는다 — 빠지거나 굽을 신을 때마다 달라지지 않는다. */
        float32 getScaledStandingHeight() const;
        /**
         * @brief 캡슐 키를 런타임에 @p meters 만큼 키우거나(+) 줄입니다(-). 까닭 @p source 마다 값 하나이고 캡슐은 모두를 더한 키다. 0 이면 그 까닭의 조정이 없습니다.
         * @details 발은 그대로이고 머리만 움직인다(지은 반 높이 칸 `_halfHeight` 는 바꾸지 않는다) — 언리얼 `Crouch` 가 캡슐 반 높이를 줄이고 기본값을 남기는 것과 같다. 캐릭터는 다시 짓지 않고 다음 물리
         *          프레임에 크기만 간다(`setCharacterSize`). 어느 스레드에서 불러도 된다(물리 프레임 시작이 읽는다). 줄일 수 있는 키는 캡슐의 원기둥 길이까지다(반구 둘은 남는다).
         */
        void setHeightOffset( CharacterHeightSource source, float32 meters ) { _arrRequestedHeight[static_cast<size_t>( source )].store( meters, std::memory_order_relaxed ); }

        float32 getRadius() const { return _radius; }
        void    setRadius( float32 radius );
        float32 getHalfHeight() const { return _halfHeight; }
        float32 getStepHeight() const { return _stepHeight; }

        /**
         * @brief 이 캐릭터의 걸음을 물리 고정 스텝 대신 부른 쪽이 `simulateMotion` 으로 돌립니다(유니티 `Physics.simulationMode = Script`, Godot 의 손 `move_and_slide` 자리). 게임 스레드, 틱 밖에서 부릅니다.
         * @details 끄면 다음 물리 프레임부터 지금 상태에서 고정 스텝이 잇는다. 바뀔 때 쓰지 않은 한 번짜리 요청(점프 · 발사 · 루트 모션 …)은 버리고 이동 요청만 남긴다.
         */
        void setManualSimulation( bool bManual );
        /** @brief 지금 운동 상태입니다. 캐릭터가 아직 없으면(시작 전 · 꺼짐) 자리는 트랜스폼의 것입니다. 자기 오브젝트의 틱이나 틱 밖 게임 스레드에서 부릅니다. */
        CharacterMotionState getMotionState() const;
        /**
         * @brief 운동 상태를 되돌립니다 — 자리를 옮기고 닿은 것 · 바닥을 그 자리에서 다시 찾습니다. 게임 스레드, 틱 밖에서 부릅니다.
         * @details 캐릭터가 아직 없으면 트랜스폼을 순간이동해 다음 물리 프레임이 그 자리에 짓습니다.
         */
        void setMotionState( const CharacterMotionState& state );
        /**
         * @brief @p state 에서 @p input 으로 한 걸음(@p deltaTime) 갑니다 — 끝 상태가 이 캐릭터의 상태가 됩니다. 손으로 돌리는 캐릭터만 부릅니다(게임 스레드, 틱 · 물리 스텝 밖).
         * @details 걸음 앞에 늘 @p state 로 되돌리므로(`setMotionState`) 같은 (상태, 입력, 세계)면 이어 돌린 것과 되감아 다시 돌린 것이 비트까지 같다. 지역 필드 · 표면 계수 · 바닥은 지금 세계의
         *          것이다 — 언리얼이 저장한 이동을 지금 세계에서 다시 돌리는 것과 같다(세계가 달랐으면 서버 상태가 다시 맞춘다).
         *          캐릭터가 아직 없으면(첫 물리 프레임 전 · 꺼짐) @p state 를 그대로 돌려준다.
         */
        CharacterMotionState simulateMotion( const CharacterMotionState& state, const CharacterMotionInput& input, float32 deltaTime, CharacterMotionPass pass );
        /** @brief 이동 입력을 다음 물리 프레임의 요청으로 겁니다(`setMoveVelocity` · `jump` … 를 한 번에). 고정 스텝으로 도는 캐릭터의 이동기가 부릅니다(아무 스레드). */
        void applyMotionInput( const CharacterMotionInput& input );
        /** @brief 손으로 돌리는 캐릭터를 그릴 자리입니다 — 지난 걸음 자리 @p previousPosition 과 지금 자리 사이 @p alpha, 거기에 @p offset(예측 보정 녹이기)을 더합니다. 게임 스레드. */
        void setMotionDisplay( const float3& previousPosition, float32 alpha, const float3& offset );
        /**
         * @brief 이 캡슐을 발 자리 @p feet 에 세우면 무엇과도 겹치지 않는지 봅니다(트리거 · 제 속 바디는 빼고 본다). 물리 씬이 없으면 빈 자리로 봅니다. 게임 스레드, 틱 밖에서 부릅니다.
         * @details 내릴 자리(`VehicleSeatComponent`) · 세울 자리(서버의 폰)가 함께 쓴다 — 언리얼 `UWorld::EncroachingBlockingGeometry` 자리다.
         */
        [[nodiscard]] bool isSpotFree( const float3& feet ) const;
        /** @brief @p feet 가 비었으면 그 자리, 아니면 @p searchRadius 안의 가까운 고리부터 본 빈 자리입니다(언리얼 `FindTeleportSpot`). 없으면 비어 있습니다. */
        [[nodiscard]] optional<float3> findFreeSpot( const float3& feet, float32 searchRadius ) const;
        /**
         * @brief 몸의 치수 · 이동 튜닝(반지름 · 키 · 턱 · 비탈 · 중력 · 질량 · 충돌 프로파일)을 @p source 에서 옮깁니다.
         * @details 같은 걸음을 내야 하는 다른 몸(서버가 접속마다 세운 폰)이 데이터를 두 벌 두지 않게 한다. 다음 물리 프레임에 캐릭터를 다시 짓는다.
         */
        void copyTuning( const CharacterControllerComponent& source );
        /** @brief 보간하는 두 자리와 백엔드 캐릭터를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;
        /**
         * @brief 자기 오브젝트가 링크를 넘었으면 몸을 곧게 세우고, 이어받은 속도 · 대기 요청을 돌리고, 백엔드 캐릭터를 새 자리에 놓습니다.
         * @details 기운 링크(바닥 · 벽 · 천장 사이)는 전체 속도를 돌려 수직 속도와 공중 관성으로 다시 나누고 디딤을 끕니다(디딘 걸음은 공중 관성을 지운다).
         */
        void onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link ) override;

    protected:
        /** @brief `stopMovementImmediately` 입니다(`TeleportType::ResetPhysics`). */
        void resetMotion() override { stopMovementImmediately(); }
        /** @brief 캐릭터는 바닥 없이 떨어진다. */
        bool needsStreamingFloor() const override { return true; }
        /** @brief 발이 원점인 캡슐 하나입니다. */
        void collectStreamingFloorShapes( const float3& scale, vector<PhysicsShapeDesc3D>& outListShape ) const override;
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 스텝 창구(`ICharacterMoveListener`)에 이 캐릭터가 떨어진다고 알린 뒤 물리 몫을 뺍니다. */
        void onUnregister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        /** @brief 이번 스텝의 속도를 정해 씬에 이동을 넣습니다(`ScenePhysicsSubsystem::queueCharacterMove` — 씬이 모든 캐릭터를 한 번에 옮긴다, 감사 S-8). */
        void onPrePhysicsStep( const FixedStepContext& context );
        /** @brief 옮긴 결과(`getCharacterState`)를 읽어 수직 속도 · 공중 관성 · 이동 방식 · 바닥 회전을 잇습니다. */
        void onPostPhysicsStep( const FixedStepContext& context );
        void onPhysicsFrameEnd( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;
        /** @brief 캐릭터를 다시 지으며 트랜스폼(두 스텝 사이를 그린 자리)에서 잡은 걸음 결과(`_state`)를 키에서 되돌린 백엔드 캐릭터의 것으로 바꿉니다. */
        void onSimulationStateRestored( ScenePhysicsSubsystem& physics ) override;
        /**
         * @brief 보간하는 앞 스텝 자리와 마지막 걸음의 자리 · 속도 · 바닥 법선 · 내려 한 속도 · 이동 구간을 리플레이 키에 싣고 되읽습니다(`PhysicsComponent::serializeStepState`). 캐릭터가 없으면 싣지 않는다.
         * @details 자리 둘은 프레임 끝의 그리는 보간이, 속도는 상태 해시(`hashCombineState`)가, 나머지는 이동기가 다음 스텝 앞에 읽는다. 되읽기는 캐릭터가 서기 전(되돌린 직후)에도 받는다.
         */
        void serializeStepState( StateIO& io ) override;
        /** @brief 입력 칸(대기 · 유지하는 요청) · 지난 물리 프레임의 필드 · 높이 조정 요청을 리플레이 키에 싣고 되읽습니다(`PhysicsComponent::serializeInputState`). */
        void serializeInputState( StateIO& io ) override;

    private:
        /** @brief 작업자가 도는 프레임 시작 앞 절반(`beginFrameOnWorker`) 뒤에 게임 스레드에 남은 일입니다. */
        ENUM()
        enum class FrameBeginRemainder : uint8
        {
            None = 0, ///< 끝났다
            Body,     ///< 입력은 옮겼고 백엔드 캐릭터를 맞춘다(`syncCharacterBody`)
            Whole     ///< 처음부터 게임 스레드가 한다(`onPhysicsFrameBegin`)
        };
        /**
         * @brief 프레임 시작 훅의 일괄 함수입니다 — 입력 옮기기는 워커로 나누고, 백엔드 캐릭터를 만지는 일은 게임 스레드가 등록 차례로 합니다(결과는 직렬과 같다).
         * @details 걷는 캐릭터는 대부분 입력 옮기기로 끝난다. 언리얼도 캐릭터 이동의 백엔드 갱신은 게임 스레드, 읽기는 태스크로 나눈다.
         */
        static void runFrameBeginBatch( const FixedStepContext& context, Component* const* ppComponent, uint32 count );
        /** @brief 제 입력 칸 · 제 멤버만 쓰는 앞 절반입니다. 더티 트랜스폼 · 시뮬레이션 밖이면 아무것도 하지 않고 `Whole` 입니다. 워커에서 불러도 됩니다. */
        FrameBeginRemainder beginFrameOnWorker( const FixedStepContext& context );
        /** @brief 이번 게임 프레임에 모인 입력 · 힘 필드를 이 물리 프레임의 멤버(`_frame*`)로 옮깁니다. 워커에서 불러도 됩니다(자기 것만 씁니다). */
        void gatherFrameInput( const FixedStepContext& context );
        /** @brief 백엔드 캐릭터를 만들거나 크기 · 자리를 맞출 것이 있으면 true 입니다(`syncCharacterBody` 가 할 일이 있다). 읽기만 합니다. */
        bool isBodySyncPending() const;
        /** @brief 까닭마다 건 높이 조정(`setHeightOffset`)의 합(m)입니다. */
        float32 computeRequestedHeight() const;
        /** @brief 다시 만들기 · 바깥 이동 · 배율 · 높이 조정을 백엔드 캐릭터에 맞춥니다. 게임 스레드. */
        void syncCharacterBody( ScenePhysicsSubsystem& physics, IPhysicsScene3D& scene );
        /**
         * @brief 한 걸음의 속도를 정합니다 — 요청 @p command 와 이번 프레임의 면 속도 · 루트 모션 · 필드 · 오르기(`_frame*`), 이동 계수 @p moveScale 을 이어받은 운동에 얹는다. 백엔드에 넘길 속도를 돌려준다.
         * @details 물리 고정 스텝(`onPrePhysicsStep`)과 손으로 돌리는 걸음(`simulateMotion`)이 함께 쓴다.
         */
        float3 beginStep( const CharacterCommand3D& command, float32 moveScale, float32 gravityY, float32 fixedDeltaTime );
        /** @brief 시뮬레이션 밖인 동안 쌓인 일회성 요청(점프 · 발사 · 루트 모션 · 면 속도 · 필드 · 오르기)을 버립니다. 이동 요청은 남긴다. */
        void discardPendingCommands();
        /** @brief 옮긴 결과(`_state`)에서 이동 방식 · 수직 속도 · 공중 관성 · 바닥 회전을 잇습니다. */
        void finishStep( float32 fixedDeltaTime );
        /** @brief 중력 좌표를 @p fieldUp(0 이면 월드 위) 쪽으로 돌립니다. 떠 있으면 공중 속도 · 수직 속도의 월드 값을 지킨다. */
        void turnGravityFrame( const float3& fieldUp, float32 fixedDeltaTime );
        /** @brief 월드 벡터 @p world 를 중력 좌표로 옮깁니다. 항등이면 그대로다(평지의 걸음이 비트까지 같다). */
        float3 toGravityLocal( const float3& world ) const { return _gravityFrame == quaternion{} ? world : float3::transform( world, _gravityFrame.inverse() ); }
        float3 toGravityWorld( const float3& local ) const { return _gravityFrame == quaternion{} ? local : float3::transform( local, _gravityFrame ); }
        /** @brief 트랜스폼에서 읽은 회전이 지난번에 쓴 중력 좌표를 얹은 것이면 벗깁니다(두 번 얹히지 않게). */
        void stripGravityFrame( quaternion& inoutRotation ) const;
        /**
         * @brief 이어받은 운동을 다음 스텝에 모두 지웁니다 — 수직 속도 · 걷는 속도 · 필드 속도 · 공중 관성, 그리고 그 전에 쌓인 점프 · 발사 · 루트 모션 대기(언리얼 CharacterMovement `StopMovementImmediately`).
         * @details 요청 속도(`setMoveVelocity`)는 조종 입력이라 남긴다. 순간이동(`teleportTo`)과 함께 부르면 "그 자리에 멈춰 놓기" 다(언리얼 `ETeleportType::ResetPhysics`). 아무 스레드에서 불러도 됩니다.
         */
        void stopMovementImmediately();
        /** @brief 지금 몸의 위 방향(월드 단위 벡터)입니다. */
        FUNCTION( TestCallable )
        float3 getUpDirection() const { return float3::transform( float3{ 0.0f, 1.0f, 0.0f }, _gravityFrame ); }

    private:
        /** @brief `isSpotFree` 의 몸통입니다. 겹침 결과를 받는 그릇 @p listScratch 를 부르는 쪽이 쥐어 `findFreeSpot` 의 고리 탐색이 자리마다 할당하지 않는다. */
        [[nodiscard]] bool isSpotFree( const float3& feet, vector<PhysicsBodyHandle>& listScratch ) const;
        /** @brief 이 캡슐 반지름에 반 높이 @p halfHeight 를 더해 월드 배율 @p scale 로 굽은 셰이프입니다. */
        PhysicsShapeDesc3D makeScaledCapsule( float32 halfHeight, const float3& scale ) const;

    private:
        PROPERTY( Category = "Character", Min = 0.01, Tooltip = "Capsule radius", Units = m, Meta = "Shape=Capsule, ShapeRange=_halfHeight, ShapeOrigin=Base, ShapeScale=Physics" )
        float32 _radius{ 0.3f };
        PROPERTY( Category = "Character", Min = 0.0, Tooltip = "Half the cylinder part; height = 2 * (half height + radius)", Units = m )
        float32 _halfHeight{ 0.6f };
        PROPERTY( Category = "Character", Min = 0.0, Tooltip = "Highest step the character walks up", Units = m )
        float32 _stepHeight{ 0.3f };
        PROPERTY( Category = "Character", Min = 0.0, Tooltip = "Mass used to push dynamic bodies", Units = kg )
        float32 _mass{ 70.0f };
        // 이어받는 운동 상태 — 상태 칸이라 스냅샷 복원 · 상태 해시가 싣는다(복원한 장면이 새로 지은 캐릭터가 같은 궤적을 잇는다). 물리 스텝만 쓴다(`onPrePhysicsStep` · `onPostPhysicsStep`).
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: walking velocity of the last step" )
        float3 _walkVelocity{}; ///< 지난 스텝에 실제로 낸 걷는 속도 — 접지가 낮으면(빙판) 요청 속도로 천천히 간다
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: horizontal velocity gathered from fields" )
        float3 _fieldVelocity{}; ///< 필드의 가속 · 흐름이 쌓은 수평 속도(당김 · 해류) — 디디면 접지만큼 줄어든다
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: horizontal velocity kept in the air (launch, leaving a moving floor)" )
        float3 _airVelocity{}; ///< 발사 · 떠난 바닥의 수평 속도 — 땅에 다시 닿으면 0
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: rotation from the gravity frame (up = +Y) to the world" )
        quaternion _gravityFrame{};
        /// 트랜스폼에 마지막으로 얹은 중력 좌표. 상태 칸이다 — 되돌린 캐릭터가 트랜스폼 회전에서 이것을 벗겨야(`stripGravityFrame`) 프레임 끝에 두 번 얹히지 않는다
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: gravity frame last written into the transform rotation" )
        quaternion _writtenGravityFrame{};

        PROPERTY( NoSave )
        PhysicsCharacterState3D _state;
        PROPERTY( NoSave )
        float32 _frameMoveScale                SW_GUARDED_BY( _physicsStep ); ///< 이번 물리 프레임의 이동 계수
        PhysicsCommandSlot<CharacterCommand3D> _commandSlot;                  ///< 입력 칸 — 이동 요청 · 대기(`PhysicsBodyStorageSubsystem::getCommandPool`)
        SW_DEV_MEMBER( ThreadRole )
        _physicsStep; ///< 물리 스텝 역할 — 이번 프레임 속도 · 공중 속도는 onPrePhysicsStep 만 만진다(잠금이 아니라 분석용 능력)
        PROPERTY( NoSave )
        float3 _frameRootMotionVelocity SW_GUARDED_BY( _physicsStep ); ///< 이번 물리 프레임의 스텝마다 더할 루트 모션 속도
        PROPERTY( NoSave )
        float3 _frameSurfaceVelocity SW_GUARDED_BY( _physicsStep ); ///< 이번 물리 프레임의 면 속도
        PROPERTY( NoSave )
        atomic<float32> _reportedMoveScale; ///< 감시 값 `Surface.MoveScale` 이 읽는 사본 — 물리 스텝이 쓰고 게임 스레드가 읽는다
        PROPERTY( NoSave )
        PhysicsFieldSample _frameField; ///< 이번 물리 프레임의 필드(`onPhysicsFrameBegin` 이 옮긴다)
        PROPERTY( NoSave )
        float3 _frameClimbVelocity; ///< 이번 물리 프레임의 오르기 속도(`_bFrameClimb` 일 때)
        PROPERTY( NoSave )
        float3 _frameDriveVelocity; ///< 이번 물리 프레임의 이동기 지정 속도(`_bFrameDrive` 일 때)
        PROPERTY( NoSave )
        float3 _queuedStepVelocity SW_GUARDED_BY( _physicsStep ); ///< 이번 스텝에 넣은 이동 속도(수직 포함 — 스텝 기록용)
        PROPERTY( NoSave )
        float32 _queuedStepSeconds SW_GUARDED_BY( _physicsStep ); ///< 이번 스텝에 넣은 이동의 길이(초). 0 이면 넣지 않았다 — `onPostPhysicsStep` 이 읽고 비운다
        PROPERTY( NoSave )
        float3 _olderPosition; ///< 앞 스텝의 또 앞 자리. 미룬 스텝이 있는 프레임의 그림이 읽는다(`PhysicsDeferredStep`)
        PROPERTY( NoSave )
        float3 _previousPosition;
        PROPERTY( NoSave )
        float3 _worldScale; ///< 트랜스폼의 월드 배율(변경 번호가 바뀔 때만 다시 읽는다)
        PROPERTY( NoSave )
        quaternion _worldRotation; ///< 트랜스폼의 월드 회전(바닥이 돈 각을 얹어 쓴다). 변경 번호가 같으면 그대로다
        PROPERTY( NoSave )
        float32 _pendingGroundYaw; ///< 마지막 쓰기 뒤 디딘 바닥이 위 축 둘레로 돈 각(rad) — 다음 트랜스폼 쓰기에 얹는다
        PROPERTY( NoSave )
        atomic<float32> _arrRequestedHeight[kEnumCount<CharacterHeightSource>]; ///< 까닭마다 높이 조정(m, `setHeightOffset`) — 아무 스레드가 쓰고 물리 프레임 시작이 읽는다
        PROPERTY( NoSave )
        float32 _appliedHeightOffset; ///< 백엔드 캡슐을 지은 높이 조정의 합(m) — `getScaledCapsule` 이 더한다
        PROPERTY( NoSave )
        float3 _motionDisplayOffset; ///< 손으로 돌리는 캐릭터의 그리기 자리에 더한다(`setMotionDisplay`)
        PROPERTY( NoSave )
        float32 _motionDisplayAlpha; ///< 손으로 돌리는 캐릭터의 그리기 보간 비
        PROPERTY( NoSave )
        uint8 _bFrameClimb : 1; ///< 이번 물리 프레임에 오르기 요청이 있다
        PROPERTY( NoSave )
        uint8 _bStepClimb : 1; ///< 이번 스텝을 오르기로 움직였다(점프 · 발사가 없었다)
        PROPERTY( NoSave )
        uint8 _bFrameDrive : 1; ///< 이번 물리 프레임은 이동기가 속도를 통째로 정한다(활강 · 로프 · 파쿠르 · 보드)
        PROPERTY( NoSave )
        uint8 _bManualSimulation : 1; ///< 물리 고정 스텝 대신 `simulateMotion` 이 걸음을 돌린다
        /// 기본 켬(감사 S-7) — 트리거 · 천이 캐릭터를 느낀다. 캐릭터끼리 막는 것은 씬의 캐릭터 대 캐릭터 충돌이 한다(속 바디와 상관없다).
        PROPERTY( Category = "Character", DisplayName = "Inner Body", Tooltip = "Keep a kinematic capsule body on the character so triggers, cloth and sensors feel it (it also pushes dynamic bodies harder)" )
        uint8 _bInnerBody : 1;
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: stood on a floor after the last step" )
        uint8 _bGrounded : 1; ///< 마지막 스텝 뒤 바닥을 딛고 있었다(`_state._bGrounded` — 복원한 뒤 첫 스텝 앞에도 이동기가 읽는다)
        /// 기본 끔 — 켜면 낮은 단계의 충돌 · 입력 반응이 주기만큼 성기다. 점프 · 발사 · 멈춤은 다음 이동까지 기다리고, 쉬는 프레임에만 있던 필드 · 오르기 요청은 듣지 않는다.
        PROPERTY( Category = "Character", DisplayName = "Significance Move", Tooltip = "Move once per significance frame period (in fixed steps) instead of every step while the Significance component rates this object low" )
        uint8                  _bSignificanceMove : 1;
        [[maybe_unused]] uint8 _reserved          : 1;
        PROPERTY( NoSave )
        CharacterMoveSpan _moveSpan; ///< 지금 이동이 덮는 스텝(`_bSignificanceMove`). 물리 스텝만 쓴다
        PROPERTY( NoSave )
        Subscription::Target<> _suspensionTarget; ///< `suspend` 가 낸 구독 — 맨 끝이라 먼저 닫힌다
    };

    /**
     * @class ICharacterMoveListener
     * @brief 캐릭터 컨트롤러의 물리 스텝 하나가 끝날 때마다 받는 창구입니다. 이동 디버거의 스텝 기록(`movement.history`)이 건다.
     * @details 기록(캐릭터마다 고리 · 켜고 끄기)은 개발 도구 `Dev/Tools/World/Interface/CharacterMoveHistorySubsystem` 이 들고 이 칸에 건다. 배포 구성은 칸이 비어
     *          스텝마다 칸 읽기 하나로 끝난다(언리얼 CharacterMovement `p.VisualizeMovement` 자리). 물리 워커에서 캐릭터마다 동시에 불릴 수 있다.
     */
    class SW_API ICharacterMoveListener
    {
    public:
        virtual ~ICharacterMoveListener() = default;
        /** @brief @p character 의 스텝이 끝났습니다. @p stepVelocity 는 백엔드에 넘긴 속도(요청 + 루트 모션 + 면 + 공중 관성, 수직 포함), @p result 는 그 결과입니다. */
        virtual void onCharacterStep( const CharacterControllerComponent& character, const float3& stepVelocity, const PhysicsCharacterState3D& result ) = 0;
        /** @brief @p character 가 소유 오브젝트에서 떨어집니다(게임 스레드). 캐릭터마다 든 것을 놓는다 — 스폰과 제거를 되풀이하는 판에서 사라진 캐릭터의 몫이 쌓이지 않는다. */
        virtual void onCharacterUnregistered( const CharacterControllerComponent& character ) = 0;

        SW_SUBSYSTEM_SLOT_WITH( ICharacterMoveListener, ICharacterMoveListener, build::PresentInDev<SubsystemSlot>, Optional, HostOnly );
    };
} // namespace sw
