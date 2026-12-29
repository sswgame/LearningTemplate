/**
 * @file TickModeMoverTestComponent.h
 * @brief 틱 모드 동등성 단위 테스트(`TestTickModes.cpp`)가 다는 컴포넌트입니다 — 개발 구성만 코드젠하고 "Add Component" 메뉴에 나오지 않는다.
 * @details 순서에 민감한 상태(곱 · 덧셈을 섞은 값)를 주 틱 · 서브틱 · 틱 중 서브틱 등록 · 해제 · 남의 오브젝트 쓰기로 바꿔, 순서가 하나라도 틀리면
 *          값이 달라지게 한다. 일괄 경로(파도 · 모드)와 기준 길(오브젝트 칸)이 같은 값을 내는지 본다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/thread.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Unit/Engine/World/Object/Component/ComponentTestAccess.h"

namespace sw
{
    /**
     * @brief 주 틱(Normal) · 이른 서브틱(Early) · 늦은 서브틱(Late) · 틱 중에 등록 · 해제하는 뒤 그룹 서브틱을 가진 컴포넌트입니다.
     * @details 이른 → 주 → 늦은 순서가 지켜져야 `_value` 가 맞는다. 주 틱과 늦은 서브틱은 같은 남의 오브젝트(`_pShared`)에 잇따라 쓴다 — 늦은 쪽이 이겨야 한다.
     */
    REFLECT( HideInMenu )
    struct TickModeMoverTestComponent : public Component
    {
        REFLECT_BODY();
        static constexpr uint32 kEarlySubTick   = 1;
        static constexpr uint32 kLateSubTick    = 2;
        static constexpr uint32 kToggledSubTick = 3;

        float32         _value = 1.0f;
        float32         _speed = 1.0f;
        uint32          _frame = 0;
        SceneComponent* _pShared{ nullptr }; ///< 여러 무버가 쓰는 남의 오브젝트 루트(테스트가 넣는다)

        explicit TickModeMoverTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onBeginPlay() override
        {
            Component::onBeginPlay();
            (void)registerSubTick( TickGroup::DuringPhysics, kEarlySubTick, TickPhase::Early );
            (void)registerSubTick( TickGroup::DuringPhysics, kLateSubTick, TickPhase::Late, 3 );
        }

        void onTick( TickContext& context ) override
        {
            _value += context.getDeltaTime().count() * _speed;
            writeOwnPosition( float3{ _value, 0.0f, 0.0f } );
            if ( _pShared != nullptr )
                _pShared->setLocalPosition( float3{ 0.0f, 0.0f, _value } );
            // 틱 중 등록 · 해제는 틱 뒤로 미뤄지고 다음 `refresh` 가 소속을 다시 정한다.
            if ( _frame % 3 == 0 )
                (void)registerSubTick( TickGroup::PostPhysics, kToggledSubTick );
            else if ( _frame % 3 == 1 )
                (void)unregisterSubTick( kToggledSubTick );
            ++_frame;
        }

        void onSubTick( uint32 subTickID, TickContext& context ) override
        {
            (void)context;
            if ( subTickID == kEarlySubTick )
            {
                _value = _value * 0.5f + 1.0f;
            }
            else if ( subTickID == kLateSubTick )
            {
                _value = _value * 1.25f;
                writeOwnPosition( float3{ _value, _value, 0.0f } );
                if ( _pShared != nullptr )
                    _pShared->setLocalPosition( float3{ 0.0f, 0.0f, -_value } );
            }
            else if ( subTickID == kToggledSubTick )
            {
                _value -= 0.25f;
            }
        }

        void writeOwnPosition( const float3& position )
        {
            SceneComponent* pRoot = getOwner().getComponent<SceneComponent>();
            if ( pRoot != nullptr )
                pRoot->setLocalPosition( position );
        }
    };

    /** @brief 자기 오브젝트 루트의 자리를 컴포넌트 → 오브젝트 → 씬 컴포넌트로 따라가 씁니다(`TestTickDispatchOrderBench.cpp` 의 가장 흔한 틱 모양). */
    REFLECT( HideInMenu )
    struct TickOrderBenchTestComponent : public Component
    {
        REFLECT_BODY();
        float32 _elapsed = 0.0f;

        explicit TickOrderBenchTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onTick( TickContext& context ) override
        {
            _elapsed += context.getDeltaTime().count();
            SceneComponent* pRoot = getOwner().getPrimarySceneComponent();
            if ( pRoot != nullptr )
                pRoot->setLocalPosition( float3{ _elapsed, 0.0f, 0.0f } );
        }
    };

    /** @brief `TickOrderBenchTestComponent` 와 같은 값을 칸 참조(`SceneTransformSlotRef`)로 씁니다. 대상은 테스트가 `_target.link` 로 정한다. */
    REFLECT( HideInMenu )
    struct TickSlotWriteTestComponent : public Component
    {
        REFLECT_BODY();
        float32               _elapsed = 0.0f;
        SceneTransformSlotRef _target{};
        uint8                 _bWritesRotation : 1; ///< 회전도 쓴다(벤치는 위치만 쓰는 모양이다)

        explicit TickSlotWriteTestComponent( GameObject& owner )
            : Component{ owner }
            , _bWritesRotation{ SW_FALSE }
        {
        }

        void onTick( TickContext& context ) override
        {
            _elapsed += context.getDeltaTime().count();
            _target.setLocalPosition( float3{ _elapsed, 0.0f, 0.0f } );
            if ( _bWritesRotation == SW_TRUE )
                _target.setLocalRotation( float3{ 0.0f, _elapsed, 0.0f } );
        }
    };

    /** @brief 리더의 주 틱을 선행 조건으로 기다리는 서브틱 하나로, 같은 프레임에 리더가 옮긴 자리를 읽는 컴포넌트입니다(선행 조건 스테이지). */
    REFLECT( HideInMenu )
    struct TickModeFollowerTestComponent : public Component
    {
        REFLECT_BODY();
        static constexpr uint32 kFollowSubTick = 7;

        SceneComponent*             _pLeaderRoot{ nullptr };
        TickModeMoverTestComponent* _pLeader{ nullptr };
        float32                     _value           = 0.0f;
        uint32                      _followSubTickID = kFollowSubTick; ///< 이 팔로워의 서브틱 id(파생 타입이 바꿔 스테이지의 이웃 묶음을 가른다)

        explicit TickModeFollowerTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onBeginPlay() override
        {
            Component::onBeginPlay();
            (void)registerSubTick( TickGroup::DuringPhysics, _followSubTickID );
            if ( _pLeader != nullptr )
                (void)sw::ComponentTestAccess::addTickPrerequisite( *this, _followSubTickID, sw::ComponentTestAccess::getTickHandle( *_pLeader ), TickPrerequisiteType::ReadsWrites ); // 리더가 옮긴 자리를 읽는다
        }

        void onSubTick( uint32 subTickID, TickContext& context ) override
        {
            (void)subTickID;
            (void)context;
            if ( _pLeaderRoot == nullptr )
                return;
            _value                = _pLeaderRoot->getLocalPosition()._x + 1.0f;
            SceneComponent* pRoot = getOwner().getComponent<SceneComponent>();
            if ( pRoot != nullptr )
                pRoot->setLocalPosition( float3{ _value, 0.0f, 0.0f } );
        }
    };

    /** @brief 다른 타입 · 다른 서브틱 id 의 팔로워입니다 — 스테이지에서 팔로워와 섞여 들어, 자리 키가 같은 타입 · 서브틱의 이웃을 붙이는지 본다. */
    REFLECT( HideInMenu )
    struct TickModeFollowerAltTestComponent : public TickModeFollowerTestComponent
    {
        REFLECT_BODY();

        static constexpr uint32 kAltFollowSubTick = 8;

        explicit TickModeFollowerAltTestComponent( GameObject& owner )
        : TickModeFollowerTestComponent{ owner } { _followSubTickID = kAltFollowSubTick; }
    };

    /**
     * @brief 앞 고리의 값을 멤버로 직접 읽는 사슬 고리입니다(자리가 아니라서 순서만 선행 조건이면 된다 — 게임 모드 규칙 틱과 같은 모양).
     * @details 값은 그 프레임의 앞 고리 값만으로 정해진다 — 순서가 하나라도 틀리면(앞 고리보다 먼저 돌면) 지난 프레임 값을 읽어 기대값과 달라진다.
     */
    REFLECT( HideInMenu )
    struct TickModeChainTestComponent : public Component
    {
        REFLECT_BODY();
        static constexpr uint32 kChainSubTick = 9;

        TickModeChainTestComponent* _pPrevious{ nullptr }; ///< 앞 고리(없으면 사슬의 머리 — 선행 조건 없이 파도에서 돈다)
        float32                     _value = 0.0f;
        float32                     _gain  = 1.0f;
        uint32                      _frame = 0;
        SubTickHandle               _chainHandle{};

        explicit TickModeChainTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onBeginPlay() override
        {
            Component::onBeginPlay();
            _chainHandle = registerSubTick( TickGroup::DuringPhysics, kChainSubTick );
        }

        void onSubTick( uint32 subTickID, TickContext& context ) override
        {
            (void)subTickID;
            ++_frame;
            const float32 previous = _pPrevious != nullptr ? _pPrevious->_value : static_cast<float32>( _frame );
            _value                 = previous * 0.5f + _gain + context.getDeltaTime().count();
        }
    };

    /**
     * @brief 주 틱에서 앞 고리의 값을 멤버로 읽는 사슬 고리입니다(주 틱 선행 조건 `addTickPrerequisite`).
     * @details `TickModeChainTestComponent` 와 같은 셈을 주 틱에서 한다. 앞 고리보다 먼저 돌면 지난 프레임 값을 읽어 기대값과 달라진다.
     */
    REFLECT( HideInMenu )
    struct TickModeMainChainTestComponent : public Component
    {
        REFLECT_BODY();
        TickModeMainChainTestComponent* _pPrevious{ nullptr }; ///< 앞 고리(없으면 사슬의 머리)
        float32                         _value = 0.0f;
        float32                         _gain  = 1.0f;
        uint32                          _frame = 0;

        explicit TickModeMainChainTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onTick( TickContext& context ) override
        {
            ++_frame;
            const float32 previous = _pPrevious != nullptr ? _pPrevious->_value : static_cast<float32>( _frame );
            _value                 = previous * 0.5f + _gain + context.getDeltaTime().count();
        }
    };

    /** @brief Main 모드로 등록하는(테스트의 지역 줄) 컴포넌트입니다 — 틱한 스레드를 적는다. */
    REFLECT( HideInMenu )
    struct TickModeMainTestComponent : public Component
    {
        REFLECT_BODY();
        thread::id _tickThread{};
        uint32          _tickCount = 0;

        explicit TickModeMainTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onTick( TickContext& /*context*/ ) override
        {
            _tickThread = ThreadUtil::getCurrentThreadID();
            ++_tickCount;
        }
    };

    /** @brief 등록 없이 Main 모드를 기반에서 물려받는 파생 컴포넌트입니다. */
    REFLECT( HideInMenu )
    struct TickModeMainDerivedTestComponent : public TickModeMainTestComponent
    {
        REFLECT_BODY();
        explicit TickModeMainDerivedTestComponent( GameObject& owner )
            : TickModeMainTestComponent{ owner }
        {
        }
    };

    /**
     * @brief 틱을 protected 로 재정의한 컴포넌트입니다 — 재정의 트레이트(`HasOnTickOverride_v`)와 일괄 등록(`TickBatchOf::makeDeclaredTickEntry`)이 친구 통로(`ReflectAccess`)로 본다.
     * @details 예전 트레이트는 바깥 부분 특수화에서 `&T::onTick` 을 물어 이 모양에서 하드 오류였다.
     */
    REFLECT( HideInMenu )
    class TickModeProtectedTickTestComponent : public Component
    {
    public:
        REFLECT_BODY();
        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics; ///< 형식이 선언한 그룹(`TickGroupComesFromTheType`)

        uint32 _tickCount = 0;

        explicit TickModeProtectedTickTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onTick( TickContext& /*context*/ ) override { ++_tickCount; }

    };

    /** @brief 그룹을 선언하지 않고 기반에서 물려받는 파생 컴포넌트입니다. */
    REFLECT( HideInMenu )
    class TickModeInheritedGroupTestComponent : public TickModeProtectedTickTestComponent
    {
    public:
        REFLECT_BODY();
        explicit TickModeInheritedGroupTestComponent( GameObject& owner )
            : TickModeProtectedTickTestComponent{ owner }
        {
        }
    };

    /**
     * @brief 틱마다 받은 시간과 선행 컴포넌트가 그때까지 돈 수를 적는 컴포넌트입니다(`TestSceneTimeClocks.cpp` — 배속 걸음).
     * @details 주인에게 루트가 있으면 받은 시간만큼 x 로 옮긴다(읽고 더해 쓴다 — 앞 걸음의 쓰기를 읽는지 본다).
     */
    REFLECT( HideInMenu )
    class TickStepRecorderTestComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TickStepRecorderTestComponent );

        vector<float32>                _listDeltaSeconds;
        vector<uint32>                 _listLeaderTickCount; ///< 틱마다 본 `_pLeader` 의 틱 수
        TickStepRecorderTestComponent* _pLeader{ nullptr };
        uint32                         _extraStepTickCount    = 0; ///< 객체 시계만 도는 추가 걸음(`SceneTimeClocks::isExtraStep`)에서 받은 틱 수
        uint32                         _deferredCount      = 0; ///< 틱이 미룬 일이 돈 수
        uint32                         _deferredFirstCount = 0; ///< 그중 추가 걸음이 아닐 때 돈 수
        uint32                         _framePassCount     = 0; ///< 컴포넌트 프레임 시스템이 부른 수

        void countFramePass( GameObjectManager& ) { ++_framePassCount; }

        explicit TickStepRecorderTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onBeginPlay() override
        {
            Component::onBeginPlay();
            if ( _pLeader != nullptr )
                (void)sw::ComponentTestAccess::addTickPrerequisite( *this, kMainTickID, sw::ComponentTestAccess::getTickHandle( *_pLeader ), TickPrerequisiteType::ReadsWrites );
        }

        void onTick( TickContext& context ) override
        {
            _listDeltaSeconds.push_back( context.getDeltaTime().count() );
            if ( _pLeader != nullptr )
                _listLeaderTickCount.push_back( static_cast<uint32>( _pLeader->_listDeltaSeconds.size() ) );
            if ( getOwner().getManager()->getTimeClocks().isExtraStep() )
                ++_extraStepTickCount;
            context.deferPostTickOnComponent( *this, []( TickStepRecorderTestComponent& self )
            {
                ++self._deferredCount;
                if ( self.getOwner().getManager()->getTimeClocks().isExtraStep() == false )
                    ++self._deferredFirstCount;
            } );
            SceneComponent* const pRoot = getOwner().getComponent<SceneComponent>();
            if ( pRoot == nullptr )
                return;
            float3 position = pRoot->getLocalPosition();
            position._x += context.getDeltaTime().count();
            pRoot->setLocalPosition( position );
        }
    };

    /**
     * @brief 주 틱에 주기를 선언하고 서브틱에 다른 주기를 건 컴포넌트입니다(`TestTickInterval.cpp`). 돈 프레임과 받은 시간을 적는다.
     */
    REFLECT( HideInMenu )
    class TickIntervalTestComponent : public Component
    {
    public:
        REFLECT_BODY();
        static constexpr Duration kTickInterval     = Duration::fromMilliseconds( 125 ); ///< 이진수로 딱 맞는 값 — 테스트 프레임(1/64 초) 여덟
        static constexpr uint32   kSlowSubTick      = 1;
        static constexpr Duration kSlowTickInterval = Duration::fromMilliseconds( 500 );

        vector<uint32> _listTickFrame;             ///< 주 틱이 돈 프레임(주기 수만큼 되풀이해 적는다)
        uint32*        _pFrame{ nullptr };         ///< 테스트가 세는 프레임
        float32        _tickElapsedSeconds = 0.0f; ///< 주 틱이 받은 시간의 합
        uint32         _tickCount          = 0;    ///< 주 틱이 불린 수
        uint32         _slowCount          = 0;

        explicit TickIntervalTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onTick( TickContext& context ) override
        {
            ++_tickCount;
            _tickElapsedSeconds += context.getDeltaTime().count();
            for ( int32 index = 0; index < context.getIntervalCount( *this ); ++index )
            {
                _listTickFrame.push_back( *_pFrame );
            }
        }

        void onSubTick( uint32 subTickID, TickContext& /*context*/ ) override
        {
            if ( subTickID == kSlowSubTick )
                ++_slowCount;
        }

    protected:
        void onRegister( GameObjectManager& manager ) override
        {
            Component::onRegister( manager );
            (void)registerSubTick( TickGroup::DuringPhysics, kSlowSubTick, TickPhase::Normal, 0, kSlowTickInterval );
        }
    };

    /**
     * @brief 해체될 때(`onDestroy`) 같은 매니저에 오브젝트를 하나 만드는 컴포넌트입니다(`TestObjectLifetime.cpp` — 씬을 비우는 중의 생성).
     * @details 게임 코드의 "죽을 때 파편 · 드롭을 남긴다" 와 같은 모양이다. 만든 수를 테스트가 준 칸에 센다.
     */
    REFLECT( HideInMenu )
    struct LifetimeSpawnOnDestroyTestComponent : public Component
    {
        REFLECT_BODY();
        static constexpr const utf8* kSpawnedName = "SpawnedDuringTeardown";

        uint32* _pSpawnCount{ nullptr };
        uint32  _chainLength{ 0 };       ///< 0 보다 크면 만든 오브젝트에도 이 컴포넌트를 하나 줄인 길이로 붙인다(해체가 해체를 낳는 사슬)
        uint8   _bReuseOwnerID : 1; ///< 주인의 id 로 다시 만든다(되돌리기 · 플레이 종료 복원이 같은 id 로 다시 짓는 모양)

        explicit LifetimeSpawnOnDestroyTestComponent( GameObject& owner )
            : Component{ owner }
            , _bReuseOwnerID{ SW_FALSE }
        {
        }

        void onDestroy() override
        {
            Component::onDestroy();
            GameObjectManager* const pManager = findMutableManager();
            if ( pManager == nullptr )
                return;
            GameObject* const pSpawned = _bReuseOwnerID ? pManager->createGameObjectWithID( hashed_string( kSpawnedName ), getOwner().getObjectID() )
                                                        : pManager->createGameObject( hashed_string( kSpawnedName ) );
            if ( _pSpawnCount != nullptr )
                ++*_pSpawnCount;
            if ( _chainLength == 0 || pSpawned == nullptr )
                return;
            LifetimeSpawnOnDestroyTestComponent* const pNext = pSpawned->addComponent<LifetimeSpawnOnDestroyTestComponent>();
            pNext->_pSpawnCount                              = _pSpawnCount;
            pNext->_chainLength                              = _chainLength - 1;
        }
    };
    /**
     * @brief 형제가 소멸했는지 끝날 때 보는 테스트 컴포넌트입니다.
     * @details 판 상태의 땅을 하우징 부지가 onEndPlay 에서 반납하는 모양이다. 소멸자가 `_pAlive` 를 false 로 두고, 끝날 때 형제의 칸을 읽어 테스트 칸에 적는다.
     */
    REFLECT( HideInMenu )
    struct LifetimeEndPlaySiblingTestComponent : public Component
    {
        REFLECT_BODY();
        bool*                                _pAlive{ nullptr };             ///< 소멸자가 false 로 둔다
        bool*                                _pSiblingAliveAtEnd{ nullptr }; ///< 끝날 때 형제의 `_pAlive` 를 옮겨 적는다
        LifetimeEndPlaySiblingTestComponent* _pSibling{ nullptr };

        explicit LifetimeEndPlaySiblingTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        ~LifetimeEndPlaySiblingTestComponent() override
        {
            if ( _pAlive != nullptr )
                *_pAlive = false;
        }
        void onEndPlay() override
        {
            if ( _pSibling != nullptr && _pSiblingAliveAtEnd != nullptr )
                *_pSiblingAliveAtEnd = *_pSibling->_pAlive;
            Component::onEndPlay();
        }
    };

    /**
     * @brief 첫 틱에 테스트가 준 일을 한 번 하는 컴포넌트입니다(`TestDeferredSetters.cpp` — 틱 중 미뤄지는 세터).
     * @details 틱 본문은 구조가 얼어 있으므로 세터가 틱 뒤로 미룬다. 그때 얼어 있었는지를 `_bRanFrozen` 에 적는다(테스트가 정말 틱 중에 불렀는지 본다).
     */
    REFLECT( HideInMenu )
    struct DeferredSetterTestComponent : public Component
    {
        REFLECT_BODY();
        Delegate<void( Component& )> _onFirstTick; ///< 첫 틱에 한 번 부른다(부르기 전에 비운다)
        uint8                        _bRanFrozen : 1;

        explicit DeferredSetterTestComponent( GameObject& owner )
            : Component{ owner }
            , _bRanFrozen{ SW_FALSE }
        {
        }

        void onTick( TickContext& /*context*/ ) override
        {
            if ( _onFirstTick.isBound() == false )
                return;
            const GameObjectManager* pManager = getOwner().getManager();
            _bRanFrozen                       = pManager != nullptr && pManager->isStructuralMutationFrozen() ? SW_TRUE : SW_FALSE;
            Delegate<void( Component& )> func = std::move( _onFirstTick );
            _onFirstTick                      = Delegate<void( Component& )>{};
            func( *this );
        }
    };

    /**
     * @brief 게임 스레드 서브틱(`SubTickThread::GameThread`)에서 표적을 "보고 지우는" 컴포넌트입니다(`TestTickModes.cpp` — 두 번 소비 방지 · 도는 차례).
     * @details 서브틱은 틱 뒤 큐에서 돈다. 돈 스레드 · 그때의 동결 여부 · 차례를 적고, 표적이 아직 있으면 지우고 센다. 여럿이 같은 표적을 노려도 먼저 온 하나만 센다.
     */
    REFLECT( HideInMenu )
    struct TickGameThreadConsumerTestComponent : public Component
    {
        REFLECT_BODY();
        static constexpr uint32 kConsumeSubTick = 1;

        GameObjectHandle _target{};              ///< 지울 표적(테스트가 넣는다)
        vector<uint64>*  _pListRunOrder{ nullptr }; ///< 돈 차례대로 제 오브젝트 id 를 적는 테스트의 목록
        thread::id       _runThread{};
        uint32           _runCount      = 0;
        uint32           _consumedCount = 0; ///< 표적을 지운 수
        uint8            _bRanFrozen : 1;    ///< 돌 때 구조가 얼어 있었다(틱 뒤 큐면 꺼져 있어야 한다)

        explicit TickGameThreadConsumerTestComponent( GameObject& owner )
            : Component{ owner }
            , _bRanFrozen{ SW_FALSE }
        {
        }

        void onBeginPlay() override
        {
            Component::onBeginPlay();
            (void)registerSubTick( TickGroup::DuringPhysics, kConsumeSubTick, TickPhase::Normal, 0, Duration::zero(), SubTickThread::GameThread );
        }

        void onSubTick( uint32 subTickID, TickContext& /*context*/ ) override
        {
            GameObjectManager* const pManager = findMutableManager(); // 틱 뒤 큐라 틱 단언에 걸리지 않는다
            if ( subTickID != kConsumeSubTick || pManager == nullptr )
                return;
            ++_runCount;
            _runThread  = ThreadUtil::getCurrentThreadID();
            _bRanFrozen = pManager->isStructuralMutationFrozen() ? SW_TRUE : SW_FALSE;
            if ( _pListRunOrder != nullptr )
                _pListRunOrder->push_back( getOwner().getObjectID() );
            GameObject* const pTarget = pManager->resolveGameObject( _target );
            if ( pTarget == nullptr || pTarget->isDestroyed() )
                return;
            pManager->destroyGameObject( pTarget );
            ++_consumedCount;
        }
    };
} // namespace sw
