/**
 * @file ShooterBodyMovementComponent.h
 * @brief 슈터 아레나의 몸 이동 — 폰의 의도를 읽어 걷기 · 달리기 · 점프 · 중력으로 움직이고 막는 상자에 미끄러집니다. 플레이어와 스켈레톤이 같이 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Samples/Hub/Shooter3D/ShooterBlockerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Subscription;

    /**
     * @brief 움직이는 바닥 하나의 걸음 앞 · 뒤 자세입니다(절대 자리). 씬 없이 계산합니다 — 서버 · 예측 · 재시뮬레이션이 같은 값을 낸다.
     * @details 걸음마다 바닥은 정해진 시각의 자세다 — 한 프레임에 명령이 여럿이어도 명령마다 다른 자세 위에서 걷는다(언리얼 CharacterMovement 의 `MovementBase`).
     *          사라진 바닥은 크기가 0 이라 아무것도 받치지 않는다(목록의 번호는 그대로다). 디렉터의 상태 칸 원소로 실린다(`ShooterGameModeComponent::_listFloorStep`).
     */
    REFLECT()
    struct ShooterFloorStep
    {
        REFLECT_BODY();
        static constexpr float32 kStepHeight        = 0.3f;  ///< 이만큼까지 걸어서 올라선다
        static constexpr float32 kStandingTolerance = 0.05f; ///< 발이 윗면에서 이만큼 안이면 딛고 있다

        PROPERTY()
        float3 _fromPosition{};
        PROPERTY()
        float3 _toPosition{};
        PROPERTY()
        float3 _halfSize{};
        PROPERTY()
        float32 _fromYaw{ 0.0f };
        PROPERTY()
        float32 _toYaw{ 0.0f };

        /** @brief @p feet 가 걸음 뒤의 바닥 위에 서 있으면 true 입니다. */
        bool isStandingAfter( const float3& feet ) const;
        /** @brief 걸음 앞의 발 @p feet 가 바닥에 실려 간 자리입니다. */
        float3 carry( const float3& feet ) const;

        /** @brief 땅에 선 몸 @p feet 가 딛은 바닥에 실려 간 자리입니다. 딛은 바닥이 없으면 그대로입니다. */
        static float3 carryStanding( const vector<ShooterFloorStep>& listFloor, const float3& feet, bool bOnGround );
        /** @brief @p feet 아래의 받쳐 주는 높이입니다(없으면 아레나 바닥 0). @p startHeight 는 걸음을 시작한 발 높이다 — 그보다 걸어 오를 수 없게 높은 윗면은 받치지 않는다. */
        static float32 computeGround( const vector<ShooterFloorStep>& listFloor, const float3& feet, float32 startHeight );
        /** @brief @p feet 가 서 있는 바닥의 번호(1 부터)입니다. 없으면 0 입니다. */
        static uint8 findNumber( const vector<ShooterFloorStep>& listFloor, const float3& feet );
        /** @brief 바닥 자세 (@p position, @p yaw) 기준의 점을 절대 자리로, 절대 자리를 바닥 기준으로 바꿉니다. */
        static float3 toAbsolute( const float3& position, float32 yaw, const float3& local );
        static float3 toLocal( const float3& position, float32 yaw, const float3& absolute );

    private:
        bool isOver( const float3& position, float32 yaw, const float3& feet ) const;
    };
} // namespace sw

namespace sw
{
    struct ControlIntent;

    /** @brief 몸 이동 한 걸음의 입력입니다. 폰 의도에서 만드는 모터 형식이다(`ShooterBodyMovementComponent::makeInput`) — 선에는 의도(`ControlIntent`)가 간다. */
    struct ShooterMoveInput
    {
        float3  _move{ 0.0f, 0.0f, 0.0f }; ///< 월드 XZ 이동(길이 1 이하)
        uint8   _bSprint{ SW_FALSE };
        uint8   _bJump{ SW_FALSE };
        float32 _speedScale{ 1.0f }; ///< 걷기 빠르기 배율(시체를 옮기는 동안 느리다)
        /** @brief 발 자리의 중력 배율입니다(중력 필드 구역). 씬 없이 도는 네트 걸음은 1 그대로입니다(shortcut: 무중력 구역을 온라인 무대에 둘 때 명령에 싣는다). */
        float32 _gravityScale{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 몸 이동의 상태입니다. 같은 상태와 입력이면 서버와 클라이언트가 같은 다음 상태를 낸다(`ShooterBodyMovementComponent::simulate`).
     * @details 복제 객체 · 소유자 상태 바이트는 이 칸 선언이 정한다(`Replicated`, `ReplicatedLayout`). 실수는 양자화하지 않는다 —
     *          예측과 재조정이 서버와 같은 값에서 시작해야 한다. 범위는 NaN · 무한대와 아레나 밖 값을 읽기에서 거절하는 경계다. 칸을 바꾸면 와이어 버전이 바뀐다
     *          (`HubGame::onRegisterReplicatedTypes`).
     */
    REFLECT()
    struct ShooterMoveState
    {
        REFLECT_BODY();

        PROPERTY( Replicated, Min = -100000, Max = 100000 )
        float3 _position{ 0.0f, 0.0f, 0.0f }; ///< 발(절대 — 월드 원점 0 기준. 서버 · 클라이언트의 원점이 달라도 같은 값이다)

        PROPERTY( Replicated, Min = -100000, Max = 100000 )
        float32 _verticalSpeed{ 0.0f };

        PROPERTY( Replicated, Min = 0, Max = 1 )
        uint8 _bOnGround{ SW_TRUE };
    };
} // namespace sw

namespace sw
{
    /**
     * @class ShooterBodyMovementComponent
     * @brief 같은 오브젝트의 `PawnComponent` 의도(이동 축 · 조종 요 · `_jumpButton` · `_sprintButton`)만 읽는 운동학 몸 이동입니다. 물리 바디 없이 아레나 상자 목록으로
     *        충돌합니다(`ShooterArenaMath::resolveCircle`, 바닥 y = 0 과 움직이는 바닥 `ShooterFloorStep`). 플레이어 · 적이 같은 이 코드로 걷는다 — 누가 조종하는지(사람 · 자동 플레이 AI · 적 AI)는 모른다.
     * @details 스스로 틱하지 않습니다 — 같은 오브젝트의 규칙 컴포넌트(`ShooterPlayerComponent` · `ShooterEnemyComponent`)가 자기 틱에서 `stepMovement` 를 불러
     *          한 프레임 안의 순서(이동 → 사격 · 휘두르기 판정)를 정합니다. 자리는 이 컴포넌트가 듭니다(발). 오브젝트 변환에 쓰는 것은 부른 쪽입니다.
     *          멈춤(`suspend` 구독이 하나라도 살아 있음)이면 의도를 버리고 제자리입니다(적이 일어나는 중 · 휘두르는 중 · 움찔).
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Body Movement", Tooltip = "Kinematic walk, sprint, jump and gravity from the pawn intent, sliding on the arena boxes" )
    class ShooterBodyMovementComponent : public Component
    {
    public:
        REFLECT_BODY();
        /** @brief 자기 코덱이 없고 상태 칸은 같은 오브젝트 주인의 코덱 바이트에만 실린다(`ShooterEnemyComponent::serializeState` · `ShooterPlayerComponent::serializeState`). */
        static constexpr bool kStateBytesRoot = true;

        explicit ShooterBodyMovementComponent( GameObject& owner );
        ~ShooterBodyMovementComponent() override = default;

        /**
         * @brief 이번 프레임의 의도로 한 걸음 갑니다(부른 쪽의 틱 — 자기 오브젝트). @p listBox 는 막는 상자, @p listFloor 는 이번 프레임의 움직이는 바닥입니다.
         * @return 이 걸음에서 땅에 내려앉았으면 true 입니다(착지음).
         */
        bool stepMovement( const vector<ShooterArenaBox>& listBox, const vector<ShooterFloorStep>& listFloor, float32 deltaTime );
        /** @brief 의도를 걸음 입력으로 바꿉니다(순수 — 같은 의도면 서버와 클라이언트가 같은 입력을 낸다). 버튼 이름은 폰의 스키마로 찾고, 폰이 없으면 빈 입력입니다. 멈춤은 보지 않습니다. */
        ShooterMoveInput makeInput( const ControlIntent& intent ) const;
        /**
         * @brief 한 걸음의 순수 계산입니다 — 이 컴포넌트의 속도 · 중력 · 반경으로 @p state 에 @p input 을 적용한 다음 상태를 돌려줍니다(멤버는 바꾸지 않는다).
         * @details `stepMovement` 와 네트워크 예측(`ShooterNetPawnComponent` — 서버 시뮬레이션 · 클라이언트 재시뮬레이션)이 이 한 함수를 쓴다. @p outbLanded 는 이 걸음에 내려앉았으면 true.
         */
        ShooterMoveState simulate( const vector<ShooterArenaBox>& listBox, const vector<ShooterFloorStep>& listFloor, const ShooterMoveState& state, const ShooterMoveInput& input, float32 deltaTime, bool& outbLanded ) const;
        ShooterMoveState getState() const;
        /** @brief 상태를 바꿉니다(네트워크가 정한 상태). @p moveVelocity 는 지난 걸음의 수평 속도입니다. */
        void setState( const ShooterMoveState& state, const float3& moveVelocity );
        /**
         * @brief 네트워크가 이 몸을 움직이는가입니다. 켜면 `stepMovement` 는 아무것도 하지 않는다 — 고정 틱의 네트워크 걸음(`ShooterNetPawnComponent`)이 `simulate` · `setState` 로 움직인다.
         * @details 한 프레임에 두 길이 같은 몸을 움직이지 않게 하는 스위치다.
         */
        void setNetDriven( bool bNetDriven ) { _bNetDriven = bNetDriven ? SW_TRUE : SW_FALSE; }
        bool isNetDriven() const { return _bNetDriven == SW_TRUE; }
        /** @brief 그릴 자리에 더하는 오프셋입니다(예측 보정을 녹이는 시각 보정 — `PredictionSmoother`). 시뮬레이션 자리는 바뀌지 않는다. */
        void             setDisplayOffset( const float3& offset ) { _displayOffset = offset; }
        AbsolutePosition getDisplayFeetPosition() const { return AbsolutePosition{ _position + _displayOffset }; }
        /** @brief 빠르기 · 중력 · 반경 · 버튼을 @p source 에서 옮깁니다 — 서버가 세운 몸이 클라이언트가 예측하는 몸과 같은 걸음을 걷는다. */
        void copyTuning( const ShooterBodyMovementComponent& source );
        /** @brief 발을 @p feet 로 옮기고 속도를 0 으로 둡니다(스폰 · 판 다시 시작). 순간 이동 번호가 바뀌어 화면 · 되감기가 두 자리를 잇지 않습니다. */
        void teleport( const AbsolutePosition& feet );
        /** @brief 순간 이동마다 하나씩 오르는 번호입니다(8 비트로 감는다). */
        uint8 getTeleportCount() const { return _teleportCount; }
        /**
         * @brief 멈춰 둡니다 — 구독이 하나라도 살아 있는 동안 의도를 버리고 제자리(수평 속도 0)입니다. 자기 오브젝트의 틱이나 틱 밖 게임 스레드에서 부릅니다.
         * @details 멈추는 까닭(적의 단계 · 입력 초점 …)이 여럿이어도 저마다 자기 구독만 풀어, 남이 멈춘 것을 풀지 않는다(`CharacterControllerComponent::suspend` 와 같은 모양).
         */
        [[nodiscard]] Subscription suspend() { return _suspensionCounter.issue(); }
        bool                       isSuspended() const { return _suspensionCounter.hasLiveSubscription(); }

        /** @brief 발 자리입니다. */
        AbsolutePosition getFeetPosition() const { return AbsolutePosition{ _position }; }
        /** @brief 지난 걸음의 수평 속도(월드, m/s)입니다. */
        const float3& getMoveVelocity() const { return _moveVelocity; }
        /** @brief 몸 속도(수평 걸음 + 수직, m/s)입니다. 슈터 몸은 물리 바디 없이 운동학으로 걸어 엔진 감시 값 `Object.Speed`(강체 · 캐릭터 컨트롤러)가 보지 못한다. */
        FUNCTION( Watch = "Shooter.BodySpeed", Tooltip = "Speed of the shooter body on target (walk plus vertical, m/s)" )
        float32 computeBodySpeed() const { return float3{ _moveVelocity._x, _verticalSpeed, _moveVelocity._z }.getLength(); }
        bool    isOnGround() const { return _bOnGround == SW_TRUE; }
        float32 getRadius() const { return _radius; }
        float32 getWalkSpeed() const { return _walkSpeed; }
        /** @brief 걷기 빠르기를 바꿉니다(웨이브마다 빨라지는 적). */
        void setWalkSpeed( float32 speed ) { _walkSpeed = speed; }
        /** @brief 풀 반환: 속도 · 낙하 · 그리기 오프셋을 비우고 땅에 선 채 멈춘 몸으로 돌립니다. 멈춤(`suspend`)은 건 쪽이 푼다. 자리 · 걷기 빠르기는 꺼낸 쪽(`teleport` · `setWalkSpeed`)이 정합니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

    private:
        PROPERTY( Category = "Movement", DisplayName = "Sprint Button", Tooltip = "Intent button that sprints while held (empty: no sprint)" )
        hashed_string _sprintButton{};
        PROPERTY( Category = "Movement", DisplayName = "Jump Button", Tooltip = "Intent button that jumps when triggered on the ground (empty: no jump)" )
        hashed_string _jumpButton{};
        PROPERTY( Category = "Movement", DisplayName = "Walk Speed", Min = 0.0, Units = "m/s" )
        float32 _walkSpeed{ 5.5f };
        PROPERTY( Category = "Movement", DisplayName = "Sprint Speed", Min = 0.0, Units = "m/s" )
        float32 _sprintSpeed{ 8.5f };
        PROPERTY( Category = "Movement", DisplayName = "Jump Speed", Min = 0.0, Units = "m/s" )
        float32 _jumpSpeed{ 6.0f };
        PROPERTY( Category = "Movement", DisplayName = "Gravity", Min = 0.0, Units = "m/s2" )
        float32 _gravity{ 18.0f };
        PROPERTY( Category = "Movement", DisplayName = "Radius", Tooltip = "Body radius against the blockers", Min = 0.0, Units = m )
        float32 _radius{ 0.35f };

        // 몸의 자리 · 속도는 스냅숏 · 세이브 · 리플레이 키가 되살려야 하는 상태다(빠지면 되살린 플레이어가 원점에 선다).
        PROPERTY( RuntimeState )
        float3 _position{ 0.0f, 0.0f, 0.0f }; ///< 발(절대)
        PROPERTY( RuntimeState )
        float3 _moveVelocity{ 0.0f, 0.0f, 0.0f }; ///< 지난 걸음의 수평 속도
        PROPERTY( Transient )
        float3 _displayOffset; ///< 그릴 때만 더하는 오프셋(예측 보정 녹이기)
        PROPERTY( RuntimeState )
        float32 _verticalSpeed{ 0.0f };
        PROPERTY( RuntimeState )
        uint8 _teleportCount{ 0 }; ///< 순간 이동마다 오른다
        PROPERTY( RuntimeState )
        uint8 _bOnGround : 1;
        PROPERTY( Transient )
        uint8                  _bNetDriven : 1;
        [[maybe_unused]] uint8 _reserved   : 6;
        PROPERTY( Transient )
        SubscriptionCounter _suspensionCounter; ///< `suspend` 가 낸 구독 — 맨 끝이라 먼저 닫힌다
    };
} // namespace sw
