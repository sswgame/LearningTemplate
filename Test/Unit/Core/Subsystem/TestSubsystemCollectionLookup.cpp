#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Subsystem/SubsystemSimulationStateTestAccess.h"

SW_TEST_FILE_BEGIN( TestSubsystemCollectionLookup )

using namespace sw;

namespace
{
    /** @brief 멤버 부분으로 공개하는 조회 대상 인터페이스입니다(`publishPart`). */
    class IScopePart
    {
    public:
        virtual ~IScopePart()         = default;
        virtual int32 getValue() const = 0;
    };

    /**
     * @brief 서브시스템 자체를 드러내는 조회 대상 인터페이스입니다(`expose` · `publish`).
     * @details 서브시스템 인터페이스라 `Subsystem` 을 기반으로 둔다(`IEditorPanelSubsystem` 와 같은 모양) — 구현이 `Subsystem` 과 함께 다중 상속하지 않는다.
     */
    class IScopeTestSubsystem : public Subsystem
    {
    public:
        virtual int32 getValue() const = 0;
    };

    /** @brief 아무 일도 하지 않는 서브시스템입니다(조회만 본다). 소멸하면 @p pDestroyed 를 켭니다. */
    class ScopeTestSubsystem final : public IScopeTestSubsystem
    {
    public:
        explicit ScopeTestSubsystem( bool* pDestroyed )
            : _pDestroyed{ pDestroyed }
        {
        }
        ~ScopeTestSubsystem() override
        {
            if ( _pDestroyed != nullptr )
                *_pDestroyed = true;
        }
        SW_SUBSYSTEM_NAME( "ScopeTest", MemoryTag::EngineMisc );
        int32               getValue() const override { return 7; }

    private:
        bool* _pDestroyed;
    };

    /** @brief 게임 인스턴스 수명의 상태를 든 서브시스템입니다 — 두 함수를 재정의한다. */
    class ScopeInstanceSubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation();

        uint32 _queuedCount{ 0 };

        SW_SUBSYSTEM_NAME( "ScopeInstance", MemoryTag::EngineMisc );
        void                resetGameInstanceState( GameInstanceBoundary boundary ) override
        {
            if ( boundary == GameInstanceBoundary::Ended )
                _queuedCount = 0;
        }
        const utf8* findGameInstanceStateName() const override { return _queuedCount == 0 ? nullptr : "queued items"; }
    };

    /** @brief 하나만 재정의한 서브시스템입니다 — 어느 수명으로도 등록할 수 없다. */
    class ScopeHalfInstanceSubsystem final : public Subsystem
    {
    public:
        const utf8* getSubsystemName() const override { return "ScopeHalfInstance"; } // 만들지 않는 형식이라 할당 용도는 적지 않는다
        void                resetGameInstanceState( GameInstanceBoundary boundary ) override { (void)boundary; }
    };

    /** @brief 두 함수는 재정의했지만 키 선언(`kSimulationState`)을 빠뜨린 서브시스템입니다. 게임 인스턴스 수명으로 등록할 수 없다. */
    class ScopeUndeclaredInstanceSubsystem final : public Subsystem
    {
    public:
        const utf8* getSubsystemName() const override { return "ScopeUndeclaredInstance"; } // 만들지 않는 형식이라 할당 용도는 적지 않는다
        void                resetGameInstanceState( GameInstanceBoundary boundary ) override { (void)boundary; }
        const utf8*         findGameInstanceStateName() const override { return nullptr; }
    };

    /** @brief 표지(`SubsystemSimulationStateRequired`)를 두는 기반과, 선언을 빠뜨린 파생 · 선언한 파생입니다(`GameInstanceSubsystem` 과 같은 모양). */
    class ScopeRequiredBaseSubsystem : public Subsystem
    {
    public:
        static constexpr SubsystemSimulationStateRequired kSimulationState{};

    };
    class ScopeUndeclaredDerivedSubsystem final : public ScopeRequiredBaseSubsystem
    {
    public:
        const utf8* getSubsystemName() const override { return "ScopeUndeclaredDerived"; } // 만들지 않는 형식이라 할당 용도는 적지 않는다
    };
    class ScopeDeclaredDerivedSubsystem final : public ScopeRequiredBaseSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();

        SW_SUBSYSTEM_NAME( "ScopeDeclaredDerived", MemoryTag::EngineMisc );
    };

    // 등록 줄의 수명 검사(`SW_ENGINE_SUBSYSTEM` · `SW_MODULE_SUBSYSTEM` 의 static_assert)가 보는 판정이다. 등록 줄은 수명을 적지 않고 형식의 키 선언에서 읽는다.
    static_assert( kSubsystemLifetimeConsistent<ScopeTestSubsystem> );
    static_assert( kSubsystemLifetimeConsistent<ScopeInstanceSubsystem> );
    static_assert( kSubsystemLifetimeConsistent<IScopePart> );
    static_assert( kSubsystemLifetimeConsistent<ScopeHalfInstanceSubsystem> == false );       // 함수 하나만 재정의했다
    static_assert( kSubsystemLifetimeConsistent<ScopeUndeclaredInstanceSubsystem> == false ); // 재정의했지만 키 선언이 없다
    static_assert( kSubsystemLifetimeMatches<ScopeTestSubsystem, SubsystemLifetime::Process> );
    static_assert( kSubsystemLifetimeMatches<ScopeTestSubsystem, SubsystemLifetime::GameInstance> == false );
    static_assert( kSubsystemLifetimeMatches<ScopeInstanceSubsystem, SubsystemLifetime::GameInstance> );
    static_assert( kSubsystemLifetimeMatches<ScopeInstanceSubsystem, SubsystemLifetime::Process> == false );
    static_assert( kSubsystemLifetimeMatches<ScopeHalfInstanceSubsystem, SubsystemLifetime::GameInstance> == false );
    static_assert( kSubsystemLifetimeMatches<ScopeHalfInstanceSubsystem, SubsystemLifetime::Process> == false );
    static_assert( kSubsystemLifetimeMatches<IScopePart, SubsystemLifetime::Process> ); // 서브시스템이 아닌 창구
    // 게임 인스턴스 수명은 키 선언까지 있어야 한다. 선언이 있으면 프로세스 수명이 될 수 없다.
    static_assert( kSubsystemLifetimeMatches<ScopeUndeclaredInstanceSubsystem, SubsystemLifetime::GameInstance> == false );
    static_assert( kSubsystemSimulationStateDeclared<ScopeInstanceSubsystem> );
    // 컬렉션(`SubsystemCollection::add`)이 거절하는 판정이다. 기반의 표지만 물려받은 파생은 빠진 것이다.
    static_assert( kSubsystemSimulationStateMissing<ScopeUndeclaredDerivedSubsystem> );
    static_assert( kSubsystemSimulationStateDeclared<ScopeUndeclaredDerivedSubsystem> == false );
    static_assert( kSubsystemSimulationStateMissing<ScopeDeclaredDerivedSubsystem> == false );
    static_assert( kSubsystemSimulationStateDeclared<ScopeDeclaredDerivedSubsystem> );

    /** @brief 형식 @p T 가 할당 용도 상수를 가졌는지입니다. */
    template <typename T, typename = void>
    constexpr bool kStatesMemoryTag = false;
    template <typename T>
    constexpr bool kStatesMemoryTag<T, std::void_t<decltype( T::kSubsystemMemoryTag )>> = true;
    // 기반은 기본 용도를 주지 않는다. 주면 용도를 적지 않은 형식이 컴파일되어 EngineMisc 로 센다.
    static_assert( kStatesMemoryTag<Subsystem> == false );
    static_assert( kStatesMemoryTag<ScopeRequiredBaseSubsystem> == false );
    static_assert( kStatesMemoryTag<ScopeDeclaredDerivedSubsystem> );

    /** @brief 인터페이스를 상속하지 않고 멤버로 든 서브시스템입니다(`publishPart`). */
    class ScopePartOwnerSubsystem final : public Subsystem
    {
    public:
        /** @brief 멤버로 드는 인터페이스 구현입니다. */
        class Part final : public IScopePart
        {
        public:
            int32 getValue() const override { return 9; }
        };

        SW_SUBSYSTEM_NAME( "ScopePartOwner", MemoryTag::EngineMisc );
        Part&               getPart() { return _part; }

    private:
        Part _part;
    };

    /** @brief 빌려 거는 객체입니다(카탈로그 · 테스트 스택 객체 자리). */
    struct ScopeCatalog
    {
        int32 _value{ 0 };
    };

    /** @brief 값 묶음을 멤버로 들고 그것을 범위에 거는 서브시스템입니다(설정 · 타입 표를 든 서브시스템 자리 — `exposeMember`). */
    class ScopeCatalogOwnerSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "ScopeCatalogOwner", MemoryTag::EngineMisc );
        ScopeCatalog&       getCatalog() { return _catalog; }

    private:
        ScopeCatalog _catalog{ 5 };
    };

    /**
     * @brief 초기화에서 같은 범위의 @p TTarget 을 찾는 서브시스템입니다 — 의존 선언(@p listDependency)이 그 조회를 덮는지 본다. 종료가 불리면 @p pShutDown 을 켭니다.
     * @tparam TTag 한 범위에 둘을 걸 때 타입을 가른다 — 범위는 타입마다 하나만 등록한다.
     */
    template <int32 TTag, class TTarget = ScopeTestSubsystem>
    class ScopeLookupSubsystem final : public Subsystem
    {
    public:
        static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::EngineMisc;

        ScopeLookupSubsystem( const SubsystemCollection& scope, const utf8* pName, vector<const utf8*> listDependency, bool* pShutDown )
            : _scope{ scope }
            , _pName{ pName }
            , _listDependency{ std::move( listDependency ) }
            , _pShutDown{ pShutDown }
        {
        }
        SubsystemInitResult initializeSubsystem() override
        {
            (void)_scope.get<TTarget>();
            return SubsystemInitResult::Succeeded;
        }
        void                    shutdownSubsystem() override { *_pShutDown = true; }
        const utf8*             getSubsystemName() const override { return _pName; }
        span<const utf8* const> getSubsystemDependencies() const override { return _listDependency; }

    private:
        const SubsystemCollection& _scope;
        const utf8*                _pName;
        vector<const utf8*>        _listDependency;
        bool*                      _pShutDown;
    };

    /** @brief 의존만 잇는 빈 서브시스템입니다(간접 의존을 본다). */
    class ScopeRelaySubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "ScopeRelay", MemoryTag::EngineMisc );
        span<const utf8* const> getSubsystemDependencies() const override
        {
            static constexpr const utf8* kArrDependency[] = { "ScopeTest" };
            return kArrDependency;
        }
    };

    /** @brief 호스트 모듈(에디터)에 보인다고 스스로 선언한 서브시스템입니다(`kModuleVisibility`). */
    class HostModuleTestSubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemModuleVisibility kModuleVisibility = SubsystemModuleVisibility::HostModules;

        SW_SUBSYSTEM_NAME( "HostModuleTest", MemoryTag::EngineMisc );
    };

    /** @brief 호스트 모듈에 보인다고 선언한, 서브시스템이 아닌 멤버 형식입니다. */
    struct DeclaredMember
    {
        static constexpr SubsystemModuleVisibility kModuleVisibility = SubsystemModuleVisibility::HostModules;
    };

    /** @brief 노출을 선언하지 않은 멤버 형식입니다. */
    struct PlainMember
    {
    };
} // namespace

/**
 * @brief [SubsystemCollectionLookupTest] 초기화에서 같은 목록의 서브시스템을 의존 선언 없이 찾으면 기동이 지고, 오류가 두 이름을 적으며, 선 것은 종료가 불린다
 * @details 찾는 쪽 이름("ZLookup")이 뒤라 이름 순서로는 대상이 먼저 선다 — 우연히 맞는 순서여도 선언이 빠졌으면 진다(서브시스템 하나를 더하면 순서가 바뀐다).
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, UndeclaredLookupDuringInitializeFailsStartup )
{
    bool                bShutDown = false;
    SubsystemCollection scope;
    (void)scope.emplaceSubsystem<ScopeTestSubsystem>( nullptr );
    (void)scope.emplaceSubsystem<ScopeLookupSubsystem<0>>( scope, "ZLookup", vector<const utf8*>{}, &bShutDown );
    SW_EXPECT_FALSE( scope.initializeAll( SubsystemHostMask::All ) );
    const string& error = scope.getError();
    SW_EXPECT_TRUE_MSG( StringUtil::contains( error, "'ZLookup' failed to initialize" ), error.c_str() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( error, "looked up 'ScopeTest' without declaring it as a dependency" ), error.c_str() );
    SW_EXPECT_TRUE( bShutDown );                                          // 선 것은 내린다 — 종료 목록에서 빠져도 자원을 쥔 채 남지 않는다
    SW_EXPECT_EQUAL( size_t( 1 ), scope.getInitializedIndices().size() ); // 대상만 선 채로 남아 `shutdownAll` 이 내린다
}

/**
 * @brief [SubsystemCollectionLookupTest] 서브시스템의 멤버를 `exposeMember` 로 건 칸은 주인이 그 서브시스템이다 — 선언 없이 찾으면 기동이 지고, 선언하면 서며, 주인과 함께 지워진다
 * @details `bind` 로 걸면 주인이 비어(빌린 칸) 같은 조회가 검사를 빠져나갔다 — 설정 · 타입 표 · 기본 에셋 표가 그 모양이었다.
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, UndeclaredMemberLookupDuringInitializeFailsStartup )
{
    bool                        bShutDown = false;
    SubsystemCollection         scope;
    ScopeCatalogOwnerSubsystem& owner = scope.emplaceSubsystem<ScopeCatalogOwnerSubsystem>();
    SW_REQUIRE_TRUE( scope.exposeMember( owner, owner.getCatalog() ) );
    SW_EXPECT_FALSE( scope.exposeMember( owner, owner.getCatalog() ) );                         // 같은 타입을 두 번 걸지 않는다
    SW_EXPECT_TRUE( scope.findOwnerInScope( Hash::computeTypeKey<ScopeCatalog>() ) == &owner ); // 서브시스템 칸이 바인딩 때 묻는 주인
    (void)scope.emplaceSubsystem<ScopeLookupSubsystem<0, ScopeCatalog>>( scope, "ZLookup", vector<const utf8*>{}, &bShutDown );
    SW_EXPECT_FALSE( scope.initializeAll( SubsystemHostMask::All ) );
    const string& error = scope.getError();
    SW_EXPECT_TRUE_MSG( StringUtil::contains( error, "looked up 'ScopeCatalogOwner' without declaring it as a dependency" ), error.c_str() );

    bool                        bDeclaredShutDown = false;
    SubsystemCollection         declared;
    ScopeCatalogOwnerSubsystem& declaredOwner = declared.emplaceSubsystem<ScopeCatalogOwnerSubsystem>();
    SW_REQUIRE_TRUE( declared.exposeMember( declaredOwner, declaredOwner.getCatalog() ) );
    (void)declared.emplaceSubsystem<ScopeLookupSubsystem<0, ScopeCatalog>>( declared, "ZLookup", vector<const utf8*>{ "ScopeCatalogOwner" }, &bDeclaredShutDown );
    SW_EXPECT_TRUE_MSG( declared.initializeAll( SubsystemHostMask::All ), declared.getError().c_str() );
    SW_EXPECT_EQUAL( 5, declared.get<const ScopeCatalog>()._value );
    declared.destroyAll();
    SW_EXPECT_TRUE( declared.find<ScopeCatalog>() == nullptr ); // 멤버 칸은 주인과 함께 지워진다(빌린 칸처럼 남아 매달리지 않는다)
}

/**
 * @brief [SubsystemCollectionLookupTest] 직접 · 간접으로 선언한 의존과 빌려 건 객체 · 상위 범위의 서브시스템은 초기화 중에 찾아도 된다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, DeclaredLookupDuringInitializeIsAllowed )
{
    bool                bDirectShutDown   = false;
    bool                bIndirectShutDown = false;
    SubsystemCollection scope;
    (void)scope.emplaceSubsystem<ScopeTestSubsystem>( nullptr );
    (void)scope.emplaceSubsystem<ScopeRelaySubsystem>();
    (void)scope.emplaceSubsystem<ScopeLookupSubsystem<0>>( scope, "Direct", vector<const utf8*>{ "ScopeTest" }, &bDirectShutDown );
    (void)scope.emplaceSubsystem<ScopeLookupSubsystem<1>>( scope, "Indirect", vector<const utf8*>{ "ScopeRelay" }, &bIndirectShutDown );
    SW_EXPECT_TRUE_MSG( scope.initializeAll( SubsystemHostMask::All ), scope.getError().c_str() );
    SW_EXPECT_FALSE( bDirectShutDown );
    SW_EXPECT_FALSE( bIndirectShutDown );

    // 상위 범위에 선 서브시스템은 범위 수명이 지킨다 — 자식 목록의 의존 선언과 무관하다.
    bool                bChildShutDown = false;
    SubsystemCollection child{ &scope };
    (void)child.emplaceSubsystem<ScopeLookupSubsystem<0>>( scope, "Child", vector<const utf8*>{}, &bChildShutDown );
    SW_EXPECT_TRUE_MSG( child.initializeAll( SubsystemHostMask::All ), child.getError().c_str() );
    child.destroyAll();
    SW_EXPECT_TRUE( bChildShutDown );
}

/**
 * @brief [SubsystemCollectionLookupTest] 소유한 서브시스템과 빌려 건 객체를 타입으로 찾고, 인터페이스로도 드러낸다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, FindsOwnedAndBorrowedByType )
{
    SubsystemCollection  scope;
    ScopeTestSubsystem& subsystem = scope.emplaceSubsystem<ScopeTestSubsystem>( nullptr );
    SW_EXPECT_TRUE( scope.find<ScopeTestSubsystem>() == &subsystem );
    SW_EXPECT_TRUE( &scope.get<ScopeTestSubsystem>() == &subsystem );
    SW_EXPECT_TRUE( scope.find<IScopeTestSubsystem>() == nullptr ); // 드러내기 전에는 인터페이스로 찾지 못한다
    SW_EXPECT_TRUE( scope.expose<IScopeTestSubsystem>( subsystem ) );
    SW_EXPECT_EQUAL( 7, scope.find<IScopeTestSubsystem>()->getValue() );
    SW_EXPECT_FALSE( scope.expose<IScopeTestSubsystem>( subsystem ) ); // 같은 인터페이스를 두 번 걸지 않는다

    ScopeCatalog catalog{ 3 };
    SW_EXPECT_TRUE( scope.registerBorrowed( &catalog ) );
    SW_EXPECT_TRUE( scope.find<ScopeCatalog>() == &catalog );
    SW_EXPECT_TRUE( ISubsystemLocator::findSubsystemFrom<const ScopeCatalog>( &scope ) == &catalog ); // const 로 찾아도 같은 칸이다

    ScopeCatalog other{ 4 };
    SW_EXPECT_FALSE( scope.registerBorrowed( &other ) ); // 같은 타입이 걸려 있으면 거절 — 나중 것이 앞 것을 소리 없이 덮지 않는다
    SW_EXPECT_TRUE( scope.find<ScopeCatalog>() == &catalog );
    scope.unregisterBorrowed<ScopeCatalog>();
    SW_EXPECT_TRUE( scope.find<ScopeCatalog>() == nullptr );
    SW_EXPECT_TRUE( scope.registerBorrowed( &other ) );
}

/**
 * @brief [SubsystemCollectionLookupTest] 같은 타입을 두 번 addSubsystem 하면 멈춘다(배포 구성도 같은 길). 가로채기를 건 테스트에서는 한 번 세고 먼저 건 것이 남는다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, DuplicateAddSubsystemStops )
{
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive == false )
        return; // 가로채기가 없는 구성에서는 reportFatal 이 프로세스를 끝낸다
    SubsystemCollection  scope;
    ScopeTestSubsystem& first = scope.emplaceSubsystem<ScopeTestSubsystem>( nullptr );
    {
        const test::ScopedAssertCapture capture;
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
        (void)scope.emplaceSubsystem<ScopeTestSubsystem>( nullptr );
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
    }
    SW_EXPECT_TRUE( scope.find<ScopeTestSubsystem>() == &first );
}

/**
 * @brief [SubsystemCollectionLookupTest] 이 컬렉션이 소유하지 않은 서브시스템의 멤버를 `exposeMember` 로 걸면 멈춘다(배포 구성도 같은 길). 가로채기를 건 테스트에서는 한 번 세고 걸지 않는다
 * @details 단언만 두면 배포 구성에서 주인 없는 칸으로 걸려 주인이 지워진 뒤에도 남아 매달린 포인터가 된다.
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, ExposeMemberOfForeignOwnerStops )
{
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive == false )
        return; // 가로채기가 없는 구성에서는 reportFatal 이 프로세스를 끝낸다
    SubsystemCollection        scope;
    ScopeCatalogOwnerSubsystem foreignOwner; // 이 컬렉션이 소유하지 않는다
    {
        const test::ScopedAssertCapture capture;
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
        SW_EXPECT_FALSE( scope.exposeMember( foreignOwner, foreignOwner.getCatalog() ) );
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
    }
    SW_EXPECT_TRUE( scope.find<ScopeCatalog>() == nullptr );
}

/** @brief [SubsystemCollectionLookupTest] const 로 건 객체는 const 로 찾는 쪽만 찾고, 같은 타입은 const 든 아니든 두 칸이 되지 않는다. */
SW_TEST_CASE( SubsystemCollectionLookupTest, ConstBindingIsFoundOnlyAsConst )
{
    SubsystemCollection parent;
    SubsystemCollection scope{ &parent };
    const ScopeCatalog  catalog{ 3 };
    SW_EXPECT_TRUE( scope.registerBorrowed( &catalog ) );
    SW_EXPECT_TRUE( scope.find<const ScopeCatalog>() == &catalog );
    SW_EXPECT_TRUE( ISubsystemLocator::findSubsystemFrom<const ScopeCatalog>( &scope ) == &catalog );
    SW_EXPECT_TRUE( scope.find<ScopeCatalog>() == nullptr );
    SW_EXPECT_TRUE( ISubsystemLocator::findSubsystemFrom<ScopeCatalog>( &scope ) == nullptr );

    ScopeCatalog mutableCatalog{ 4 };
    SW_EXPECT_FALSE( scope.registerBorrowed( &mutableCatalog ) );
    const ScopeCatalog otherConst{ 5 };
    SW_EXPECT_FALSE( scope.registerBorrowed( &otherConst ) );

    // 상위의 일반 칸은 비-const 조회에 그대로 보이고, 가까운 const 칸이 const 조회에서 이긴다.
    SW_EXPECT_TRUE( parent.registerBorrowed( &mutableCatalog ) );
    SW_EXPECT_TRUE( ISubsystemLocator::findSubsystemFrom<ScopeCatalog>( &scope ) == &mutableCatalog );
    SW_EXPECT_TRUE( ISubsystemLocator::findSubsystemFrom<const ScopeCatalog>( &scope ) == &catalog );

    scope.unregisterBorrowed<const ScopeCatalog>();
    SW_EXPECT_TRUE( scope.find<const ScopeCatalog>() == nullptr );
}

/**
 * @brief [SubsystemCollectionLookupTest] 이 범위에 없으면 상위 범위에서 찾고, 하위 범위가 같은 타입을 걸면 그것이 이긴다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, LookupFallsBackToTheParentScope )
{
    SubsystemCollection parent;
    SubsystemCollection child( &parent );
    ScopeCatalog        parentCatalog{ 1 };
    ScopeCatalog        childCatalog{ 2 };
    SW_EXPECT_TRUE( parent.registerBorrowed( &parentCatalog ) );
    SW_EXPECT_TRUE( child.find<ScopeCatalog>() == nullptr );                       // find 는 이 범위만 본다
    SW_EXPECT_TRUE( ISubsystemLocator::findSubsystemFrom<ScopeCatalog>( &child ) == &parentCatalog ); // findSubsystemFrom 은 상위로 올라간다
    SW_EXPECT_TRUE( child.registerBorrowed( &childCatalog ) );
    SW_EXPECT_TRUE( ISubsystemLocator::findSubsystemFrom<ScopeCatalog>( &child ) == &childCatalog );   // 가까운 범위가 이긴다
    SW_EXPECT_TRUE( ISubsystemLocator::findSubsystemFrom<ScopeCatalog>( &parent ) == &parentCatalog ); // 상위는 하위를 보지 않는다
    SW_EXPECT_TRUE( ISubsystemLocator::findSubsystemFrom<ScopeCatalog>( nullptr ) == nullptr );
}

/**
 * @brief [SubsystemCollectionLookupTest] destroyAll 은 소유한 서브시스템과 그 칸(드러낸 인터페이스 포함)을 지우고 빌려 건 객체는 남긴다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, DestroyAllDropsOwnedEntriesOnly )
{
    bool                 bDestroyed = false;
    SubsystemCollection  scope;
    ScopeTestSubsystem& subsystem = scope.emplaceSubsystem<ScopeTestSubsystem>( &bDestroyed );
    SW_EXPECT_TRUE( scope.expose<IScopeTestSubsystem>( subsystem ) );
    ScopeCatalog catalog{};
    SW_EXPECT_TRUE( scope.registerBorrowed( &catalog ) );

    scope.destroyAll();
    SW_EXPECT_TRUE( bDestroyed );
    SW_EXPECT_TRUE( scope.find<ScopeTestSubsystem>() == nullptr );
    SW_EXPECT_TRUE( scope.find<IScopeTestSubsystem>() == nullptr ); // 드러낸 칸도 함께 사라진다(지운 객체를 가리키지 않는다)
    SW_EXPECT_TRUE( scope.find<ScopeCatalog>() == &catalog );
}

/**
 * @brief [SubsystemCollectionLookupTest] 매단 자식 범위가 공개한 칸만 부모의 조회에 보이고, 떼거나 부모를 지우면 자식 서브시스템이 함께 사라진다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, MountedChildPublishesIntoTheParent )
{
    bool                bDestroyed = false;
    SubsystemCollection parent;
    {
        SubsystemCollection& child = parent.mountChildScope( "ModuleA" );
        ScopeTestSubsystem& subsystem = child.emplaceSubsystem<ScopeTestSubsystem>( &bDestroyed );
        SW_EXPECT_TRUE( &parent.mountChildScope( "ModuleA" ) == &child ); // 같은 이름은 같은 자식이다
        SW_EXPECT_TRUE( parent.find<ScopeTestSubsystem>() == nullptr );  // 공개하기 전에는 부모가 보지 못한다
        SW_EXPECT_TRUE( child.publish<IScopeTestSubsystem>( subsystem ) );
        SW_EXPECT_TRUE( child.publish<ScopeTestSubsystem>( subsystem ) ); // 제 타입은 공개 표시만 더한다
        SW_EXPECT_EQUAL( 7, parent.find<IScopeTestSubsystem>()->getValue() );
        SW_EXPECT_TRUE( parent.find<ScopeTestSubsystem>() == &subsystem );
        SW_EXPECT_TRUE( child.getParentScope() == &parent ); // 자식은 위로 찾는다
    }
    ScopeCatalog catalog{ 5 };
    SW_EXPECT_TRUE( parent.registerBorrowed( &catalog ) );
    SW_EXPECT_TRUE( ISubsystemLocator::findSubsystemFrom<ScopeCatalog>( parent.findChildScope( "ModuleA" ) ) == &catalog );

    parent.unmountChildScope( "ModuleA" );
    SW_EXPECT_TRUE( bDestroyed );
    SW_EXPECT_TRUE( parent.findChildScope( "ModuleA" ) == nullptr );
    SW_EXPECT_TRUE( parent.find<IScopeTestSubsystem>() == nullptr );

    bool bSecondDestroyed = false;
    parent.mountChildScope( "ModuleB" ).emplaceSubsystem<ScopeTestSubsystem>( &bSecondDestroyed );
    parent.destroyAll();
    SW_EXPECT_TRUE( bSecondDestroyed ); // 부모를 지우면 매단 자식도 먼저 사라진다
    SW_EXPECT_TRUE( parent.find<ScopeCatalog>() == &catalog );
}

/**
 * @brief [SubsystemCollectionLookupTest] 소유한 서브시스템이 멤버로 든 부분을 공개하면 부모가 찾고, 자식 범위를 비우면 그 칸도 함께 사라진다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, PublishedPartFollowsItsOwner )
{
    SubsystemCollection      parent;
    SubsystemCollection&     child = parent.mountChildScope( "ModuleA" );
    ScopePartOwnerSubsystem& owner = child.emplaceSubsystem<ScopePartOwnerSubsystem>();
    SW_EXPECT_TRUE( child.publishPart<IScopePart>( owner, owner.getPart() ) );
    SW_EXPECT_EQUAL( 9, parent.find<IScopePart>()->getValue() );

    child.destroyAll();
    SW_EXPECT_TRUE( parent.find<IScopePart>() == nullptr ); // 주인의 칸처럼 소유 칸이라 지운 멤버를 가리키지 않는다
}

/**
 * @brief [SubsystemCollectionLookupTest] 서브시스템이 선언한 호스트 모듈 노출만 호스트 모듈 조회에 보이고, 기본 서브시스템 · 빌려 건 객체 · 상위 범위는 보이지 않는다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, HostModuleVisibilityFollowsTheDeclaration )
{
    SubsystemCollection             parent;
    SubsystemCollection             scope{ &parent };
    const HostModuleTestSubsystem& visible = scope.emplaceSubsystem<HostModuleTestSubsystem>();
    (void)scope.emplaceSubsystem<ScopeTestSubsystem>( nullptr );
    ScopeCatalog catalog{};
    SW_EXPECT_TRUE( scope.registerBorrowed( &catalog ) );

    SW_EXPECT_TRUE( scope.findHostModuleVisibleInScope( Hash::computeTypeKey<HostModuleTestSubsystem>() ) == &visible );
    SW_EXPECT_TRUE( scope.findHostModuleVisibleInScope( Hash::computeTypeKey<ScopeTestSubsystem>() ) == nullptr );       // 선언하지 않은 서브시스템
    SW_EXPECT_TRUE( scope.findHostModuleVisibleInScope( Hash::computeTypeKey<ScopeCatalog>() ) == nullptr );              // 빌려 건 객체
    SW_EXPECT_TRUE( parent.findHostModuleVisibleInScope( Hash::computeTypeKey<HostModuleTestSubsystem>() ) == nullptr ); // 상위는 하위를 보지 않는다

    scope.destroyAll();
    SW_EXPECT_TRUE( scope.findHostModuleVisibleInScope( Hash::computeTypeKey<HostModuleTestSubsystem>() ) == nullptr ); // 지운 서브시스템을 가리키지 않는다
}

/** @brief [SubsystemCollectionLookupTest] 서브시스템이 드러낸 멤버는 멤버의 형식이 선언한 호스트 모듈 노출을 따른다 — 선언하지 않은 멤버는 보이지 않고 주인과 함께 사라진다 */
SW_TEST_CASE( SubsystemCollectionLookupTest, ExposedMemberFollowsItsOwnDeclaration )
{
    SubsystemCollection  scope;
    ScopeTestSubsystem& owner = scope.emplaceSubsystem<ScopeTestSubsystem>( nullptr );
    DeclaredMember       declared{};
    PlainMember          plain{};
    SW_EXPECT_TRUE( scope.exposeMember<DeclaredMember>( owner, declared ) );
    SW_EXPECT_TRUE( scope.exposeMember<PlainMember>( owner, plain ) );

    SW_EXPECT_TRUE( scope.findHostModuleVisibleInScope( Hash::computeTypeKey<DeclaredMember>() ) == &declared );
    SW_EXPECT_TRUE( scope.findHostModuleVisibleInScope( Hash::computeTypeKey<PlainMember>() ) == nullptr );
    SW_EXPECT_TRUE( scope.find<PlainMember>() == &plain );

    scope.destroyAll();
    SW_EXPECT_TRUE( scope.findHostModuleVisibleInScope( Hash::computeTypeKey<DeclaredMember>() ) == nullptr );
}

/**
 * @brief [SubsystemCollectionLookupTest] 매단 자식 범위(모듈 서브시스템)가 선언한 호스트 모듈 노출도 부모의 호스트 모듈 조회에 보이고, 떼면 사라진다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, HostModuleVisibilityReachesMountedChildren )
{
    SubsystemCollection             parent;
    SubsystemCollection&            child   = parent.mountChildScope( "ModuleA" );
    const HostModuleTestSubsystem& visible = child.emplaceSubsystem<HostModuleTestSubsystem>();
    (void)child.emplaceSubsystem<ScopeTestSubsystem>( nullptr );

    SW_EXPECT_TRUE( parent.findHostModuleVisibleInScope( Hash::computeTypeKey<HostModuleTestSubsystem>() ) == &visible );
    SW_EXPECT_TRUE( parent.findHostModuleVisibleInScope( Hash::computeTypeKey<ScopeTestSubsystem>() ) == nullptr ); // 선언하지 않은 서브시스템
    SW_EXPECT_TRUE( parent.findInScope( Hash::computeTypeKey<HostModuleTestSubsystem>() ) == nullptr );             // 공개하지 않았으니 일반 조회에는 없다

    parent.unmountChildScope( "ModuleA" );
    SW_EXPECT_TRUE( parent.findHostModuleVisibleInScope( Hash::computeTypeKey<HostModuleTestSubsystem>() ) == nullptr );
}

/**
 * @brief [SubsystemCollectionLookupTest] 초기화된 서브시스템만, 매단 자식의 것까지 모인다 — 게임 인스턴스 경계가 이 목록의 상태를 비운다. 결함이면 모듈 서브시스템의 상태가 게임을 다시 시작해도 남거나 서지 않은 것을 부른다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, CollectsInitializedSubsystemsOfMountedChildren )
{
    SubsystemCollection     parent;
    ScopeTestSubsystem&    subsystem    = parent.emplaceSubsystem<ScopeTestSubsystem>( nullptr );
    SubsystemCollection&    child    = parent.mountChildScope( "ModuleA" );
    ScopeInstanceSubsystem& instance = child.emplaceSubsystem<ScopeInstanceSubsystem>();

    vector<Subsystem*> listSubsystem;
    parent.collectInitializedSubsystems( listSubsystem );
    SW_EXPECT_TRUE( listSubsystem.empty() );                                                    // 아직 아무것도 서지 않았다
    SW_EXPECT_TRUE( parent.findInitializedByName( subsystem.getSubsystemName() ) == nullptr ); // 이름 조회도 같은 규칙이다

    SW_REQUIRE_TRUE( parent.initializeAll( SubsystemHostMask::All ) );
    SW_REQUIRE_TRUE( child.initializeAll( SubsystemHostMask::All ) );
    SW_EXPECT_TRUE( parent.findInitializedByName( subsystem.getSubsystemName() ) == &subsystem );
    SW_EXPECT_TRUE( parent.findInitializedByName( instance.getSubsystemName() ) == &instance ); // 매단 자식의 것
    SW_EXPECT_TRUE( parent.findInitializedByName( "NoSuchSubsystem" ) == nullptr );
    parent.collectInitializedSubsystems( listSubsystem );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listSubsystem.size() );
    SW_EXPECT_TRUE( listSubsystem[0] == &subsystem );
    SW_EXPECT_TRUE( listSubsystem[1] == &instance );

    instance._queuedCount = 3;
    SW_EXPECT_TRUE( listSubsystem[1]->findGameInstanceStateName() != nullptr );
    for ( Subsystem* const pSubsystem : listSubsystem )
    {
        pSubsystem->resetGameInstanceState( GameInstanceBoundary::Ended );
    }
    SW_EXPECT_TRUE( listSubsystem[1]->findGameInstanceStateName() == nullptr );
}

/**
 * @brief [SubsystemCollectionLookupTest] 넣을 때 형식의 키 선언(`kSimulationState`)이 서브시스템에 붙고, 선언 없는 형식은 `Process` 다. 결함이면 키가 엔진 · 게임 범위를 걸을 때 싣는 서브시스템을 놓친다
 */
SW_TEST_CASE( SubsystemCollectionLookupTest, AddStampsSimulationStateDeclaration )
{
    SubsystemCollection collection;
    const Subsystem&    process  = collection.emplaceSubsystem<ScopeTestSubsystem>( nullptr );
    const Subsystem&    instance = collection.emplaceSubsystem<ScopeInstanceSubsystem>();
    const Subsystem&    derived  = collection.emplaceSubsystem<ScopeDeclaredDerivedSubsystem>();
    SW_EXPECT_TRUE( SubsystemSimulationStateTestAccess::getType( process.getSimulationState() ) == SubsystemSimulationStateType::Process );
    SW_EXPECT_TRUE( SubsystemSimulationStateTestAccess::getType( instance.getSimulationState() ) == SubsystemSimulationStateType::Presentation );
    SW_EXPECT_TRUE( SubsystemSimulationStateTestAccess::getType( derived.getSimulationState() ) == SubsystemSimulationStateType::Derived );
}

SW_TEST_FILE_END()
