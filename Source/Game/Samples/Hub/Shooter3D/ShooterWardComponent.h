/**
 * @file ShooterWardComponent.h
 * @brief 병동 무대의 몰입 슈터 규칙 — 쓰러진 동료 일으키기, 처형, 원소 초능력, 해킹 단말, 지키는 수호자와 아이, 몸에 붙는 체력 칸, 이면 세계입니다.
 * @details 플레이어 오브젝트에 붙는다. 입력은 같은 오브젝트 폰의 `Ward*` 버튼만 읽고, 판정은 틱 뒤 게임 스레드에서 한다.
 *          원소 반응은 `ElementStatusComponent`(기본 원소 표), 처형은 `FinisherRule`, 일으키기는 `HealthStateMachine` 의 기절이다. 무중력은 씬의 구역(zero_g)이다.
 *          시나리오: `dev/game/automation/shooter_3d/shooter_3d_ward.scenario.xml`.
 *          shortcut: 혼자 하는 판이라 네트 복제를 하지 않고, 플레이를 시작하면 판을 처음부터 연다. 온라인 판 · 세이브에 넣을 때 복제 칸과 `DeferredStateRestore` 로 올린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"
#include "Game/Framework/Runtime/Character/Combat/FinisherRule.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Samples/Hub/Shooter3D/ShooterWardRules.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ShooterPlayerComponent;

    /** @brief 지금 고른 초능력입니다. 열거 순서가 넘기는 순서다. */
    ENUM()
    enum class ShooterWardPower : uint8
    {
        Electric = 0,
        Fire,
        Ice,
        Count,
    };

    /**
     * @class ShooterWardComponent
     * @brief 병동 무대의 몰입 슈터 규칙을 플레이어에 잇습니다.
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Ward", Tooltip = "Revive, finisher, elemental powers, hacking, guardian and child, body gauge and the otherworld of the ward stage" )
    class ShooterWardComponent : public GameComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ShooterWardComponent );
        /** @brief 상태 칸을 코덱 상태 바이트로만 싣습니다(`io.reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit ShooterWardComponent( GameObject& owner );
        ~ShooterWardComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert ) { io.reflected( *this ); }

        FUNCTION( Watch = "Ward.AllyState", Tooltip = "LifeState name of the downed ally" )
        LifeState getAllyState() const { return _allyHealth.getState(); }
        FUNCTION( Watch = "Ward.GuardianState", Tooltip = "LifeState name of the guardian" )
        LifeState getGuardianState() const { return _guardianHealth.getState(); }
        FUNCTION( Watch = "Ward.GuardianHealth", Tooltip = "Guardian health" )
        float32 getGuardianHealth() const { return _guardianHealth.getHealth(); }
        FUNCTION( Watch = "Ward.GuardianHostile", Tooltip = "1 once the guardian attacks" )
        bool isGuardianHostile() const { return _bHostile == SW_TRUE; }
        FUNCTION( Watch = "Ward.FinisherReady", Tooltip = "1 while the guardian can be finished" )
        bool isFinisherReady() const { return _bFinisherReady == SW_TRUE; }
        FUNCTION( Watch = "Ward.Finishers", Tooltip = "Finishers performed" )
        int32 getFinisherCount() const { return _finisherCount; }
        FUNCTION( Watch = "Ward.Power", Tooltip = "ShooterWardPower name of the selected power" )
        ShooterWardPower getPower() const { return _power; }
        FUNCTION( Watch = "Ward.Charges", Tooltip = "Power charges left" )
        int32 getCharges() const { return _charges; }
        FUNCTION( Watch = "Ward.HackState", Tooltip = "RunState name of the terminal puzzle" )
        RunState getHackState() const { return _hack.getState(); }
        FUNCTION( Watch = "Ward.DoorOpen", Tooltip = "1 once the hacked door has opened" )
        bool isDoorOpen() const { return _bDoorOpen == SW_TRUE; }
        FUNCTION( Watch = "Ward.Otherworld", Tooltip = "1 while the otherworld is active" )
        bool isOtherworld() const { return _bOtherworld == SW_TRUE; }
        FUNCTION( Watch = "Ward.SpineLit", Tooltip = "Lit health segments worn on the body" )
        int32 getSpineLit() const { return _spineLit; }
        FUNCTION( Watch = "Ward.Fate", Tooltip = "0 undecided, 1 the child was rescued, 2 harvested" )
        int32 getFate() const { return _fate; }

    private:
        /** @brief 병동 입력 한 프레임치입니다. */
        struct Command
        {
            bool _bUse{ false };     ///< 눈금 돌리기 · 단말 열기 · 구원
            bool _bUseHeld{ false }; ///< 누르고 있는 동안 동료를 일으킨다
            bool _bCycle{ false };   ///< 다음 눈금판 · 다음 초능력
            bool _bPower{ false };
            bool _bFinish{ false };
            bool _bShift{ false }; ///< 이면 세계 오가기
            bool _bHarvest{ false };
        };

        void update();
        void updateAlly( const float3& eye );
        void updateGuardian( ShooterPlayerComponent& player );
        void updateTerminal( const float3& eye );
        void castPower( const float3& eye );
        void finishGuardian( const float3& eye );
        void decideFate( ShooterPlayerComponent& player );
        void shiftWorld();
        void updateBodyGauge( const ShooterPlayerComponent& player );
        void damageGuardian( float32 amount, float32 poise );
        /** @brief 상자(`ShooterBlockerComponent`) @p handle 을 @p height 만큼 올리고 디렉터가 상자 목록을 다시 모으게 합니다. */
        void moveBlocker( GameObjectHandle handle, float32 height );

    private:
        PROPERTY( Category = "Ward", DisplayName = "Ally" )
        GameObjectHandle _ally{};
        PROPERTY( Category = "Ward", DisplayName = "Guardian" )
        GameObjectHandle _guardian{};
        PROPERTY( Category = "Ward", DisplayName = "Child", Tooltip = "The one the guardian protects" )
        GameObjectHandle _child{};
        PROPERTY( Category = "Ward", DisplayName = "Terminal" )
        GameObjectHandle _terminal{};
        PROPERTY( Category = "Ward", DisplayName = "Door", Tooltip = "Blocker that sinks when the terminal is hacked" )
        GameObjectHandle _door{};
        PROPERTY( Category = "Ward", DisplayName = "Real Wall", Tooltip = "Blocker that stands only in the real world" )
        GameObjectHandle _realWall{};
        PROPERTY( Category = "Ward", DisplayName = "Otherworld Wall", Tooltip = "Blocker that stands only in the otherworld (placed sunk)" )
        GameObjectHandle _otherWall{};
        PROPERTY( Category = "Ward", DisplayName = "Element Objects", Tooltip = "Objects with ElementStatusComponent that the powers hit" )
        vector<GameObjectHandle> _listElementObject{};
        PROPERTY( Category = "Ward", DisplayName = "Hack Dials", Tooltip = "One object per dial; its height shows the position" )
        vector<GameObjectHandle> _listDial{};
        PROPERTY( Category = "Ward", DisplayName = "Spine Segments", Tooltip = "Health segments worn on the body, bottom first" )
        vector<GameObjectHandle> _listSpine{};
        PROPERTY( Category = "Ward", DisplayName = "Hack Targets", Tooltip = "Dial positions (0..3) that open the door" )
        vector<int32> _listHackTarget{};
        PROPERTY( Category = "Ward", DisplayName = "Hack Time", Min = 0.1, Units = s )
        Duration _hackTime{ Duration::fromSeconds( 20 ) };
        PROPERTY( Category = "Ward", DisplayName = "Finisher" )
        FinisherRule _finisher{};
        PROPERTY( Category = "Ward", DisplayName = "Reach", Tooltip = "Distance for reviving, using the terminal and deciding the child's fate", Min = 0.1, Units = m )
        float32 _reach{ 2.5f };
        PROPERTY( Category = "Ward", DisplayName = "Cast Range", Tooltip = "How far a power reaches an element object", Min = 0.1, Units = m )
        float32 _castRange{ 9.0f };
        PROPERTY( Category = "Ward", DisplayName = "Reaction Radius", Tooltip = "The guardian is hit by the reaction of an element object this close", Min = 0.1, Units = m )
        float32 _reactionRadius{ 2.0f };
        PROPERTY( Category = "Ward", DisplayName = "Max Charges", Min = 1 )
        int32 _maxCharges{ 4 };
        PROPERTY( Category = "Ward", DisplayName = "Aggro Radius", Tooltip = "Coming this close to the child turns the guardian hostile", Min = 0.0, Units = m )
        float32 _aggroRadius{ 2.0f };
        PROPERTY( Category = "Ward", DisplayName = "Guardian Speed", Min = 0.0, Units = "m/s" )
        float32 _guardianSpeed{ 1.5f };
        PROPERTY( Category = "Ward", DisplayName = "Guardian Damage", Min = 0.0 )
        float32 _guardianDamage{ 15.0f };
        PROPERTY( Category = "Ward", DisplayName = "Guardian Attack Interval", Min = 0.1, Units = s )
        Duration _guardianAttackInterval{ Duration::fromSeconds( 2 ) };
        PROPERTY( Category = "Ward", DisplayName = "Electric Damage", Tooltip = "Electric cast on a charged object next to the guardian", Min = 0.0 )
        float32 _electricDamage{ 35.0f };
        PROPERTY( Category = "Ward", DisplayName = "Burn Damage", Tooltip = "Fire cast on a burning object next to the guardian", Min = 0.0 )
        float32 _burnDamage{ 30.0f };
        PROPERTY( DefaultName, Category = "Elements", DisplayName = "Electric Stimulus", Tooltip = "Stimulus of the element rules (*.elements.xml) the electric power applies" )
        hashed_string _electricStimulus{ "Electric" };
        PROPERTY( DefaultName, Category = "Elements", DisplayName = "Fire Stimulus", Tooltip = "Stimulus of the element rules the fire power applies" )
        hashed_string _fireStimulus{ "Fire" };
        PROPERTY( DefaultName, Category = "Elements", DisplayName = "Ice Stimulus", Tooltip = "Stimulus of the element rules the ice power applies" )
        hashed_string _iceStimulus{ "Ice" };
        PROPERTY( DefaultName, Category = "Elements", DisplayName = "Charged Status", Tooltip = "Status of an element object that makes the electric power hurt the guardian" )
        hashed_string _chargedStatus{ "Charged" };
        PROPERTY( DefaultName, Category = "Elements", DisplayName = "Burning Status", Tooltip = "Status of an element object that makes the fire power hurt the guardian" )
        hashed_string _burningStatus{ "Burning" };

        PROPERTY( RuntimeState )
        HealthStateMachine _allyHealth{};
        PROPERTY( RuntimeState )
        HealthStateMachine _guardianHealth{};
        PROPERTY( RuntimeState )
        ShooterHackPuzzle _hack{};
        PROPERTY( RuntimeState )
        Countdown _guardianCooldown{};
        PROPERTY( RuntimeState )
        int32 _charges{ 0 };
        PROPERTY( RuntimeState )
        int32 _finisherCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _spineLit{ 0 };
        PROPERTY( RuntimeState )
        int32 _fate{ 0 };
        PROPERTY( RuntimeState )
        ShooterWardPower _power{ ShooterWardPower::Electric };
        PROPERTY( RuntimeState )
        uint8 _bHostile : 1;
        PROPERTY( RuntimeState )
        uint8 _bFinisherReady : 1;
        PROPERTY( RuntimeState )
        uint8 _bDoorOpen : 1;
        PROPERTY( RuntimeState )
        uint8 _bOtherworld : 1;
        PROPERTY( NoSave )
        Command _command{}; ///< 이번 프레임의 입력 — 틱이 적고 같은 프레임의 틱 뒤가 읽는다
        PROPERTY( NoSave )
        float32 _step{ 0.0f };
    };
} // namespace sw
