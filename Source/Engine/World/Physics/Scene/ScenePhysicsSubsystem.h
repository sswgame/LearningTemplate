/**
 * @file ScenePhysicsSubsystem.h
 * @brief 씬 하나의 강체 물리 — 3D · 2D 물리 씬(처음 쓸 때 만든다), 고정 스텝 누적기, 물리 컴포넌트 레지스트리, 접촉 이벤트를 컴포넌트에 나눠 주기입니다.
 * @details 씬 서브시스템(`ISceneSubsystem`)입니다. 이 .cpp 의 `SW_SCENE_SUBSYSTEM` 줄로 매니저마다 하나 생기고(`manager.getSubsystem<sw::ScenePhysicsSubsystem>()`),
 *          매니저는 프레임 단계 `SceneFrameStep::Physics` 에서 게임 스레드로 `update` 를 한 번 부릅니다. 물리 서비스(`PhysicsSubsystem`)는
 *          매니저의 서비스 묶음(`SceneEngineSubsystems`)에서 받습니다. 2D 콜라이더(`BoxCollider2DComponent`)도 같은 2D 씬의 Box2D 센서 바디이고(유니티 트리거 ·
 *          Godot Area2D 처럼 물리 월드 하나), 에디터 시각화가 훑을 콜라이더 목록(`getColliders2D`)과 연속 콜라이더가 쓸어 낸 겹침(`queueSweptOverlap2D`)을 이 서비스가 듭니다.
 *
 *          프레임 하나: 누적기가 스텝 수 n 을 정한다 → 고정 스텝 그룹 `FrameBegin`(컴포넌트 `onPhysicsFrameBegin`, 틱 스케줄러 `tickFixedStepGroup`) → 연속 콜라이더 쓸기(`sweepContinuousColliders2D`: 모든 콜라이더가
 *          이번 자리로 옮겨진 뒤라 상대의 이동을 안다) → n 번(`onPrePhysicsStep` → 3D · 2D 씬 step → 그 스텝에 깨어 있던 바디의 주인 강체만
 *          자세를 읽는다(`getMovedBodies` · `registerBodyOwner` — 백엔드 일괄 읽기 `readBodyStates` 를 워커 구간으로 나눠 부른다) → `onPostPhysicsStep`,
 *          이벤트를 모은다) → `onPhysicsFrameEnd`(보간 비 `FixedStepContext::getAlpha` 로 보간한 자세. 루트 바디는 `queuePoseWrite` 로 모아 `applyTransformBatch` 한 번에 쓴다).
 *          모은 이벤트는 이 단계에서 나눠 주지 않는다 — `FlushPostPhysics` 단계의 `ScenePhysicsEventsSubsystem` 가 트랜스폼을 펼친 뒤 두 오브젝트의 켜진 컴포넌트에
 *          나눠 준다(막는 접촉은 바디 쌍마다 `onCollision*`, 트리거나 겹침 전용 바디가 낀 겹침은 `PhysicsOverlapTracker` 가 오브젝트 쌍으로 모은 진입 · 이탈만 `onOverlap*` — 이탈 먼저; 언리얼 Chaos 의
 *          지연 충돌 알림 `DispatchPendingCollisionNotifies` · 유니티 `OnCollision*` 이 시뮬레이션 뒤 한 자리에서 도는 것과 같다). 이벤트의 사용자 값은 오브젝트 id 입니다 — 컴포넌트가 아닌 코드(래그돌 빌더)가
 *          만든 바디도 사용자 값에 오브젝트 id 를 실으면 그 오브젝트가 이벤트를 받습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/Component/SceneTransformWrite.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Collision/PhysicsContactTracker.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsBodyType.h"
#include "Engine/World/Physics/Scene/DebrisBudget.h"
#include "Engine/World/Physics/Scene/PhysicsOverlapTracker.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct PhysicsSettings;
    struct FixedStepClockGroup;

    class FixedStepContext;

    struct CollisionInfo;
    struct OverlapInfo;

    class BoxCollider2DComponent;
    class Component;
    class DevCounter;
    class GameObject;
    class GameObjectManager;
    class ScopedStructuralFreeze;
    class IPhysicsDebugRenderer;
    class PhysicsComponent;
    class PhysicsSubsystem;
    class SceneStreamingSubsystem;
    class SceneTimeClocks;
    class StateIO;
    template <typename TDimension>
    class RigidBodyMotion;

    /**
     * @struct ContactStayListener
     * @brief 접촉 · 겹침 유지(Stay)를 받는 함수 둘입니다. `ScenePhysicsSubsystem::registerContactStayListener` 로 올린 컴포넌트만 유지를 받습니다(감사 S-1).
     * @details 유지는 닿은 쌍마다 스텝마다 나와 거의 아무도 듣지 않는데 비싸다 — 언리얼 `bNotifyRigidBodyCollision` · Godot `contact_monitor` 처럼 켠 쪽만 만든다.
     *          `Component` 의 가상 함수로 두지 않아 올리지 않고 재정의만 해서 조용히 못 받는 모양을 쓸 수 없다. 인터페이스 기반이 아니라 함수인 까닭은
     *          REFLECT 타입이 두 번째 기반을 가질 수 없어서다. 시작 · 끝은 지금처럼 `Component::onCollision*` · `onOverlap*` 이다.
     */
    struct ContactStayListener
    {
        void ( *_pOnCollisionStay )( Component& self, const CollisionInfo& collision ){ nullptr }; ///< 막는 접촉이 스텝 하나 이어졌다(유니티 `OnCollisionStay`). 안 들으면 nullptr
        void ( *_pOnOverlapStay )( Component& self, const OverlapInfo& overlap ){ nullptr };       ///< 겹친 채로 스텝 하나가 지났다(유니티 `OnTriggerStay`, 쓸어 낸 겹침은 없다). 안 들으면 nullptr
    };

    /**
     * @brief 연속 콜라이더가 한 프레임에 쓸고 지나간 상대 하나입니다(`BoxCollider2DComponent` 의 연속 판정).
     * @details Box2D 센서는 연속 충돌이 없다 — 지난 자리에서 지금 자리까지 셰이프를 쓸어(`shapeCastAll`) 지나친 것을 이것으로 알린다. 지금 자리에서도
     *          겹친 것은 센서가 시작을 내므로 여기 넣지 않는다. 나눠 줄 때 시작과 끝을 함께 낸다(지나쳤다).
     */
    struct SweptOverlap2D
    {
        PhysicsBodyHandle _selfBody{};
        PhysicsBodyHandle _otherBody{};
        uint64            _selfUserData{ 0 };
        uint64            _otherUserData{ 0 };
        float32           _hitFraction{ 1.0f }; ///< 쓸린 길에서 닿은 시점(0..1)
        bool              _bSelfTrigger{ false };
        bool              _bOtherTrigger{ false };
    };

    /** @brief 연속 콜라이더 쓸기(`BoxCollider2DComponent::sweepPassedBodies`)의 임시 그릇 모음입니다. 씬 하나가 쥐고 콜라이더가 차례로 쓴다(쓰는 쪽이 지운다). */
    struct SweepScratch2D
    {
        vector<PhysicsCastHit2D>  _listHit;       ///< `shapeCastAll` 결과
        vector<PhysicsBodyHandle> _listAtEnd;     ///< 도착 자리에서 겹친 바디
        vector<SweptOverlap2D>    _listSwept;     ///< 이번 콜라이더가 모은 쓸린 겹침
        vector<uint64>            _listMovedBody; ///< 이번 프레임에 움직인 콜라이더의 바디(`packed`, 오름차순) — 움직인 바디는 2) 가 따로 잰다
    };

    /** @brief 접촉 · 겹침의 시작과 끝 하나입니다(물리 접촉 디버거가 읽는 고정 용량 기록 — `ScenePhysicsSubsystem::collectContactLog`). 유지는 남기지 않는다(스텝마다 쏟아진다). */
    struct PhysicsContactLogEntry
    {
        uint64              _stepIndex{ 0 };  ///< 이벤트가 나온 프레임의 마지막 스텝 번호
        uint64              _objectA{ 0 };    ///< 바디 A 주인 오브젝트 id(바디 사용자 값)
        uint64              _objectB{ 0 };    ///< 바디 B 주인 오브젝트 id
        float3              _point{};         ///< 대표 접촉점(월드, 2D 는 Z=0)
        float3              _normal{};        ///< A 에서 B 쪽 법선
        float32             _impulse{ 0.0f }; ///< 시작 충격량(뉴턴초, 겹침은 0)
        PhysicsContactPhase _phase{ PhysicsContactPhase::Begin };
        uint8               _bOverlap{ SW_FALSE }; ///< 막지 않는 겹침(트리거 · 센서)
        uint8               _bIs2D{ SW_FALSE };
    };

    class ScenePhysicsSubsystem;

    /**
     * @class PhysicsStepClock
     * @brief 씬 물리의 고정 스텝 시계입니다 — 세계 누적기와 세계보다 빠른 객체 시계의 누적기, 스텝 번호. 씬(`IPhysicsScene`)과 이벤트를 모른다.
     * @details 물리 프레임 하나: `prepareGroups`(시계 묶음) → `consumeFrameTime`(묶음마다 스텝 수) → 스텝마다 `beginStep` · `finishStep`.
     */
    class PhysicsStepClock
    {
    public:
        /** @brief 이번 물리 프레임에 고정 스텝을 함께 도는 묶음 하나입니다(세계 · 빠른 시계마다). */
        struct StepGroup
        {
            FixedStepTimer* _pTimer{ nullptr };
            uint64*         _pLastStepSerial{ nullptr }; ///< 이 묶음이 마지막으로 돈 스텝의 번호(누적기와 함께 프레임을 넘긴다)
            float32         _deltaTime{ 0.0f };          ///< 이 물리 프레임에 이 묶음에 흐른 게임 시간
            uint32          _stepCount{ 0 };
            uint16          _clock{ 0 };        ///< 이 묶음의 시계. 0 은 세계 묶음
            bool            _bRunning{ false }; ///< 이 씬 걸음에 이 묶음의 시계가 드는가
        };
        /** @brief 리플레이 키에 싣는 시계의 몫입니다. */
        struct SavedTime
        {
            float32         _accumulator{ 0.0f };
            uint64          _stepCount{ 0 };
            vector<uint16>  _listClock; ///< 빠른 객체 시계와 그 누적기의 남은 시간(같은 자리끼리 짝)
            vector<float32> _listClockAccumulator;
        };

        PhysicsStepClock();

        PhysicsStepClock( const PhysicsStepClock& )            = delete; ///< 묶음이 제 누적기를 가리킨다
        PhysicsStepClock& operator=( const PhysicsStepClock& ) = delete;

        /** @brief 스텝 길이와 프레임당 상한(초)을 맞춥니다. 쌓인 시간은 그대로다. */
        void configure( float32 fixedStep, float32 maxFrameTime );
        /** @brief 쌓인 시간과 빠른 시계의 누적기를 비웁니다. 스텝 번호는 이어진다. */
        void      reset();
        SavedTime save() const;
        /** @brief `save` 의 값으로 되돌립니다. 값이 맞지 않으면 false 이고 아무것도 바꾸지 않습니다. */
        [[nodiscard]] bool restore( const SavedTime& saved );

        /** @brief 세계보다 빠른 시계(@p arrListComponent 에 물리 컴포넌트를 가진 것만)를 모으고 묶음(`getGroups`)과 누적기를 맞춥니다. */
        void prepareGroups( const SceneTimeClocks& clocks, GameSeconds frameTime, span<const vector<PhysicsComponent*>> arrListComponent );
        /** @brief 도는 묶음마다 이번 프레임의 시간을 누적기에 넣어 스텝 수를 정하고, 가장 많은 수를 돌려줍니다. */
        uint32 consumeFrameTime();
        /** @brief 스텝 @p stepIndex 에 서 있는 묶음이 있으면 true 입니다(`IPhysicsScene::beginPartialStep`). */
        bool isPartialStep( uint32 stepIndex ) const;
        /** @brief 고정 스텝 하나를 시작합니다 — 새 일련번호를 매긴다. */
        void beginStep() { ++_stepSerial; }
        /** @brief 묶음 @p group 이 지금 스텝을 돌았다고 적습니다. */
        void finishStep( const StepGroup& group );

        /** @brief 묶음 @p group 의 시계 묶음 값입니다(훅 · 거름이 같은 판정을 쓴다). */
        FixedStepClockGroup makeClockGroup( const StepGroup& group ) const;
        /** @brief 묶음 @p group 의 고정 스텝 훅 문맥입니다. */
        FixedStepContext makeContext( ScenePhysicsSubsystem& physics, const StepGroup& group, float32 fixedStep, uint32 stepIndex, float32 alpha ) const;
        /** @brief 두 오브젝트가 모두 이 씬 걸음에 들지 않는가입니다(겹침 유지를 내지 않는다). */
        bool isPairSteppedOut( const GameObjectManager& manager, uint64 objectA, uint64 objectB ) const;

        const vector<StepGroup>& getGroups() const { return _listStepGroup; }
        const FixedStepTimer&    getTimer() const { return _timer; }
        uint64                   getStepCount() const { return _stepCount; }
        uint64                   getStepSerial() const { return _stepSerial; }
        uint64                   getLastStepSerial( uint16 clock ) const;

    private:
        /** @brief 세계보다 빠른 객체 시계 하나의 고정 스텝 누적기입니다. 시계가 빨라질 때 세계 누적기를 베껴 시작합니다. */
        struct ClockStepTimer
        {
            FixedStepTimer _timer{};
            uint64         _lastStepSerial{ 0 };
            uint16         _clock{ 0 };
        };

    private:
        FixedStepTimer         _timer;
        uint64                 _stepCount;       ///< 세계 묶음이 돈 고정 스텝 수
        uint64                 _stepSerial;      ///< 모든 고정 스텝의 일련번호(빠른 시계만 도는 것 포함) — 자세 표시 · 이벤트의 스텝
        uint64                 _worldStepSerial; ///< 세계 묶음이 마지막으로 돈 스텝의 일련번호
        vector<ClockStepTimer> _listClockTimer;  ///< 빠른 시계마다의 누적기(`prepareGroups`)
        vector<StepGroup>      _listStepGroup;   ///< 이번 물리 프레임의 묶음. 첫째가 세계 묶음
        vector<uint16>         _listFastClock;   ///< 이번 물리 프레임의 빠른 시계(`FixedStepClockGroup` 이 빌려 본다)
    };

    /**
     * @class PhysicsContactEvents
     * @brief 씬 물리의 접촉 · 겹침 이벤트입니다 — 스텝마다 모으고(`appendStep`) 프레임 끝에 두 오브젝트의 컴포넌트에 나눠 준다(`deliver`). 유지 듣는 쪽 표 · 겹침 추적 · 접촉 기록도 여기 있다.
     */
    class PhysicsContactEvents
    {
    public:
        /** @brief 유지 듣는 쪽 하나입니다(`ScenePhysicsSubsystem::registerContactStayListener`) — 켜짐 · 파괴 대기는 컴포넌트로 본다. */
        struct StayListenerEntry
        {
            Component*          _pComponent{ nullptr };
            ContactStayListener _listener{};
            uint64              _listenerID{ 0 }; ///< 구독이 내릴 것을 찾는 번호
        };
        using StayListenerMap = unordered_map<uint64, vector<StayListenerEntry>>; ///< 오브젝트 id → 유지 듣는 쪽

        PhysicsContactEvents();
        ~PhysicsContactEvents();

        PhysicsContactEvents( const PhysicsContactEvents& )            = delete;
        PhysicsContactEvents& operator=( const PhysicsContactEvents& ) = delete;

        /** @brief 이벤트 · 겹침 · 나타남 표시를 잊습니다(물리 씬을 내릴 때). 유지 듣는 쪽과 접촉 기록은 남는다. */
        void clear();
        /** @brief 지난 프레임의 이벤트를 비웁니다. */
        void beginFrame();
        /** @brief 방금 돈 스텝의 이벤트를 두 씬(없으면 nullptr)에서 덧붙이고 스텝 경계를 적습니다. */
        void appendStep( const IPhysicsScene3D* pScene3D, const IPhysicsScene2D* pScene2D );
        void queueSweptOverlap2D( const SweptOverlap2D& overlap ) { _listSweptOverlap2D.push_back( overlap ); }
        /** @brief 이번 프레임의 이벤트를 다 모았습니다 — 다음 `deliver` 가 나눠 준다. */
        void markPending() { _bPending = SW_TRUE; }
        bool hasPending() const { return _bPending == SW_TRUE; }
        /** @brief 모은 이벤트를 나눠 줍니다. */
        void deliver( GameObjectManager& manager, const PhysicsStepClock& clock );

        /** @brief 유지 듣는 쪽을 올리고 그 번호를 돌려줍니다. 오브젝트가 없거나, 함수가 둘 다 없거나, 이미 올렸으면 오류를 남기고 없음입니다. */
        [[nodiscard]] optional<uint64> addStayListener( Component& component, const ContactStayListener& listener );
        /** @brief 유지 듣는 쪽을 내리고 그 오브젝트 id 를 돌려줍니다. */
        uint64                 removeStayListener( uint64 listenerID );
        bool                   hasStayListener( uint64 objectID ) const;
        const StayListenerMap& getStayListeners() const { return _mapStayListener; }

        /** @brief 오브젝트 @p objectID 의 첫 바디가 스텝 @p stepSerial 뒤에 생겼다고 적습니다(`ScenePhysicsSubsystem::markObjectSpawned`). */
        void markSpawned( uint64 objectID, uint64 stepSerial );
        /** @brief 일부만 흐른 스텝에서 서 있던(@p filter) 오브젝트의 나타남을 한 스텝 미룹니다 — "안에서 생김" 은 그 바디가 처음 든 스텝이다. */
        void delaySpawned( const IPhysicsStepFilter& filter );

        const vector<PhysicsContactEvent3D>& getFrameEvents3D() const { return _listFrameEvent3D; }
        const vector<PhysicsContactEvent2D>& getFrameEvents2D() const { return _listFrameEvent2D; }
        const PhysicsOverlapTracker&         getOverlapTracker() const { return _overlapTracker; }
        void                                 collectLog( vector<PhysicsContactLogEntry>& outListEntry ) const;

    private:
        /** @brief 첫 바디가 생긴 오브젝트 하나입니다(`markSpawned`). */
        struct SpawnedObject
        {
            uint64 _objectID{ 0 };
            uint64 _stepSerial{ 0 }; ///< 첫 바디가 생길 때의 스텝 일련번호 — 그 바디가 든 첫 스텝은 이 다음이다(서 있던 걸음만큼 민다)
        };
        /** @brief 시작 · 끝 접촉 고리입니다(정의는 .cpp — 링 헤더를 다이어트한 이 헤더에 끌어오지 않는다). */
        struct ContactLog;

        /** @brief 3D · 2D 이벤트를 두 오브젝트의 켜진 컴포넌트에 나눠 줍니다. 듣는 쪽 사본이 날 포인터라 콜백 동결 @p freeze 안에서만 부른다. */
        void dispatch( GameObjectManager& manager, const PhysicsStepClock& clock, const ScopedStructuralFreeze& freeze );
        /** @brief 이벤트 하나를 한 쪽(@p selfUserData)에서 본 것으로 그 오브젝트의 컴포넌트에 줍니다. */
        void deliverEvent( GameObjectManager& manager, uint64 selfUserData, uint64 otherUserData, PhysicsBodyHandle selfBody, PhysicsBodyHandle otherBody,
                           const float3& point, const float3& normal, const hashed_string& otherSurface, float32 impulse, PhysicsContactPhase phase, bool bSelfTrigger,
                           bool bOtherTrigger, bool bOverlap, bool bIs2D, float32 hitFraction, bool bOtherSpawnedInside );
        /** @brief 유지 하나를 그 오브젝트에 올린 듣는 쪽(`registerContactStayListener`)에만 줍니다. 오브젝트가 켜졌는지는 부른 쪽이 봤다. */
        void deliverStay( uint64 selfUserData, GameObject* pOther, PhysicsBodyHandle selfBody, PhysicsBodyHandle otherBody, const float3& point, const float3& normal,
                          const hashed_string& otherSurface, float32 impulse, bool bSelfTrigger, bool bOtherTrigger, bool bOverlap, bool bIs2D );
        /** @brief 오브젝트 @p objectID 의 첫 바디가 처음 시뮬레이션에 든 스텝이 @p step 이면(@p lastStepSerial 은 마지막 스텝) true 입니다(나눠 주는 동안 — `dispatch`). 같은 프레임의 뒤 스텝에 걸어 든 것은 아니다. */
        bool isSpawnedInStep( uint64 objectID, uint64 step, uint64 lastStepSerial ) const;

    private:
        vector<PhysicsContactEvent3D> _listFrameEvent3D;
        vector<PhysicsContactEvent2D> _listFrameEvent2D;
        vector<size_t>                _listStepEventEnd3D;    ///< 이번 프레임의 스텝마다 그 스텝까지 `_listFrameEvent3D` 에 쌓인 수 — 알림이 온 스텝을 가른다
        vector<size_t>                _listStepEventEnd2D;    ///< 위와 같다(2D)
        vector<SweptOverlap2D>        _listSweptOverlap2D;    ///< 이번 프레임에 연속 콜라이더가 쓸고 지나간 겹침(`beginFrame` 이 비운다)
        vector<PhysicsContactEvent3D> _listDispatchEvent3D;   ///< `dispatch` 가 처리하는 동안의 사본(재사용)
        vector<PhysicsContactEvent2D> _listDispatchEvent2D;   ///< 위와 같다
        vector<SweptOverlap2D>        _listDispatchSwept;     ///< 위와 같다
        PhysicsOverlapTracker         _overlapTracker;        ///< 바디 쌍 겹침 → 오브젝트 쌍 진입 · 이탈 · 유지(겹침을 나누는 유일한 길)
        vector<SpawnedObject>         _listSpawnedObject;     ///< 첫 바디가 생겨 아직 첫 스텝의 나눠 주기를 지나지 않은 오브젝트(`markSpawned`)
        vector<PhysicsOverlapEvent>   _listOverlapTransition; ///< 이번 프레임 진입 · 이탈(`dispatch` 재사용)
        vector<PhysicsOverlapEvent>   _listOverlapStay;       ///< 이번 프레임 겹침 유지(올린 듣는 쪽이 있을 때만, 재사용)
        StayListenerMap               _mapStayListener;       ///< 오브젝트 id → 유지 듣는 쪽(`addStayListener`)
        unordered_map<uint64, uint64> _mapStayListenerObject; ///< 듣는 쪽 번호 → 오브젝트 id(`removeStayListener`)
        vector<StayListenerEntry>     _listStayTarget;        ///< 유지를 나눠 주는 동안의 듣는 쪽 사본(재사용)
        unique_ptr<ContactLog>        _pContactLog;           ///< 시작 · 끝 접촉 고리(진단 — `collectLog`)
        uint64                        _lastStayListenerID;    ///< 마지막으로 준 유지 듣는 쪽 번호(0 은 없음)
        uint8                         _bPending : 1;          ///< 모은 이벤트를 아직 나눠 주지 않았다
    };

    template <typename TOwner>
    class WorkerIdleKey; ///< `Core/Base/PassKey.h` — 선언만 쓴다(헤더 포함 상한)

    /**
     * @class ScopedPhysicsRead
     * @brief 물리 씬을 워커가 함께 읽는 구간의 표입니다(이동 전용) — 스텝 밖에서만 열리고, 열린 동안 씬은 읽기 창(`const IPhysicsScene*`, const 함수만)으로만 보인다.
     * @details 씬 하나는 한 스레드가 다룬다는 계약(`IPhysicsScene.h`)에 읽기 구간을 더한다: 두 백엔드 모두 스텝 밖 읽기 전용 질의를 여러 스레드에서 불러도 된다
     *          (2D 는 스텝 중 읽기를 단언으로 막고, 3D 는 잠금 있는 질의 인터페이스만 쓴다). 가림 · 시야 · 발자국 질의를 워커에 넘길 때
     *          워커에는 이 표가 내준 질의 창만 건넨다. 닫기(`ScenePhysicsSubsystem::closeReadScope`)는 워커를 기다린 뒤 하고, 그 답인 증표(`WorkerIdleKey<ScenePhysicsSubsystem>`)가 있어야
     *          씬을 고치는 길(스텝)이 돈다 — 경로 줄의 `Fence` 와 같은 형식이다. 닫지 않고 버리면 검사 구성에서 멈춘다.
     *          유니티 `RaycastCommand`(잡 질의) · 언리얼 물리 씬 읽기 잠금 자리이고, 일괄 질의 API 는 쓰는 곳이 늘면 그 위에 얹는다.
     */
    class SW_API ScopedPhysicsRead
    {
    public:
        ScopedPhysicsRead( ScopedPhysicsRead&& other ) noexcept;
        ScopedPhysicsRead& operator=( ScopedPhysicsRead&& )      = delete;
        ScopedPhysicsRead( const ScopedPhysicsRead& )            = delete;
        ScopedPhysicsRead& operator=( const ScopedPhysicsRead& ) = delete;
        ~ScopedPhysicsRead();

    private:
        friend struct ScopedPhysicsReadTestAccess; ///< 테스트만 비공개 멤버를 본다
        friend class ScenePhysicsSubsystem;
        ScopedPhysicsRead( ScenePhysicsSubsystem& owner, const IPhysicsScene3D* pQuery3D, const IPhysicsScene2D* pQuery2D );

    private:
        ScenePhysicsSubsystem* _pOwner; ///< 닫으면 nullptr
        const IPhysicsScene3D* _pQuery3D;
        const IPhysicsScene2D* _pQuery2D;
    };

    /** @class ScenePhysicsSubsystem @brief 씬 하나의 강체 물리입니다. 파일 머리말 참고. */
    REFLECT( DevOnly )
    class SW_API ScenePhysicsSubsystem final : public ISceneSubsystem
    {
    public:
        REFLECT_BODY( DevOnly );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::snapshotted( 0 );
        /** @brief 서브시스템 이름입니다(씬 범위의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "ScenePhysicsSubsystem", MemoryTag::Physics );
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();

        /**
         * @brief 매니저 @p manager 의 서비스 묶음에 든 물리 서비스로 씬을 만들 물리를 둡니다(소유하지 않음).
         * @details 물리 서비스가 없으면(nullptr) 물리 씬을 만들지 않습니다(설정 표도 없다). 그러면 2D 콜라이더도 겹침을 내지 않습니다.
         */
        explicit ScenePhysicsSubsystem( GameObjectManager& manager );
        ~ScenePhysicsSubsystem() override;

        ScenePhysicsSubsystem( const ScenePhysicsSubsystem& )            = delete;
        ScenePhysicsSubsystem& operator=( const ScenePhysicsSubsystem& ) = delete;

        /** @brief 물리 씬을 모두 내립니다(바디 · 관절 · 캐릭터가 함께 사라진다). 매니저가 비울 때 부릅니다. */
        void onSceneCleared() override;
        /** @brief 바디를 모두 옮깁니다(`IPhysicsScene::applyWorldOffset`) — 컴포넌트가 주인이 아닌 래그돌 · 파편 · 천 바디까지. */
        void onWorldOriginShifted( const float3& delta ) override;
        /** @brief 물리를 진행합니다(`Physics` 단계, 게임 스레드). */
        void update( GameSeconds deltaTime ) override;
        /** @brief 미리보기 정책의 고정 스텝(`ScenePreviewPolicy::_fixedStepOverride`)을 적용합니다. */
        void applyPreviewPolicy( const ScenePreviewPolicy& policy ) override;

        /** @brief 3D · 2D 씬의 바디 · 캐릭터를 선으로 냅니다. */
        void drawDebug( IPhysicsDebugRenderer& renderer ) const;

        /** @brief 2D 콜라이더를 목록에 넣습니다(`BoxCollider2DComponent::onRegister`). 이미 있으면 아무것도 하지 않습니다. */
        void registerCollider2D( BoxCollider2DComponent* pCollider );
        /** @brief 2D 콜라이더를 목록에서 뺍니다. 멱등입니다. */
        void unregisterCollider2D( BoxCollider2DComponent* pCollider );
        /** @brief 등록된 2D 콜라이더 목록입니다(순서 없음, 편집 중에도 있다). 에디터 시각화가 씬 전체를 훑지 않고 이것을 봅니다. */
        const vector<BoxCollider2DComponent*>& getColliders2D() const { return _listCollider2D; }
        /** @brief 연속 콜라이더가 쓸고 지나간 겹침을 이번 프레임에 나눠 줄 목록에 더합니다(`sweepContinuousColliders2D` 안, 콜라이더마다 닿은 시점 순서로). */
        void queueSweptOverlap2D( const SweptOverlap2D& overlap ) { _contacts.queueSweptOverlap2D( overlap ); }
        /** @brief 연속 콜라이더의 쓸기가 쓰는 그릇입니다(콜라이더마다 하나씩 쥐지 않고 씬 하나가 쥔다 — 쓸기는 게임 스레드에서 차례로 돈다). */
        SweepScratch2D& getSweepScratch2D() { return _sweepScratch2D; }

        /** @brief 3D 씬입니다. 처음 부를 때 생성자로 받은 물리 서비스(`PhysicsSubsystem`)로 만듭니다. 서비스가 없으면 nullptr 입니다. */
        IPhysicsScene3D* getScene3D();
        /** @brief 2D 씬입니다. 처음 부를 때 만듭니다. */
        IPhysicsScene2D* getScene2D();
        /** @brief 3D 씬이 이미 있으면 그것을, 없으면 nullptr 입니다(만들지 않는다). */
        IPhysicsScene3D* findScene3D() const { return _pScene3D.get(); }
        /** @brief 2D 씬이 이미 있으면 그것을, 없으면 nullptr 입니다. */
        IPhysicsScene2D* findScene2D() const { return _pScene2D.get(); }
        /** @brief 차원 @p TDimension 의 씬입니다(`getScene3D` · `getScene2D`). 두 차원이 함께 쓰는 템플릿 코드가 부릅니다. */
        template <typename TDimension>
        typename TDimension::Scene* getScene()
        {
            if constexpr ( std::is_same_v<TDimension, PhysicsDimension3D> )
                return getScene3D();
            else
                return getScene2D();
        }
        /** @brief 차원 @p TDimension 의 씬이 이미 있으면 그것을, 없으면 nullptr 입니다. */
        template <typename TDimension>
        typename TDimension::Scene* findScene() const
        {
            if constexpr ( std::is_same_v<TDimension, PhysicsDimension3D> )
                return findScene3D();
            else
                return findScene2D();
        }
        /**
         * @brief 등록된 컴포넌트의 3D 정적 바디(`PhysicsComponent::appendStaticBodies3D`)만 담은 새 3D 씬을 만듭니다. 플레이 씬(`getScene3D`)과 따로이고 편집 중에도 됩니다.
         * @details 오프라인 베이크(라이트 프로브)의 가림 씬이다 — 바디는 시작 뒤에만 생기므로 편집 중에는 플레이 씬이 없고, 있더라도 움직이는 바디가 섞인다.
         *          만든 뒤의 편집은 이 씬에 들지 않는다(베이크하는 동안의 사본). 물리 서비스가 없으면 nullptr 입니다.
         */
        [[nodiscard]] unique_ptr<IPhysicsScene3D> createStaticScene3D() const;
        /** @brief 물리 서비스의 설정 표입니다. 서비스가 없으면 nullptr 입니다. */
        const PhysicsSettings* findSettings() const;
        /**
         * @brief 충돌 프로필 이름의 레이어 번호입니다. 이름이 비었거나 표에 없거나 물리 설정이 없으면 오류를 남기고(이름마다 한 번) 없음입니다.
         * @details 첫 프로필로 대신하지 않는다. 받은 쪽은 바디를 만들지 않는다(데이터에 프로필 이름을 적어야 한다).
         */
        [[nodiscard]] optional<uint8> resolveLayer( const hashed_string& layerName ) const;
        /**
         * @brief 트레이스 채널 @p traceChannel 로 거르는 질의 필터입니다 — 그 채널을 막는(Block) 질의가 켜진 프로필의 바디만 맞는다(언리얼 `LineTraceByChannel`).
         * @details 설정이 없거나 모르는 · 오브젝트 채널이면 오류를 남기고 nullopt 입니다(모두 맞는 필터로 대신하지 않는다). 쏘는 쪽 무시 칸은 부르는 쪽이 채운다.
         */
        [[nodiscard]] optional<PhysicsQueryFilter> makeTraceFilter( const hashed_string& traceChannel ) const;
        /** @brief 땅 · 발밑을 찾는 질의가 볼 층(걸을 수 있는 세계, 데이터 `PhysicsSettings::_listGroundQueryLayer`)입니다. 물리 서비스가 없으면 맞을 바디도 없어 빈 층입니다. */
        PhysicsLayerMask getGroundQueryLayerMask() const;

        /** @brief 고정 스텝 누적기입니다. 스텝 크기 · 프레임당 상한은 설정 표에서 옵니다. */
        const FixedStepTimer& getStepTimer() const { return _stepClock.getTimer(); }
        /** @brief 지금까지 세계 시계의 바디가 돈 고정 스텝 수입니다. 빠른 객체 시계만 도는 추가 걸음은 세지 않습니다. */
        uint64 getStepCount() const { return _stepClock.getStepCount(); }
        /** @brief 시계 @p clock 의 오브젝트가 드는 묶음이 마지막으로 돈 고정 스텝의 번호입니다(`FixedStepClockGroup::_lastStepSerial` — 강체 칸의 깨어 있음 표시와 견준다). 틱 밖에서도 답한다. */
        uint64 getLastStepSerial( uint16 clock ) const { return _stepClock.getLastStepSerial( clock ); }
        /**
         * @brief 리플레이 키에 실을 물리 상태(고정 스텝 누적기(세계 · 빠른 시계)의 남은 시간 · 스텝 수 · 3D 씬의 시뮬레이션 상태 · 컴포넌트의 스텝 상태)를 @p outBytes 에 씁니다. 틱 밖에서 부릅니다.
         * @details 씬 오브젝트 스냅샷은 자세 · 속도만 든다. 남은 누적 시간이 빠지면 되돌린 뒤 같은 프레임 시간에 스텝 수가 갈리고, 접촉 캐시가 빠지면 첫 스텝의
         *          웜스타트가 달라 궤적이 갈린다. 2D 씬은 Box2D 에 상태를 뜨는 API 가 없어 싣지 않는다(`PhysicsDimension2D::kSupportsSimulationState`).
         *          스냅샷의 자세는 두 스텝 사이를 그린 값이라, 보간의 두 끝(`PhysicsComponent::serializeStepState`)이 빠지면 스텝이 없는 프레임에 쓴 자세가 갈린다.
         *          3D 상태를 뜨지 못하면 false 입니다(이유는 씬이 남긴다).
         */
        [[nodiscard]] bool writeSimulationState( vector<uint8>& outBytes ) const;
        /**
         * @brief `writeSimulationState` 의 바이트를 받습니다. 누적기 · 스텝 수는 바로 되돌리고, 3D 상태는 다음 `step` 에서 바디가 다시 선 뒤(`FrameBegin` 그룹 뒤, 첫 스텝 앞) 되돌립니다.
         * @details 씬 스냅샷 복원(`GameStateSnapshot::readEnvelope`)이 씬을 비운 다음에 부른다 — 비우기가 누적기를 0 으로 돌리고 바디는 컴포넌트가 다음 물리 프레임에 짓는다.
         *          컴포넌트의 스텝 상태는 바로 한 번, 바디가 다시 선 뒤 한 번 더 입힌다 — 첫 물리 프레임 앞의 틱과 상태 해시가 읽고, 다시 지을 때 트랜스폼에서 다시 잡기 때문이다.
         *          입력 상태(`PhysicsComponent::serializeInputState`)는 바로 한 번만 입힌다 — 그 뒤의 틱이 쌓는 입력을 덮지 않는다.
         *          바이트가 잘렸으면 오류를 남기고 false 이며 아무것도 바꾸지 않습니다. 바디 사용자 값은 오브젝트 id 라 문맥의 id 표로 옮긴다.
         */
        [[nodiscard]] bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context );
        /** @brief 마지막 프레임이 낸 3D 접촉 이벤트입니다(스텝 순서). 다음 `step` 까지 그대로입니다. */
        const vector<PhysicsContactEvent3D>& getFrameEvents3D() const { return _contacts.getFrameEvents3D(); }
        /** @brief 마지막 프레임이 낸 2D 접촉 이벤트입니다. */
        const vector<PhysicsContactEvent2D>& getFrameEvents2D() const { return _contacts.getFrameEvents2D(); }
        /** @brief 겹침 추적기입니다 — 오브젝트 쌍의 진입 · 이탈 계약(`PhysicsOverlapTracker`). 감시 값 · 테스트가 읽는다. */
        const PhysicsOverlapTracker& getOverlapTracker() const { return _contacts.getOverlapTracker(); }
        /**
         * @brief 최근 접촉 · 겹침의 시작과 끝(오래된 것부터)을 @p outListEntry 에 채웁니다(먼저 비운다). 고정 용량 고리 — 넘으면 오래된 것이 밀린다.
         * @details 디버그 HUD 는 4 Hz 라 이번 프레임 이벤트만으로는 스친 트리거를 놓친다. 시작 · 끝만 남겨(유지는 빼고) 비용은 그 이벤트의 복사 하나다.
         */
        void collectContactLog( vector<PhysicsContactLogEntry>& outListEntry ) const { _contacts.collectLog( outListEntry ); }

        /**
         * @brief @p component 의 오브젝트에 오는 유지 이벤트를 @p listener 의 함수로 받게 올립니다(보통 `onRegister`). 돌려준 구독이 풀리면 내리고, 오브젝트의 마지막이면 물리 씬의 듣기도 끈다. 오브젝트가 없거나, 함수가 둘 다 없거나, 이미 올렸으면 오류를 남기고 빈 구독입니다.
         * @details 오브젝트의 첫 듣는 쪽이면 물리 씬에 그 오브젝트 id 를 듣는 사용자 값으로 건다(`IPhysicsScene::setContactStayListener`) — 그 오브젝트가 낀 쌍만
         *          유지를 만든다. 나눠 줄 때는 켜진 컴포넌트에만 준다(시작 · 끝과 같은 규칙).
         */
        [[nodiscard]] Subscription registerContactStayListener( Component& component, const ContactStayListener& listener );

        /** @brief 물리 컴포넌트를 단계 목록에 넣습니다(`PhysicsComponent::onRegister`). */
        void registerComponent( PhysicsComponent* pComponent );
        /** @brief 물리 컴포넌트를 뺍니다. */
        void unregisterComponent( PhysicsComponent* pComponent );
        /** @brief 등록된 물리 컴포넌트 수입니다(진단 · 테스트). */
        uint32 getComponentCount() const;
        /** @brief 단계 @p phase 에 등록된 물리 컴포넌트 목록입니다(순서 없음, 편집 중에도 있다). 에디터 시각화가 씬 전체를 훑지 않고 이것을 봅니다. */
        const vector<PhysicsComponent*>& getComponents( PhysicsComponentPhase phase ) const { return _arrListComponent[static_cast<uint32>( phase )]; }

        /**
         * @brief 강체 몸통(`RigidBodyMotion`)을 자기 바디(`getBodyHandle`)의 주인으로 적습니다. 바디를 만든 직후에 부릅니다.
         * @details 스텝마다 백엔드가 깨어 있던 바디 목록(`getMovedBodies`)을 주면 그 바디의 강체 칸(`PhysicsPoseStorageSubsystem`)에만 자세를 쓴다 — 정적 · 잠든 바디는
         *          스텝마다 건드리지 않는다. 표는 바디 칸 번호 → 강체 칸 번호이고, 강체 칸의 바디 핸들과 세대까지 같을 때만 쓴다.
         */
        void registerBodyOwner( const RigidBodyMotion<PhysicsDimension3D>& owner );
        void registerBodyOwner( const RigidBodyMotion<PhysicsDimension2D>& owner );
        /** @brief 바디를 놓기 전에 주인 표에서 뺍니다. 그 칸의 주인이 @p owner 가 아니면 아무것도 하지 않습니다. */
        void unregisterBodyOwner( const RigidBodyMotion<PhysicsDimension3D>& owner );
        void unregisterBodyOwner( const RigidBodyMotion<PhysicsDimension2D>& owner );

        /**
         * @brief 물리 컴포넌트 @p writer 가 이번 프레임 끝 월드 자세를 트랜스폼에 쓰겠다고 넣습니다(`onPhysicsFrameEnd` 안에서만).
         * @details 프레임 훅이 끝나면 부모 없는 쓰기를 `GameObjectManager::applyTransformBatch` 한 번으로 적용하고 펼친 뒤, 부모 있는 쓰기를 펼친 부모 위에
         *          풀어 쓰고(`PhysicsComponent::writeWorldPose`), 쓴 컴포넌트마다 변경 번호를 맞춘다(`markTransformSynced`) — 바디마다 세터 셋 · 월드 합성
         *          하나를 부르지 않고, 부모 바디가 목록에서 뒤에 있어도 자식이 지난 자리의 부모로 풀지 않는다(유니티 `TransformAccessArray` · 언리얼 Chaos 의 결과 일괄 반영).
         */
        void queuePoseWrite( PhysicsComponent& writer, const float3& position, const quaternion& rotation, const float3& scale );
        /**
         * @brief 이번 스텝의 3D 캐릭터 이동 하나를 넣습니다(`onPrePhysicsStep` 안에서만). 모든 단계의 `onPrePhysicsStep` 뒤, 씬 step 앞에 한 번에 움직인다
         *        (`IPhysicsScene3D::moveCharacters`, 감사 S-8) — 결과는 `onPostPhysicsStep` 에서 `getCharacterState` 로 읽는다.
         */
        void queueCharacterMove( PhysicsCharacterHandle character, const float3& velocity );

        /**
         * @brief 마지막 `step` 이 모은 접촉 이벤트를 나눠 줍니다(`ScenePhysicsEventsSubsystem::update`, `FlushPostPhysics` 단계). 나눠 줄 것이 없거나 이미 나눠 줬으면 아무것도 하지 않습니다.
         * @details 처리가 트랜스폼을 옮기면 PostPhysics 틱 전에 펼친다 — 병렬 틱은 더티 월드를 합성하지 않고 캐시만 읽는다.
         */
        void deliverFrameEvents();

        /**
         * @brief 이 씬의 파괴 오브젝트들이 든 떨어진 덩어리 바디 장부입니다(물리 설정 `_maxDebrisBodyCount` 예산 — `DebrisBudget`).
         * @details 씬마다 따로 든다 — 한 프로세스에 월드가 여럿이면(가상 서버 하니스) 한 월드의 파편이 다른 월드의 예산을 먹지 않게. 프레임 끝 훅 앞에 한 번 고른다.
         */
        DebrisBudget& getDebrisBudget() { return _debrisBudget; }

    private:
        friend struct ScenePhysicsSubsystemTestAccess; ///< 테스트만 비공개 멤버를 본다
        friend class PhysicsComponent;                 ///< 첫 바디를 알린다(`markObjectSpawned`) — 나타남 표시는 바디를 만드는 쪽만 적는다

        /**
         * @brief 오브젝트 @p objectID 의 첫 바디(등록 뒤 처음 만든 바디 · 캐릭터)가 막 생겼다고 적습니다(`PhysicsComponent::markBodyCreated`).
         * @details 그 바디가 든 첫 스텝의 겹침 진입은 "안에서 생김" 이다(`OverlapInfo::_bOtherSpawnedInside`). 프레임 수가 아니라 스텝으로 재므로 스텝이 없는 프레임(높은 프레임률)이
         *          몇이 끼어도 표시가 남는다. 다시 켜짐 · 다시 짓기 · 스트리밍 쥠 풀림은 첫 바디가 아니라 적지 않는다.
         */
        void markObjectSpawned( uint64 objectID ) { _contacts.markSpawned( objectID, _stepClock.getStepSerial() ); }
        /** @brief 열린 읽기 구간이 없음을 확인하고(검사 구성 단언) 씬을 고쳐도 된다는 증표를 만듭니다 — 스텝이 이것을 받는다. */
        WorkerIdleKey<ScenePhysicsSubsystem> makeWriteFence() const;
        /** @brief 3D · 2D 월드를 고정 스텝 하나만큼 돌립니다. 읽는 워커가 없다는 증표가 있어야 부를 수 있다. */
        void stepWorlds( const WorkerIdleKey<ScenePhysicsSubsystem>& fence, float32 fixedStep );
        /** @brief 유지 듣는 쪽의 구독이 풀렸습니다(`registerContactStayListener`). */
        void releaseContactStayListener( uint64 listenerID );
        /**
         * @brief 이번 프레임에 움직인 2D 콜라이더를 모으고, 그 가운데 연속 콜라이더가 지나친 것을 쓸어 냅니다(`BoxCollider2DComponent::sweepPassedBodies`).
         * @details 모든 콜라이더의 `onPhysicsFrameBegin` 뒤에 돈다 — 콜라이더 하나의 `onPhysicsFrameBegin` 안에서 쓸면 상대가 아직 지난 자리인지 이번 자리인지가
         *          목록 순서로 갈리고, 함께 움직인 상대의 이동을 뺄 수 없다(길을 가로질러 건너간 유닛을 놓친다).
         */
        void sweepContinuousColliders2D();
        /** @brief 설정 표의 스텝 크기 · 상한을 누적기에 한 번 맞춥니다. */
        void configureOnce();
        /** @brief 움직인 바디의 자세를 읽는 프레임 버퍼입니다(용량을 프레임마다 재사용한다). 세 목록은 같은 자리끼리 짝이다. */
        template <typename TDimension>
        struct PoseReadBuffer
        {
            vector<PhysicsBodyHandle>            _listBody;
            vector<uint32>                       _listPoseSlot; ///< 강체 칸 번호(`PhysicsPoseStorageSubsystem`)
            vector<PhysicsBodyState<TDimension>> _listState;
        };
        /**
         * @brief 씬 @p scene 이 마지막 스텝에 움직였다고 한 바디 가운데 강체 칸(@p listPoseSlot)이 확인된 것을 모아, 워커 구간마다 백엔드 일괄 읽기(`readBodyStates`)와
         *        강체 칸 쓰기(`PhysicsBodyPage::applySteppedPose`)를 합니다(.cpp 에서만 쓴다). 칸끼리 겹치지 않아 구간끼리 겹치지 않는다 — 컴포넌트는 건드리지 않는다.
         */
        template <typename TDimension>
        void readMovedBodies( const vector<uint32>& listPoseSlot, const IPhysicsScene<TDimension>& scene, PoseReadBuffer<TDimension>& buffer );
        /** @brief `queuePoseWrite` 로 모은 쓰기를 적용합니다(그 머리말의 순서). 줄이 쓰는 컴포넌트 날 포인터를 들므로, 쓰기를 올린 고정 스텝과 같은 콜백 동결 @p freeze 안에서 부른다. */
        void applyPoseWrites( const ScopedStructuralFreeze& freeze );
        /**
         * @brief 바닥(스트리밍 셀)이 없는 자리의 동적 바디 · 캐릭터를 쥐고, 셀이 오른 자리의 것을 풉니다(`PhysicsComponent::_bStreamingHeld`, `SceneStreamingSubsystem::isFloorMissing`).
         *        셀이 내려간 후보만 몸 모양을 아래로 쓸어(`PhysicsSettings::_streamingFloorProbeDistance`, 땅 질의 층) 받쳐 줄 충돌(위를 보는 면)이 있으면 쥐지 않는다.
         * @details 스트리밍은 물리보다 아래 층이라 물리가 묻는다. 셀을 스트리밍하지 않는 씬은 쥔 것이 없으면 아무것도 하지 않는다.
         *          자리마다의 답은 움직인 것(`SceneMoveListener`)만, 셀이 오르내린 프레임(`SceneStreamingSubsystem::getFloorSerial`)에는 모두 다시 묻는다 — 선 바디는 프레임마다 묻지 않는다.
         *          바닥 없는 자리의 것만 프레임마다 받침을 쓸어 본다(둘레의 충돌이 바뀔 수 있다).
         */
        void updateStreamingHolds();
        /** @brief @p component 의 자리에 바닥이 있는지 다시 묻고 바닥 없는 자리 목록(`FloorTracking::_listMissing`)을 맞춥니다. 바닥이 있으면 쥔 것을 풉니다. */
        void refreshFloorMissing( PhysicsComponent& component, const SceneStreamingSubsystem& streaming );
        /** @brief @p component 를 바닥 없는 자리 목록에서 빼고 풉니다. 목록에 없으면 할 일이 없습니다. */
        void removeFloorMissing( PhysicsComponent& component );
        /** @brief `restoreSimulationState` 가 맡긴 3D 상태와 컴포넌트 스텝 상태를 되돌리고 비웁니다(`step` 의 `FrameBegin` 그룹 뒤). 맡긴 것이 없으면 할 일이 없습니다. */
        void applyPendingSimulationState();
        /** @brief @p component 의 입력 상태(@p bInputState, `PhysicsComponent::serializeInputState`)나 스텝 상태(`serializeStepState`)를 @p io 로 쓰고 읽습니다. */
        static void serializeComponentState( PhysicsComponent& component, bool bInputState, StateIO& io );
        /** @brief 등록된 컴포넌트마다 `serializeComponentState` 로 쓴 상태를 (주인 id, 컴포넌트 지역 id) 차례로 @p outBytes 에 씁니다. 쓰지 못하면 false 입니다. */
        [[nodiscard]] bool writeComponentStates( bool bInputState, vector<uint8>& outBytes ) const;
        /**
         * @brief `writeComponentStates` 의 바이트 @p bytes 를 컴포넌트에 입힙니다. 주인 id 는 @p mapObjectID(찍을 때 → 지금)로 옮깁니다. 바이트를 읽지 못하면 false 이고 아무것도 바꾸지 않습니다.
         * @param bReport 짝 없는 컴포넌트 · 남은 바이트를 오류로 알릴지입니다. 되돌린 직후의 스텝 상태는 알리지 않는다(바디가 없어 강체가 읽지 않는다).
         */
        [[nodiscard]] bool restoreComponentStates( bool bInputState, span<const uint8> bytes, const unordered_map<uint64, uint64>& mapObjectID, bool bReport );
        /** @brief `queueCharacterMove` 로 모은 이동을 3D 씬에 한 번에 넘기고 비웁니다(스텝마다 `onPrePhysicsStep` 뒤). */
        void flushCharacterMoves( float32 fixedDeltaTime );

        /** @brief 스트리밍을 시작하고 끝낼 때 올라 있는 바디 · 캐릭터의 움직임을 듣거나(@p bTrack) 그만 듣습니다. */
        void trackFloorMoves( bool bTrack );
        /** @brief 스트리밍 바닥 묻기의 상태입니다 — 움직임 구독 · 바닥 없는 자리의 것 · 마지막으로 본 번호(정의는 .cpp). */
        struct FloorTracking;
        /** @brief 지금 있는 물리 씬에 오브젝트 @p objectID 의 유지 듣기를 겁니다. */
        void applyContactStayListener( uint64 objectID, bool bListen );

        /** @brief 프레임 끝 월드 자세 쓰기 하나입니다(`queuePoseWrite`). */
        struct PoseWrite
        {
            PhysicsComponent* _pWriter{ nullptr };
            float3            _position{};
            quaternion        _rotation{};
            float3            _scale{ 1.0f, 1.0f, 1.0f };
        };
        /** @brief 받은 물리 서비스가 있고 올라와 있으면 그것, 아니면 nullptr 입니다. */
        PhysicsSubsystem* findInitializedPhysicsSystem() const;
        /**
         * @brief 이 씬의 고정 스텝(초)을 엔진 설정 대신 @p seconds 로 둡니다. 0 이면 엔진 설정으로 돌아갑니다. 다음 스텝 전에 누적기를 다시 맞춥니다.
         * @details 미리보기 씬 정책(`ScenePreviewPolicy::_fixedStepOverride`)이 부른다. 서브스텝 수 · 프레임당 상한은 그대로 설정 표의 것이다. 음수는 거절하고 오류를 알린다.
         */
        void setFixedStepOverride( Duration step );
        /**
         * @brief (게임 스레드, 스텝 밖) 워커가 함께 읽는 구간을 엽니다(`ScopedPhysicsRead`). 열린 동안 스텝은 돌지 않는다(검사 구성 단언).
         * @details 씬을 만들지 않는다 — 아직 없는 차원은 질의 창이 nullptr 이다.
         */
        [[nodiscard]] ScopedPhysicsRead openReadScope();
        /** @brief (게임 스레드) 워커를 기다린 뒤 구간을 닫고 "읽는 워커 없음" 증표를 돌려줍니다 — 씬을 고치는 길이 이 증표를 받는다. */
        [[nodiscard]] WorkerIdleKey<ScenePhysicsSubsystem> closeReadScope( ScopedPhysicsRead scope );
        /** @brief 지금까지 바닥을 물은 수입니다(움직인 것만 묻는지 보는 테스트 · 진단). */
        const DevCounter& getFloorCheckCount() const;
        /**
         * @brief 프레임 시간만큼 물리를 진행하고 이벤트를 모읍니다(나눠 주기는 `deliverFrameEvents`). 파일 머리말의 순서입니다.
         */
        void step( GameSeconds frameTime );

    private:
        GameObjectManager&                 _manager;             ///< 이 서비스를 가진 매니저(이벤트의 오브젝트 id 를 푼다)
        PhysicsSubsystem*                  _pPhysicsSystem;      ///< 매니저의 서비스 묶음에서 받은 물리 서비스(빌림)
        vector<BoxCollider2DComponent*>    _listCollider2D;      ///< 콜라이더가 자기 자리(`_colliderIndex`)를 든다
        vector<BoxCollider2DComponent*>    _listMovedCollider2D; ///< 이번 프레임에 움직인 콜라이더(연속 판정의 상대 운동, `sweepContinuousColliders2D` 가 다시 채운다)
        vector<PhysicsCastHit3D>           _listCastScratch3D;   ///< 바닥 받침 질의(`hasFloorBelow`)가 `shapeCastAll` 결과를 받는 그릇 — 부르기 전에 쓰는 쪽이 지운다
        vector<PhysicsShapeDesc3D>         _listFloorShape;      ///< `updateStreamingHolds` 가 몸 모양을 담는 버퍼(프레임마다 재사용)
        SweepScratch2D                     _sweepScratch2D;      ///< 연속 콜라이더 쓸기의 임시 그릇들(`getSweepScratch2D`)
        unique_ptr<IPhysicsScene3D>        _pScene3D;
        unique_ptr<IPhysicsScene2D>        _pScene2D;
        vector<PhysicsComponent*>          _arrListComponent[static_cast<size_t>( PhysicsComponentPhase::Count )]; ///< 단계(`PhysicsComponentPhase`)마다 하나. 컴포넌트가 자기 자리(`_physicsIndex`)를 든다
        vector<uint32>                     _listBodyPoseSlot3D;                                                    ///< 3D 바디 핸들의 칸 번호 → 강체 칸 번호(없으면 `PhysicsPoseStorageSubsystem::kInvalidSlot`, `registerBodyOwner`)
        vector<uint32>                     _listBodyPoseSlot2D;                                                    ///< 2D 바디 핸들의 칸 번호 → 강체 칸 번호
        PoseReadBuffer<PhysicsDimension3D> _poseRead3D;                                                            ///< 스텝마다 움직인 3D 바디의 자세 읽기
        PoseReadBuffer<PhysicsDimension2D> _poseRead2D;                                                            ///< 위와 같다(2D)
        vector<PoseWrite>                  _listPoseWrite;                                                         ///< 이번 프레임 끝 자세 쓰기(`queuePoseWrite`)
        vector<PhysicsCharacterMove3D>     _listCharacterMove3D;                                                   ///< 이번 스텝의 캐릭터 이동(`queueCharacterMove`, 재사용)
        vector<SceneTransformWrite>        _listTransformWrite;                                                    ///< 그 가운데 부모 없는 것의 일괄 쓰기(`applyPoseWrites` 가 채운다, 재사용)
        PROPERTY( NoSave )
        PhysicsContactEvents          _contacts; ///< 접촉 · 겹침 이벤트와 유지 듣는 쪽
        PhysicsStepClock              _stepClock;
        vector<uint8>                 _pendingSimulationState3D; ///< 바디가 다시 선 뒤 되돌릴 3D 상태(`restoreSimulationState`)
        vector<uint8>                 _pendingComponentSteps;    ///< 바디가 다시 선 뒤 한 번 더 입힐 컴포넌트 스텝 상태(`restoreComponentStates`)
        unordered_map<uint64, uint64> _mapPendingObjectID;       ///< 그 상태의 찍을 때 오브젝트 id → 지금 id
        unique_ptr<FloorTracking>     _pFloor;                   ///< 스트리밍 바닥 묻기의 상태(`updateStreamingHolds`)
        PROPERTY( NoSave )
        uint32                                                         _openReadScopeCount; ///< 열린 읽기 구간 수(`openReadScope` · `closeReadScope`, 게임 스레드)
        DebrisBudget                                                   _debrisBudget;
        Duration                                                       _fixedStepOverride; ///< 0 이면 엔진 설정의 고정 스텝(`setFixedStepOverride`)
        uint8                                                          _bConfigured     : 1;
        uint8                                                          _bStreamingHolds : 1;       ///< 스트리밍하는 씬이라 바닥을 묻는 중이다(`updateStreamingHolds` — 스트리밍이 끝나면 한 번 모두 푼다)
        unique_ptr<SubscriptionSourceOf<SubscriptionListImpl<uint64>>> _stayListenerSubscriptions; ///< 유지 듣는 쪽(`_contacts`)의 구독 — 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다
    };

    /**
     * @class ScenePhysicsEventsSubsystem
     * @brief 물리 접촉 이벤트를 `FlushPostPhysics` 단계(물리가 쓴 트랜스폼을 펼친 뒤)에서 나눠 주는 씬 서브시스템입니다(`ScenePhysicsSubsystem::deliverFrameEvents`).
     * @details 물리 단계 안의 동기 가상 호출을 시뮬레이션 밖 한 자리로 뺀다 — 처리는 이번 프레임의 펼친 자리를 보고, 그 뒤 PostPhysics 틱이 처리 결과를 본다.
     */
    class SW_API ScenePhysicsEventsSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();
        SW_SUBSYSTEM_NAME( "ScenePhysicsEventsSubsystem", MemoryTag::Physics );
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        /** @brief 물리 서비스(`ScenePhysicsSubsystem`)가 먼저 선다. */
        span<const utf8* const> getSubsystemDependencies() const override;

        explicit ScenePhysicsEventsSubsystem( GameObjectManager& manager );
        /** @brief 마지막 물리 프레임의 이벤트를 나눠 줍니다. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 들고 있는 것이 없다 — 남은 이벤트는 `ScenePhysicsSubsystem` 가 든다. */
        void onSceneCleared() override {}

    private:
        GameObjectManager& _manager;
    };
} // namespace sw
