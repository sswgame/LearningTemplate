/**
 * @file CharacterMovementComponent.h
 * @brief 폰 이동입니다. 의도를 같은 오브젝트의 캐릭터 컨트롤러(걷기, 달리기, 점프, 가감속, 몸 방향)로 옮깁니다. 플레이어, NPC, 자동 플레이, 재생이 모두 이것으로 걷습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneTeleportCursor.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterTraversalDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ControlIntent;
    struct MovementConstraint;

    /** @brief 몸이 어디를 보는가입니다. */
    ENUM()
    enum class PawnFacingMode : uint8
    {
        ControlYaw = 0, ///< 조종 요(1인칭과 슈터의 옆걸음)
        MoveDirection,  ///< 움직이는 쪽으로 돈다(3인칭 액션 · NPC)
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 폰 이동이 다음 걸음으로 이어 가는 것 전부입니다 — 컨트롤러의 운동과 이동기의 가감속 · 몸 요 · 매달림. 같은 (상태, 의도, 세계)면 같은 다음 상태다(`CharacterMovementComponent::simulate`).
     * @details 언리얼 `FSavedMove_Character` · 유니티 Netcode 의 예측 고스트 칸 자리다. 칸 선언이 네트워크 바이트이고(`ReplicatedLayout`), 예측이 서버와 같은 값에서 시작해야 하므로 양자화하지 않는다.
     */
    REFLECT()
    struct SW_GAME_API CharacterMoveState
    {
        REFLECT_BODY();

        PROPERTY( Replicated )
        CharacterMotionState _motion{};

        PROPERTY( Replicated, Min = -10000, Max = 10000 )
        float3 _velocity{}; ///< 이동기의 수평 속도(가감속)

        PROPERTY( Replicated )
        Countdown _climbReleaseLeft{}; ///< 범위 검사는 Countdown 을 읽지 못해 Min · Max 를 적지 않는다(적으면 형식 등록이 멈춘다)

        PROPERTY( Replicated, Min = -3.2, Max = 3.2 )
        float32 _facingYaw{ 0.0f }; ///< 몸의 요([-π, π] 로 감은 값)

        PROPERTY( Replicated )
        CharacterTraversalState _traversal{}; ///< 매달림 · 활강 · 로프 · 파쿠르 · 보드 상태
    };
} // namespace sw

namespace sw
{
    /**
     * @class CharacterMovementComponent
     * @brief 의도를 같은 오브젝트의 캐릭터 컨트롤러로 옮깁니다. 걷기, 달리기(버튼 `_sprintButton` 누름), 점프(버튼 `_jumpButton` 발동, 땅에서만), 가감속, 몸 방향을 다룹니다.
     *        NPC 와 플레이어의 움직임이 같은 코드로 움직이게 하는 곳입니다. 언리얼 `UCharacterMovementComponent` 를 플레이어 입력과 경로 따라가기가 함께 쓰는 것과 같습니다.
     * @details 이동 방식은 컨트롤러의 방식(`CharacterMovementMode`)을 따른다 — 언리얼 `UCharacterMovementComponent` 가 방식마다 속도를 고르는 자리다. 헤엄칠 때는 `_swimSpeed` 로, 위아래(의도의 `_moveUp`,
     *          점프 누름은 위)로도 간다. 오르기 구역(`ClimbZoneComponent`)에 겹친 채 벽 쪽으로 밀거나 위를 누르면 오르고, 점프로 벽을 차고 놓는다. 수면에서 점프하면 물 밖으로 뛰어오른다.
     *          활강 · 낙하산 · 로프 · 파쿠르 · 보드는 `CharacterTraversalDef::step` 이 광선으로만 세계를 보며 계산하고, 그동안 컨트롤러는 속도를 통째로 받는다(`_driveVelocity`).
     *          입력은 의도뿐이고 방식 상태(`_traversal` · `_climbReleaseLeft`)는 상태 칸이라 되감기 · 예측이 같은 의도 열로 같은 궤적을 낸다.
     *          PrePhysics 틱에서 폰의 의도를 읽고 `setMoveVelocity` · `jump` 를 부릅니다(컨트롤러 요청은 틱 안에서 불러도 된다). 수평 속도는 목표 속도로
     *          `_acceleration`(목표가 있을 때) · `_deceleration`(멈출 때)만큼 다가갑니다. 그래서 의도가 0/1 로 끊겨도 부드럽게 움직입니다.
     *          컨트롤러가 멈춰 있으면(`CharacterControllerComponent::suspend` — 탑승 · 래그돌) 걷지 않습니다(이어 오던 속도와 컨트롤러 요청을 0 으로 둔다).
     *          네트워크 예측(`setNetDriven`): 켜면 틱이 아무것도 하지 않고, 고정 넷 틱의 걸음(`simulate`)이 컨트롤러까지 움직인다 — 서버 시뮬레이션 · 클라이언트 예측 · 되감아 다시 돌리기가
     *          이 한 함수다(`ShooterBodyMovementComponent::simulate` 와 같은 계약, `ClientPrediction` 이 쓴다). 틱과 걸음이 의도를 이동 입력으로 바꾸는 계산(`advance`)도 하나다.
     */
    REFLECT( Category = "Control", DisplayName = "Character Pawn Movement", Tooltip = "Control intent -> character controller: walk, sprint, jump, facing" )
    class SW_GAME_API CharacterMovementComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit CharacterMovementComponent( GameObject& owner );
        ~CharacterMovementComponent() override = default;

        /** @brief 버튼 이름의 인덱스를 미리 찾아 둡니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 지난 틱에 오르기 구역에 매달려 있었으면 true 입니다. */
        bool isClimbing() const { return _traversal._mode == TraversalMode::ZoneClimb; }
        /** @brief 지금 이동 방식(활강 · 로프 · 파쿠르 · 보드)의 상태입니다. */
        const CharacterTraversalState& getTraversalState() const { return _traversal; }
        /** @brief 이동 방식의 조절 값입니다(저작 칸). */
        const CharacterTraversalDef& getTraversalTuning() const { return _traversalDef; }
        /** @brief 이동 방식의 조절 값을 바꿉니다(게임 스레드, 틱 밖). */
        void setTraversalTuning( const CharacterTraversalDef& tuning ) { _traversalDef = tuning; }
        FUNCTION( Watch = "Traversal.Mode", Tooltip = "Traversal mode of the character (None, Swing, Glide, Ride ...)" )
        string describeTraversalMode() const;
        FUNCTION( Watch = "Traversal.TrickCount", Tooltip = "Tricks landed since the gear was mounted" )
        int32 getTraversalTrickCount() const { return _traversal._trickCount; }
        FUNCTION( Watch = "Traversal.Gear", Tooltip = "Index of the chosen ride gear (0 is the first)" )
        int32 getTraversalGear() const { return _traversal._gearIndex; }
        FUNCTION( Watch = "Traversal.Speed", Tooltip = "Speed of the active traversal mode in m/s (0 while walking)" )
        float32 getTraversalSpeed() const { return _traversal._mode == TraversalMode::None ? 0.0f : _traversal._velocity.getLength(); }
        FUNCTION( Watch = "Traversal.HandContact", Tooltip = "Blend weight of the traversal hand IK target on this character's rig (0 without one)" )
        float32 getTraversalHandContact() const;
        FUNCTION( Watch = "Traversal.FootLift", Tooltip = "Foot lift in m the rig's foot placement uses (shoes plus ride gear, 0 without a rig)" )
        float32 getTraversalFootLift() const;
        FUNCTION( Watch = "Movement.SpeedScale", Tooltip = "Move speed multiplier from every constraint source on target (effects, needs)" )
        float32 getSpeedScale() const;
        /** @brief 지금 수평 속도입니다(애니메이션 · 감시 값이 읽는다). */
        const float3& getHorizontalVelocity() const { return _velocity; }
        /** @brief 몸의 요입니다(라디안). */
        float32 getFacingYaw() const { return _facingYaw; }
        /** @brief 몸의 요를 바로 둡니다(텔레포트 도착). 다음 틱부터 그 요에서 돕니다. 게임 스레드(틱 밖)에서 부릅니다. */
        void setFacingYaw( float32 facingYaw );
        /** @brief 자기 오브젝트가 링크를 넘었으면 걷는 속도와 몸 요를 돌리고 매달림을 놓습니다(속도는 지우지 않는다 — 운동량을 잇는다). */
        void onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link ) override;
        /** @brief 잡은 고정점 · 난간을 원점 이동만큼 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;

        float32        getWalkSpeed() const { return _walkSpeed; }
        void           setWalkSpeed( float32 speed ) { _walkSpeed = speed; }
        float32        getJumpSpeed() const { return _jumpSpeed; }
        void           setJumpSpeed( float32 speed ) { _jumpSpeed = speed; }
        float32        getSprintSpeed() const { return _sprintSpeed; }
        void           setSprintSpeed( float32 speed ) { _sprintSpeed = speed; }
        void           setAcceleration( float32 acceleration ) { _acceleration = acceleration; }
        void           setDeceleration( float32 deceleration ) { _deceleration = deceleration; }
        PawnFacingMode getFacingMode() const { return _facingMode; }
        void           setFacingMode( PawnFacingMode facingMode ) { _facingMode = facingMode; }

        /** @brief 고정 넷 틱이 이 몸을 움직이는가입니다. 컨트롤러도 함께 손으로 돌린다(`CharacterControllerComponent::setManualSimulation`). 게임 스레드, 틱 밖에서 부릅니다. */
        void setNetDriven( bool bNetDriven );
        /** @brief 지금 이동 상태입니다. */
        CharacterMoveState getState() const;
        /** @brief 이동 상태를 바꿉니다(서버가 정한 상태 · 재조정 결과) — 컨트롤러의 자리와 몸 요까지. 게임 스레드, 틱 밖에서 부릅니다. */
        void setState( const CharacterMoveState& state );
        /**
         * @brief @p state 에서 의도 @p intent 로 한 걸음(@p deltaTime)의 다음 상태를 냅니다. 네트가 움직이는 몸만 부릅니다(게임 스레드, 틱 · 물리 스텝 밖).
         * @details 컨트롤러는 끝 상태에 남고 이 컴포넌트의 멤버는 바꾸지 않는다 — 실제 걸음이든 다시 돌린 걸음이든 끝에 `setState` 로 한 번 정한다.
         *          이동 제약(이펙트) · 오르기 구역 · 물리 필드는 지금 값이다(`CharacterControllerComponent::simulateMotion` 과 같은 결정).
         */
        CharacterMoveState simulate( const CharacterMoveState& state, const ControlIntent& intent, float32 deltaTime, CharacterMotionPass pass );
        /** @brief 이동 튜닝(빠르기 · 가감속 · 점프 · 오르기 · 조향 · 버튼)을 @p source 에서 옮깁니다 — 서버가 접속마다 세운 폰이 그 플레이어의 몸과 같은 걸음을 내게 한다. 버튼 번호도 다시 찾는다. */
        void copyTuning( const CharacterMovementComponent& source );

    private:
        /** @brief 의도 한 걸음을 이동 입력으로 바꾸며 @p inoutState 의 가감속 · 매달림 · 몸 요를 나아갑니다. 컨트롤러의 운동(`_motion`)은 읽기만 합니다. 멤버는 바꾸지 않습니다. */
        CharacterMotionInput advance( CharacterMoveState& inoutState, const ControlIntent& intent, const MovementConstraint& constraint, const CharacterControllerComponent& controller,
                                      float32 deltaTime ) const;
        /**
         * @brief 오르기 구역에 있고 매달려야 하면 이번 걸음의 오르기 입력을 @p outInput 에 채우고 true 를 반환합니다.
         * @details 벽 쪽으로 미는 의도 + 위아래 의도가 오르는 세기다. 땅에 선 채 내려가는 쪽이면 매달리지 않는다(걸어 나간다). 점프는 벽을 차고 놓으며(밧줄은 가는 쪽으로) `_climbRelease` 동안 다시 잡지 않는다.
         */
        [[nodiscard]] bool advanceClimb( CharacterMoveState& inoutState, const ControlIntent& intent, const MovementConstraint& constraint, float32 deltaTime, CharacterMotionInput& outInput ) const;
        /** @brief 이동 방식 계산(`CharacterTraversalDef::step`)을 한 걸음 나아가고, 그 방식이 몸을 움직이면 @p outInput 에 지정 속도를 채우고 true 를 반환합니다. */
        [[nodiscard]] bool advanceTraversal( CharacterMoveState& inoutState, const ControlIntent& intent, const MovementConstraint& constraint, const CharacterControllerComponent& controller,
                                             float32 deltaTime, CharacterMotionInput& outInput ) const;
        /** @brief 몸 요 @p facingYaw 를 @p targetYaw 쪽으로 `_turnRate` 만큼 돌린 값입니다. 거의 같으면 그대로입니다. */
        float32 turnToward( float32 facingYaw, float32 targetYaw, float32 deltaTime ) const;
        /** @brief 이미 찾은 컨트롤러(nullptr 이면 운동 없이)로 지금 이동 상태를 만듭니다. 틱이 형제 컴포넌트를 두 번 찾지 않게 한다. */
        CharacterMoveState makeState( const CharacterControllerComponent* pController ) const;
        /** @brief 몸 요를 바꾸고 바뀌었으면 트랜스폼에 씁니다. */
        void applyFacingYaw( float32 facingYaw );
        /** @brief 버튼 이름의 번호를 폰 스키마에서 찾아 둡니다. */
        void resolveButtons();
        /** @brief 이동 방식의 손 · 발 접점과 타는 장비의 발 높이를 같은 오브젝트의 리그에 넣습니다(표시 전용). */
        void applyTraversalContacts( float32 deltaTime );

    private:
        PROPERTY( Category = "Movement", DisplayName = "Sprint Button", Tooltip = "Intent button that sprints while held (empty: no sprint)" )
        hashed_string _sprintButton{};
        PROPERTY( Category = "Movement", DisplayName = "Jump Button", Tooltip = "Intent button that jumps when triggered (empty: no jump)" )
        hashed_string _jumpButton{};
        PROPERTY( Category = "Movement", DisplayName = "Walk Speed", Min = 0.0, Units = "m/s" )
        float32 _walkSpeed{ 4.0f };
        PROPERTY( Category = "Movement", DisplayName = "Sprint Speed", Min = 0.0, Units = "m/s" )
        float32 _sprintSpeed{ 7.0f };
        PROPERTY( Category = "Movement", DisplayName = "Acceleration", Min = 0.0, Tooltip = "How fast the speed rises toward the intent", Units = "m/s2" )
        float32 _acceleration{ 30.0f };
        PROPERTY( Category = "Movement", DisplayName = "Deceleration", Min = 0.0, Tooltip = "How fast the speed falls when the intent stops", Units = "m/s2" )
        float32 _deceleration{ 40.0f };
        PROPERTY( Category = "Movement", DisplayName = "Jump Speed", Min = 0.0, Units = "m/s" )
        float32 _jumpSpeed{ 5.0f };
        PROPERTY( Category = "Movement", DisplayName = "Swim Speed", Min = 0.0, Tooltip = "Speed in a fluid, sideways and up or down", Units = "m/s" )
        float32 _swimSpeed{ 2.5f };
        PROPERTY( Category = "Movement", DisplayName = "Climb Push Off Speed", Min = 0.0, Tooltip = "Horizontal speed of a jump off a ladder, rope or climbable wall", Units = "m/s" )
        float32 _climbPushOffSpeed{ 3.0f };
        PROPERTY( Category = "Movement", DisplayName = "Climb Release Time", Min = 0.0, Tooltip = "Time after a jump off before it can grab a climb zone again", Units = s )
        Duration _climbRelease{ Duration::fromSeconds( 0.3 ) };
        PROPERTY( Category = "Movement", DisplayName = "Turn Rate", Min = 0.0, Tooltip = "How fast the body turns to its facing", Units = "rad/s" )
        float32 _turnRate{ 12.0f };
        PROPERTY( Category = "Movement", DisplayName = "Facing", Tooltip = "Body faces the control yaw (shooter) or the move direction (third person, NPC)" )
        PawnFacingMode _facingMode{ PawnFacingMode::MoveDirection };
        PROPERTY( Category = "Traversal", DisplayName = "Rope Button", Tooltip = "Intent button that fires and holds the rope (empty: no rope)" )
        hashed_string _ropeButton{};
        PROPERTY( Category = "Traversal", DisplayName = "Zip Button", Tooltip = "Intent button that pulls the body to the aimed point (empty: no zip)" )
        hashed_string _zipButton{};
        PROPERTY( Category = "Traversal", DisplayName = "Slide Button", Tooltip = "Intent button held to slide (empty: no slide)" )
        hashed_string _slideButton{};
        PROPERTY( Category = "Traversal", DisplayName = "Ride Button", Tooltip = "Intent button that mounts and dismounts the ride gear (empty: no gear)" )
        hashed_string _rideButton{};
        PROPERTY( Category = "Traversal", DisplayName = "Gear Button", Tooltip = "Intent button that picks the next ride gear while not riding (empty: fixed gear)" )
        hashed_string _gearButton{};
        PROPERTY( Category = "Traversal", DisplayName = "Traversal", Tooltip = "Parkour, parachute, glider, rope and ride gear values" )
        CharacterTraversalDef _traversalDef{};

        PROPERTY( RuntimeState, Category = "Movement", DisplayName = "Velocity", Tooltip = "Runtime: horizontal velocity" )
        float3 _velocity{}; ///< 지금 수평 속도 — 상태 칸이라 스냅샷에서 돌아와도 같은 가감속을 잇는다
        PROPERTY( RuntimeState, Category = "Movement", DisplayName = "Climb Release Left", Tooltip = "Runtime" )
        Countdown _climbReleaseLeft{};

        PROPERTY( Transient )
        SceneTeleportCursor _teleport; ///< 운동을 지우는 순간이동이면 걷는 속도 · 매달림도 지운다
        PROPERTY( RuntimeState )
        float32 _facingYaw{ 0.0f }; ///< 몸의 요
        PROPERTY( Transient )
        optional<int32> _sprintIndex;
        PROPERTY( Transient )
        optional<int32> _jumpIndex;
        PROPERTY( Transient )
        optional<int32> _ropeIndex;
        PROPERTY( Transient )
        optional<int32> _zipIndex;
        PROPERTY( Transient )
        optional<int32> _slideIndex;
        PROPERTY( Transient )
        optional<int32> _rideIndex;
        PROPERTY( Transient )
        optional<int32> _gearIndex;
        PROPERTY( RuntimeState, Category = "Traversal", DisplayName = "Traversal State", Tooltip = "Runtime" )
        CharacterTraversalState _traversal{};
        PROPERTY( Transient )
        uint8                  _bNetDriven : 1; ///< 고정 넷 틱이 움직인다(`setNetDriven`)
        [[maybe_unused]] uint8 _reserved   : 7;
    };
} // namespace sw
