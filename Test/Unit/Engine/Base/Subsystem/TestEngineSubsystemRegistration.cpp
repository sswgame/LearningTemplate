// 엔진 등록 목록 — 등록 → 칸 → 찾기, 필수 칸 누락 보고, 프로세스당 한 바인딩, 게임 노출 거르기, 공장의 받기(`get`)가 받은 공장을 먼저 돌리고 수명 의존을 적는 것,
// 순환 · 더 늦은 단계 · 등록 없는 타입의 받기 오류.
// 테스트는 자기 목록(`EngineRegistrationList`)에 자기 등록을 단다 — 엔진의 목록과 칸을 건드리지 않는다.
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringUtil.h"
#include "Core/String/FormatString.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/QuitRequestSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Subsystem/SubsystemCollectionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

// 칸을 가진 타입은 외부 연결이어야 한다(칸이 형식의 정적 멤버다) — 익명 namespace 에 둘 수 없다.
namespace sw::engine_registration_test
{
    /** @brief 필수 칸 · 게임 노출로 등록하는 값입니다. */
    struct RequiredValue
    {
        int32 _value;

        SW_SUBSYSTEM_SLOT( RequiredValue, Required, GameVisible );
    };

    /** @brief 선택 칸 · 호스트 전용으로 등록하는 값입니다. */
    struct OptionalValue
    {
        int32 _value;

        SW_SUBSYSTEM_SLOT( OptionalValue, Optional, HostOnly );
    };

    /** @brief 선택 칸 · 엔진 범위 안에서만 보이게 등록하는 값입니다. */
    struct ScopeOnlyValue
    {
        int32 _value;

        SW_SUBSYSTEM_SLOT( ScopeOnlyValue, Optional, ScopeOnly );
    };

    /** @brief 배포 구성의 개발 창구 모양입니다(칸 저장 형식만 배포의 것). */
    class ShippingShapedWindow
    {
        SW_SUBSYSTEM_SLOT_IMPL( ShippingShapedWindow, ShippingShapedWindow, ::sw::build::AbsentInShipping<::sw::SubsystemSlot>, Optional, HostOnly );
    };

    // 등록 줄은 빈 것이라 엔진의 목록에 아무것도 달지 않는다.
    SW_ENGINE_SUBSYSTEM_SLOT( ShippingShapedWindow );
    static_assert( kIsAbsentSubsystem<ShippingShapedWindow> );
    static_assert( std::is_empty_v<engine::EngineSubsystemAutoRegister<ShippingShapedWindow>> );
    static_assert( kIsAbsentSubsystem<RequiredValue> == false );

    /** @brief 공장이 받기 판정의 결과를 적는 곳입니다. 앞 범위에 빌려 걸어 공장이 `get` 으로 받는다(등록이 없는 앞 범위의 타입). */
    struct ResolveLog
    {
        vector<string> _listError; ///< 판정마다 오류 글(통과면 빈 글)
    };

    // 만드는 순서를 보는 서브시스템 여섯이다(인자 없이 만든다). 선언한 의존은 없다 — 순서는 공장의 받기만 정한다.

    /** @brief 만드는 순서를 보는 서브시스템입니다. */
    class AlphaSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "Alpha", MemoryTag::EngineMisc );

        SW_SUBSYSTEM_SLOT( AlphaSubsystem, Optional, ScopeOnly );
    };

    /** @brief 만드는 순서를 보는 서브시스템입니다. */
    class BravoSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "Bravo", MemoryTag::EngineMisc );

        SW_SUBSYSTEM_SLOT( BravoSubsystem, Optional, ScopeOnly );
    };

    /** @brief 만드는 순서를 보는 서브시스템입니다. */
    class CharlieSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "Charlie", MemoryTag::EngineMisc );

        SW_SUBSYSTEM_SLOT( CharlieSubsystem, Optional, ScopeOnly );
    };

    /** @brief 만드는 순서를 보는 서브시스템입니다. */
    class DeltaSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "Delta", MemoryTag::EngineMisc );

        SW_SUBSYSTEM_SLOT( DeltaSubsystem, Optional, ScopeOnly );
    };

    /** @brief 만드는 순서를 보는 서브시스템입니다. */
    class EchoSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "Echo", MemoryTag::EngineMisc );

        SW_SUBSYSTEM_SLOT( EchoSubsystem, Optional, ScopeOnly );
    };

    /** @brief 만드는 순서를 보는 서브시스템입니다. */
    class FoxtrotSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "Foxtrot", MemoryTag::EngineMisc );

        SW_SUBSYSTEM_SLOT( FoxtrotSubsystem, Optional, ScopeOnly );
    };

    /** @brief 클라이언트 호스트에서만 서는 서브시스템입니다(등록이 `kSubsystemHost` 를 읽는다). */
    class ClientOnlySubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient;
        SW_SUBSYSTEM_NAME( "ClientOnly", MemoryTag::EngineMisc );

        SW_SUBSYSTEM_SLOT( ClientOnlySubsystem, Optional, HostOnly );
    };

    /** @brief 칸을 가진 서브시스템입니다 — 칸 길(`engine::EngineScopeUtil::getSubsystem`) 조회가 초기화 의존 검사를 지나는지 본다. */
    class SlotTestSubsystem final : public Subsystem
    {
    public:
        static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::EngineMisc;

        const utf8* getSubsystemName() const override { return "SlotTest"; }

        SW_SUBSYSTEM_SLOT( SlotTestSubsystem, Required, GameVisible );
    };

    /**
     * @brief 초기화에서 칸 길로 `SlotTestSubsystem` 을 찾는 서브시스템입니다(범위를 거치지 않는다). 의존 선언은 @p listDependency 입니다.
     * @tparam TTag 한 범위에 둘을 걸 때 타입을 가른다 — 범위는 타입마다 하나만 등록한다.
     */
    template <int32 TTag>
    class SlotLookupSubsystem final : public Subsystem
    {
    public:
        static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::EngineMisc;

        SlotLookupSubsystem( const utf8* pName, vector<const utf8*> listDependency )
            : _pName{ pName }
            , _listDependency{ std::move( listDependency ) }
        {
        }
        SubsystemInitResult initializeSubsystem() override
        {
            (void)engine::EngineScopeUtil::getSubsystem<SlotTestSubsystem>();
            return SubsystemInitResult::Succeeded;
        }
        const utf8*             getSubsystemName() const override { return _pName; }
        span<const utf8* const> getSubsystemDependencies() const override { return _listDependency; }

    private:
        const utf8*         _pName;
        vector<const utf8*> _listDependency;
    };
} // namespace sw::engine_registration_test

namespace sw
{
    SubsystemSlot engine_registration_test::RequiredValue::s_subsystemSlot{ nullptr, nullptr };
    SubsystemSlot engine_registration_test::OptionalValue::s_subsystemSlot{ nullptr, nullptr };
    SubsystemSlot engine_registration_test::ScopeOnlyValue::s_subsystemSlot{ nullptr, nullptr };
    SubsystemSlot engine_registration_test::SlotTestSubsystem::s_subsystemSlot{ nullptr, nullptr };
    SubsystemSlot engine_registration_test::AlphaSubsystem::s_subsystemSlot{ nullptr, nullptr };
    SubsystemSlot engine_registration_test::BravoSubsystem::s_subsystemSlot{ nullptr, nullptr };
    SubsystemSlot engine_registration_test::CharlieSubsystem::s_subsystemSlot{ nullptr, nullptr };
    SubsystemSlot engine_registration_test::DeltaSubsystem::s_subsystemSlot{ nullptr, nullptr };
    SubsystemSlot engine_registration_test::EchoSubsystem::s_subsystemSlot{ nullptr, nullptr };
    SubsystemSlot engine_registration_test::FoxtrotSubsystem::s_subsystemSlot{ nullptr, nullptr };
    SubsystemSlot engine_registration_test::ClientOnlySubsystem::s_subsystemSlot{ nullptr, nullptr };
} // namespace sw

namespace sw::engine
{
    /** @struct EngineRegistrationListTestAccess @brief `EngineRegistrationList` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EngineRegistrationListTestAccess
    {
        static constexpr const utf8* kFindMissingRequiredSubsystem = "findMissingRequiredSubsystem";
        static constexpr const utf8* kCollectStageSubsystems = "collectStageSubsystems";

        static const utf8*    findMissingRequiredSubsystem( const EngineRegistrationList& self ) { return test::ReflectedMethod<const utf8*()>::call( self, kFindMissingRequiredSubsystem ); }
        static expected<void> collectStageSubsystems( const EngineRegistrationList& self, EngineSubsystemPhase stage, vector<const EngineSubsystemRegistration*>& outListRecord ) { return test::ReflectedMethod<expected<void>( EngineSubsystemPhase, vector<const EngineSubsystemRegistration*>& )>::call( self, kCollectStageSubsystems, stage, outListRecord ); }
    };

    /** @struct ScopedEngineSubsystemFactoryTestAccess @brief `ScopedEngineSubsystemFactory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScopedEngineSubsystemFactoryTestAccess
    {
        static constexpr const utf8* kResolveDependencyOf = "resolveDependencyOf";

        template <class T>
        static expected<void> resolveDependency( const ScopedEngineSubsystemFactory& self )
        {
            return test::ReflectedMethod<expected<void>( uint64, uint64 )>::call( self, kResolveDependencyOf, Hash::computeTypeKey<std::remove_const_t<T>>(), Hash::computeTypeKey<T>() );
        }
    };
} // namespace sw::engine

SW_TEST_FILE_BEGIN( TestEngineSubsystemRegistration )

using namespace sw;
using namespace sw::engine_registration_test;

namespace
{
    struct EngineRegistrationTestUtil
    {
        static constexpr engine::EngineSubsystemPhase kStartup = engine::EngineSubsystemPhase::Startup;
        static constexpr engine::EngineSubsystemPhase kShared  = engine::EngineSubsystemPhase::Shared;

        /** @brief 순서대로 놓인 공장의 이름을 공백으로 잇습니다. */
        static string joinNames( const vector<const engine::EngineSubsystemRegistration*>& listRecord )
        {
            string joined;
            StringUtil::appendJoined( joined, listRecord, " ", []( const engine::EngineSubsystemRegistration* pRecord )
            { return pRecord->_pTypeName; } );
            return joined;
        }

        /** @brief 범위의 컬렉션에 더해진 순서(만든 순서)의 이름을 공백으로 잇습니다. */
        static string joinAddedNames( const SubsystemCollection& scope )
        {
            string joined;
            for ( uint32 index = 0; index < scope.getSubsystemCount(); ++index )
            {
                if ( joined.empty() == false )
                    joined += ' ';
                joined += scope.getSubsystem( index ).getSubsystemName();
            }
            return joined;
        }

        /** @brief 정렬한 초기화 순서의 이름을 공백으로 잇습니다. */
        static string joinInitializeOrder( const SubsystemCollection& scope )
        {
            string joined;
            StringUtil::appendJoined( joined, scope.getInitializeOrder(), " ", [&scope]( uint32 index )
            { return scope.getSubsystem( index ).getSubsystemName(); } );
            return joined;
        }

        /** @brief @p TGet 을 차례로 받은 뒤 @p T 를 만드는 공장입니다. */
        template <class T, class... TGet>
        static void runFactory( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
        {
            ( (void)scope.get<TGet>(), ... );
            (void)scope.emplaceSubsystem<T>();
        }

        /** @brief 받기 판정(`resolveDependency<TDependency>`)의 결과를 앞 범위의 `ResolveLog` 에 적고 @p T 를 만드는 공장입니다. 멈추는 `get` 대신 오류 길을 본다. */
        template <class T, class TDependency>
        static void runRecordingFactory( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
        {
            const expected<void> resolved = sw::engine::ScopedEngineSubsystemFactoryTestAccess::resolveDependency<TDependency>( scope );
            scope.get<ResolveLog>()._listError.push_back( resolved.has_value() ? string{} : StringUtil::toString( resolved.error() ) );
            (void)scope.emplaceSubsystem<T>();
        }
    };
    using Util = EngineRegistrationTestUtil;

} // namespace

/** @brief [EngineRegistrationTest] 등록한 타입의 칸이 범위에서 찾은 객체를 들고, 창구는 그 칸을 읽는다. 끊으면 비고 다시 묶을 수 있다 */
SW_TEST_CASE( EngineRegistrationTest, BindFillsSlotAndAccessReadsIt )
{
    engine::EngineRegistrationList                     list{};
    const engine::EngineSubsystemAutoRegister<RequiredValue> requiredRecord{ list };
    const engine::EngineSubsystemAutoRegister<OptionalValue> optionalRecord{ list };
    RequiredValue                                      required{ 7 };
    OptionalValue                                      optional{ 9 };
    SubsystemCollection                                parentScope;
    SubsystemCollection                                scope{ &parentScope };
    SW_REQUIRE_TRUE( parentScope.registerBorrowed( &required ) ); // 부모 범위까지 찾는다
    SW_REQUIRE_TRUE( scope.registerBorrowed( &optional ) );

    SW_EXPECT_TRUE( list.linkEngineSubsystems( scope ).isLinked() );
    SW_EXPECT_TRUE( &engine::EngineScopeUtil::getSubsystem<RequiredValue>() == &required );
    SW_EXPECT_EQUAL( 7, engine::EngineScopeUtil::getSubsystem<RequiredValue>()._value );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::findSubsystem<OptionalValue>() == &optional );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::findSubsystem<RequiredValue>() == &required );

    list.unlinkEngineSubsystems( scope );
    SW_EXPECT_NULL( engine::EngineScopeUtil::findSubsystem<RequiredValue>() );
    SW_EXPECT_NULL( engine::EngineScopeUtil::findSubsystem<OptionalValue>() );
}

/**
 * @brief [EngineRegistrationTest] 초기화에서 같은 목록의 서브시스템을 칸 길로 의존 선언 없이 찾으면 기동이 진다 — 범위 조회와 같은 검사다
 * @details 칸은 `initializeAll` 앞에 묶이므로 아직 서지 않은 객체를 줄 수 있다. 찾는 쪽 이름("ZLookup")이 뒤라 이름 순서로는 대상이 먼저 서지만 선언이 빠졌으면 진다.
 */
SW_TEST_CASE( EngineRegistrationTest, UndeclaredSlotLookupDuringInitializeFailsStartup )
{
    engine::EngineRegistrationList                          list{};
    const engine::EngineSubsystemAutoRegister<SlotTestSubsystem> slotRecord{ list };
    SubsystemCollection                                     scope;
    (void)scope.emplaceSubsystem<SlotTestSubsystem>();
    (void)scope.emplaceSubsystem<SlotLookupSubsystem<0>>( "ZLookup", vector<const utf8*>{} );
    SW_REQUIRE_TRUE( list.linkEngineSubsystems( scope ).isLinked() );

    const bool    bInitialized = scope.initializeAll( SubsystemHostMask::All );
    const string& error        = scope.getError();
    SW_EXPECT_FALSE( bInitialized );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( error, "'ZLookup' failed to initialize" ), error.c_str() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( error, "looked up 'SlotTest' without declaring it as a dependency" ), error.c_str() );
    list.unlinkEngineSubsystems( scope );
}

/** @brief [EngineRegistrationTest] 칸 길 조회도 선언한 의존이면 초기화 중에 찾아도 된다 */
SW_TEST_CASE( EngineRegistrationTest, DeclaredSlotLookupDuringInitializeIsAllowed )
{
    engine::EngineRegistrationList                          list{};
    const engine::EngineSubsystemAutoRegister<SlotTestSubsystem> slotRecord{ list };
    SubsystemCollection                                     scope;
    (void)scope.emplaceSubsystem<SlotTestSubsystem>();
    (void)scope.emplaceSubsystem<SlotLookupSubsystem<0>>( "ZLookup", vector<const utf8*>{ "SlotTest" } );
    SW_REQUIRE_TRUE( list.linkEngineSubsystems( scope ).isLinked() );

    SW_EXPECT_TRUE_MSG( scope.initializeAll( SubsystemHostMask::All ), scope.getError().c_str() );
    list.unlinkEngineSubsystems( scope );
}

/** @brief [EngineRegistrationTest] 필수 칸이 비면 그 타입 이름으로 알린다. 선택 칸은 비어도 알리지 않는다 */
SW_TEST_CASE( EngineRegistrationTest, MissingRequiredSlotIsReportedByName )
{
    engine::EngineRegistrationList                     list{};
    const engine::EngineSubsystemAutoRegister<RequiredValue> requiredRecord{ list };
    const engine::EngineSubsystemAutoRegister<OptionalValue> optionalRecord{ list };
    SubsystemCollection                                emptyScope;
    const engine::EngineSubsystemLinkResult            missing = list.linkEngineSubsystems( emptyScope );
    SW_REQUIRE_TRUE( missing._type == engine::EngineSubsystemLinkType::MissingRequired );
    SW_REQUIRE_NOT_NULL( missing._pTypeName );
    SW_EXPECT_EQUAL( string( "RequiredValue" ), string( missing._pTypeName ) );
    SW_EXPECT_NULL( engine::EngineScopeUtil::findSubsystem<RequiredValue>() );
    list.unlinkEngineSubsystems( emptyScope ); // 서지 못한 호스트도 끊는다 — 다음 바인딩이 거절되지 않게

    RequiredValue       required{ 1 };
    SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &required ) );
    SW_EXPECT_TRUE( list.linkEngineSubsystems( scope ).isLinked() ); // 선택 칸(OptionalValue)은 비었다
    SW_EXPECT_NULL( sw::engine::EngineRegistrationListTestAccess::findMissingRequiredSubsystem( list ) );
    list.unlinkEngineSubsystems( scope );
    SW_EXPECT_NOT_NULL( sw::engine::EngineRegistrationListTestAccess::findMissingRequiredSubsystem( list ) );
}

/**
 * @brief [EngineRegistrationTest] 필수 칸이 비어 서지 못한 엔진의 끊기는 찾은 칸을 비우고, 그 사이 다른 엔진이 묶였으면 그 칸을 건드리지 않는다
 * @details 음성 대조: 끊기가 묶인 범위를 보지 않고 비우면 뒤 엔진의 조회가 빈다.
 */
SW_TEST_CASE( EngineRegistrationTest, UnlinkOfAFailedEngineClearsOnlyItsOwnSlots )
{
    engine::EngineRegistrationList                           list{};
    const engine::EngineSubsystemAutoRegister<RequiredValue> requiredRecord{ list };
    const engine::EngineSubsystemAutoRegister<OptionalValue> optionalRecord{ list };
    OptionalValue                                            optional{ 2 };
    SubsystemCollection                                      failedScope;
    SW_REQUIRE_TRUE( failedScope.registerBorrowed( &optional ) );
    SW_REQUIRE_TRUE( list.linkEngineSubsystems( failedScope )._type == engine::EngineSubsystemLinkType::MissingRequired );
    SW_EXPECT_NULL( list.findLinkedScope() );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::findSubsystem<OptionalValue>() == &optional ); // 서지 못한 호스트도 종료하며 찾은 칸을 읽는다
    list.unlinkEngineSubsystems( failedScope );
    SW_EXPECT_NULL( engine::EngineScopeUtil::findSubsystem<OptionalValue>() );

    RequiredValue       required{ 1 };
    SubsystemCollection nextScope;
    SW_REQUIRE_TRUE( nextScope.registerBorrowed( &required ) );
    SW_REQUIRE_TRUE( list.linkEngineSubsystems( failedScope )._type == engine::EngineSubsystemLinkType::MissingRequired );
    SW_REQUIRE_TRUE( list.linkEngineSubsystems( nextScope ).isLinked() );
    list.unlinkEngineSubsystems( failedScope ); // 뒤 엔진이 묶인 다음의 종료
    SW_EXPECT_TRUE( list.findLinkedScope() == &nextScope );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::findSubsystem<RequiredValue>() == &required );
    list.unlinkEngineSubsystems( nextScope );
}

/** @brief [EngineRegistrationTest] 같은 타입을 두 줄이 등록하면 모으기가 그 이름으로 진다 — 공장이 있는 줄과 칸만 있는 줄도 같은 등록이다 */
SW_TEST_CASE( EngineRegistrationTest, SecondLineOfTheSameTypeIsRejected )
{
    engine::EngineRegistrationList                     list{};
    const engine::EngineSubsystemAutoRegister<AlphaSubsystem> factoryRecord{ list, Util::kStartup, engine::kDefaultSubsystemFactory };
    vector<const engine::EngineSubsystemRegistration*> listRecord;
    SW_REQUIRE_TRUE( sw::engine::EngineRegistrationListTestAccess::collectStageSubsystems( list, Util::kStartup, listRecord ).has_value() );
    const engine::EngineSubsystemAutoRegister<AlphaSubsystem> slotRecord{ list };
    const expected<void>                             collected = sw::engine::EngineRegistrationListTestAccess::collectStageSubsystems( list, Util::kStartup, listRecord );
    SW_REQUIRE_FALSE( collected.has_value() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( StringUtil::toString( collected.error() ), "Alpha" ), StringUtil::toString( collected.error() ) );
}

/** @brief [EngineRegistrationTest] 게임 모듈 범위에는 게임 노출 칸만, 호스트 · 에디터 범위에는 호스트 노출 칸까지 걸린다. 범위 안에서만 보이는 칸과 빈 칸은 걸지 않는다 */
SW_TEST_CASE( EngineRegistrationTest, ModuleScopeFiltersByVisibility )
{
    engine::EngineRegistrationList                     list{};
    const engine::EngineSubsystemAutoRegister<RequiredValue> requiredRecord{ list };
    const engine::EngineSubsystemAutoRegister<OptionalValue> optionalRecord{ list };
    const engine::EngineSubsystemAutoRegister<ScopeOnlyValue> scopeOnlyRecord{ list };
    RequiredValue                                      required{ 1 };
    OptionalValue                                      optional{ 2 };
    ScopeOnlyValue                                     scopeOnly{ 4 };
    SubsystemCollection                                scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &required ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &optional ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &scopeOnly ) );
    SW_REQUIRE_TRUE( list.linkEngineSubsystems( scope ).isLinked() );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::findSubsystem<ScopeOnlyValue>() == &scopeOnly ); // 엔진 안에서는 칸으로 찾는다

    SubsystemCollection gameScope;
    list.linkModuleSubsystems( gameScope, true );
    SW_EXPECT_TRUE( gameScope.find<RequiredValue>() == &required );
    SW_EXPECT_NULL( gameScope.find<OptionalValue>() );
    SW_EXPECT_NULL( gameScope.find<ScopeOnlyValue>() );

    SubsystemCollection hostScope;
    list.linkModuleSubsystems( hostScope, false );
    SW_EXPECT_TRUE( hostScope.find<RequiredValue>() == &required );
    SW_EXPECT_TRUE( hostScope.find<OptionalValue>() == &optional );
    SW_EXPECT_NULL( hostScope.find<ScopeOnlyValue>() );

    list.unlinkEngineSubsystems( scope );
    SubsystemCollection unboundScope;
    list.linkModuleSubsystems( unboundScope, false );
    SW_EXPECT_NULL( unboundScope.find<RequiredValue>() );
}

/**
 * @brief [EngineRegistrationTest] 공장은 이름 순으로 돌고, 받는 타입(`get`)의 공장은 그 자리에서 먼저 돈다. 받은 것은 수명 의존으로 적혀 초기화 순서도 정한다
 * @details Charlie 가 Echo 를, Echo 가 Delta 를, Delta 가 Alpha 를 받는다. 이름 순이면 Charlie 가 Delta · Echo 보다 앞이지만 받은 것이 먼저 서야 한다.
 *          Foxtrot 은 앞 단계(Shared)의 Bravo 를 받는다 — 앞 단계 범위는 먼저 서고 늦게 내리므로 간선 없이 그대로 찾는다.
 */
SW_TEST_CASE( EngineRegistrationTest, FactoryGetBuildsTheGottenFirstAndRecordsTheDependency )
{
    engine::EngineRegistrationList                     list{};
    const engine::EngineSubsystemAutoRegister<CharlieSubsystem> charlieRecord{ list, Util::kStartup, &Util::runFactory<CharlieSubsystem, EchoSubsystem> };
    const engine::EngineSubsystemAutoRegister<EchoSubsystem> echoRecord{ list, Util::kStartup, &Util::runFactory<EchoSubsystem, DeltaSubsystem> };
    const engine::EngineSubsystemAutoRegister<DeltaSubsystem> deltaRecord{ list, Util::kStartup, &Util::runFactory<DeltaSubsystem, AlphaSubsystem> };
    const engine::EngineSubsystemAutoRegister<AlphaSubsystem> alphaRecord{ list, Util::kStartup, &Util::runFactory<AlphaSubsystem> };
    const engine::EngineSubsystemAutoRegister<FoxtrotSubsystem> foxtrotRecord{ list, Util::kStartup, &Util::runFactory<FoxtrotSubsystem, BravoSubsystem> };
    const engine::EngineSubsystemAutoRegister<BravoSubsystem> bravoRecord{ list, Util::kShared, &Util::runFactory<BravoSubsystem> };
    vector<const engine::EngineSubsystemRegistration*> listRecord;
    SW_REQUIRE_TRUE( sw::engine::EngineRegistrationListTestAccess::collectStageSubsystems( list, Util::kStartup, listRecord ).has_value() );
    SW_EXPECT_EQUAL( string( "AlphaSubsystem CharlieSubsystem DeltaSubsystem EchoSubsystem FoxtrotSubsystem" ), Util::joinNames( listRecord ) ); // 단 순서 · 링크 순서는 보지 않는다

    SubsystemCollection          sharedScope;
    SubsystemCollection          startupScope{ &sharedScope };
    engine::EngineSubsystemFactoryContext build{ SubsystemHostMask::All };
    list.createSubsystems( Util::kShared, sharedScope, build );
    list.createSubsystems( Util::kStartup, startupScope, build );
    SW_EXPECT_EQUAL( string( "Bravo" ), Util::joinAddedNames( sharedScope ) );
    SW_EXPECT_EQUAL( string( "Alpha Delta Echo Charlie Foxtrot" ), Util::joinAddedNames( startupScope ) );

    // 받은 것이 수명 의존이 됐다 — 선언한 의존이 없으니 간선이 없었다면 이름 순(Alpha Charlie Delta Echo Foxtrot)이다.
    SW_REQUIRE_TRUE_MSG( SubsystemCollectionTestAccess::sort( startupScope ), startupScope.getError() );
    SW_EXPECT_EQUAL( string( "Alpha Delta Echo Charlie Foxtrot" ), Util::joinInitializeOrder( startupScope ) );
    SW_EXPECT_TRUE_MSG( startupScope.initializeAll( SubsystemHostMask::All ), startupScope.getError() );
    startupScope.destroyAll();
    sharedScope.destroyAll();
}

/** @brief [EngineRegistrationTest] 서로를 받는 공장 · 더 늦은 단계의 타입 · 등록 없이 같은 단계에 걸린 타입 · 어디에도 없는 타입은 받기가 이유와 함께 진다 */
SW_TEST_CASE( EngineRegistrationTest, FactoryGetRejectsCycleLaterStageAndUnregistered )
{
    engine::EngineSubsystemFactoryContext build{ SubsystemHostMask::All };
    {
        engine::EngineRegistrationList                list{};
        const engine::EngineSubsystemAutoRegister<AlphaSubsystem> alphaRecord{ list, Util::kStartup, &Util::runFactory<AlphaSubsystem, BravoSubsystem> };
        const engine::EngineSubsystemAutoRegister<BravoSubsystem> bravoRecord{ list, Util::kStartup, &Util::runRecordingFactory<BravoSubsystem, AlphaSubsystem> }; // Alpha 가 받아 돌린 Bravo 가 다시 Alpha 를 받는다
        ResolveLog                                    log;
        SubsystemCollection                           parentScope;
        SubsystemCollection                           scope{ &parentScope };
        SW_REQUIRE_TRUE( parentScope.registerBorrowed( &log ) );
        list.createSubsystems( Util::kStartup, scope, build );
        SW_REQUIRE_EQUAL( size_t{ 1 }, log._listError.size() );
        SW_EXPECT_TRUE_MSG( StringUtil::contains( log._listError[0], "서로를 받는다" ) && StringUtil::contains( log._listError[0], "Alpha" ), log._listError[0] );
    }
    {
        engine::EngineRegistrationList               list{};
        const engine::EngineSubsystemAutoRegister<AlphaSubsystem> alphaRecord{ list, Util::kShared, &Util::runRecordingFactory<AlphaSubsystem, BravoSubsystem> };
        const engine::EngineSubsystemAutoRegister<BravoSubsystem> bravoRecord{ list, Util::kStartup, &Util::runFactory<BravoSubsystem> }; // Shared 공장은 Startup 의 것을 받지 못한다
        ResolveLog                                   log;
        SubsystemCollection                          parentScope;
        SubsystemCollection                          scope{ &parentScope };
        SW_REQUIRE_TRUE( parentScope.registerBorrowed( &log ) );
        list.createSubsystems( Util::kShared, scope, build );
        SW_REQUIRE_EQUAL( size_t{ 1 }, log._listError.size() );
        SW_EXPECT_TRUE_MSG( StringUtil::contains( log._listError[0], "더 늦은 단계" ), log._listError[0] );
    }
    {
        engine::EngineRegistrationList                          list{};
        const engine::EngineSubsystemAutoRegister<AlphaSubsystem> alphaRecord{ list, Util::kStartup, &Util::runRecordingFactory<AlphaSubsystem, RequiredValue> }; // 같은 범위에 등록 없이 걸렸다
        const engine::EngineSubsystemAutoRegister<BravoSubsystem> bravoRecord{ list, Util::kStartup, &Util::runRecordingFactory<BravoSubsystem, OptionalValue> }; // 어디에도 없다
        const engine::EngineSubsystemAutoRegister<CharlieSubsystem> charlieRecord{ list, Util::kStartup, &Util::runRecordingFactory<CharlieSubsystem, ResolveLog> }; // 앞 범위에 있다 — 통과
        const engine::EngineSubsystemAutoRegister<DeltaSubsystem> deltaRecord{ list, Util::kStartup, &Util::runRecordingFactory<DeltaSubsystem, const ResolveLog> }; // const 로 받아도 const 없이 건 칸을 찾는다 — 통과
        const engine::EngineSubsystemAutoRegister<RequiredValue> slotOnlyRecord{ list }; // 공장이 없는 줄은 만드는 등록이 아니다 — 받기가 이것을 돌리려 하지 않는다
        ResolveLog                                              log;
        RequiredValue                                           required{ 1 };
        SubsystemCollection                                     parentScope;
        SubsystemCollection                                     scope{ &parentScope };
        SW_REQUIRE_TRUE( parentScope.registerBorrowed( &log ) );
        SW_REQUIRE_TRUE( scope.registerBorrowed( &required ) );
        list.createSubsystems( Util::kStartup, scope, build );
        SW_REQUIRE_EQUAL( size_t{ 4 }, log._listError.size() );
        SW_EXPECT_TRUE_MSG( StringUtil::contains( log._listError[0], "등록 없이 건 타입" ), log._listError[0] );
        SW_EXPECT_TRUE_MSG( StringUtil::contains( log._listError[1], "앞 단계에도 없는" ), log._listError[1] );
        SW_EXPECT_TRUE_MSG( log._listError[2].empty(), log._listError[2] );
        SW_EXPECT_TRUE_MSG( log._listError[3].empty(), log._listError[3] );
    }
}

/** @brief [EngineRegistrationTest] 칸은 프로세스에 하나라 묶는 범위도 하나다 — 두 번째 바인딩은 칸을 덮지 않고 거절되고, 그 범위의 끊기는 앞 바인딩을 건드리지 않는다 */
SW_TEST_CASE( EngineRegistrationTest, SecondBindIsRejectedAndKeepsTheFirst )
{
    engine::EngineRegistrationList                     list{};
    const engine::EngineSubsystemAutoRegister<RequiredValue> requiredRecord{ list };
    RequiredValue                                      first{ 1 };
    RequiredValue                                      second{ 2 };
    SubsystemCollection                                firstScope;
    SubsystemCollection                                secondScope;
    SW_REQUIRE_TRUE( firstScope.registerBorrowed( &first ) );
    SW_REQUIRE_TRUE( secondScope.registerBorrowed( &second ) );

    SW_REQUIRE_TRUE( list.linkEngineSubsystems( firstScope ).isLinked() );
    const engine::EngineSubsystemLinkResult again = list.linkEngineSubsystems( secondScope );
    SW_EXPECT_TRUE( again._type == engine::EngineSubsystemLinkType::AlreadyLinked );
    SW_EXPECT_NULL( again._pTypeName );
    SW_EXPECT_TRUE( &engine::EngineScopeUtil::getSubsystem<RequiredValue>() == &first ); // 앞 엔진의 조회가 그대로다
    SW_EXPECT_TRUE( list.findLinkedScope() == &firstScope );

    list.unlinkEngineSubsystems( secondScope ); // 묶지 못한 쪽의 종료 — 아무것도 하지 않는다
    SW_EXPECT_TRUE( engine::EngineScopeUtil::findSubsystem<RequiredValue>() == &first );
    list.unlinkEngineSubsystems( firstScope );
    SW_EXPECT_NULL( engine::EngineScopeUtil::findSubsystem<RequiredValue>() );
    SW_EXPECT_NULL( list.findLinkedScope() );
    SW_EXPECT_TRUE( list.linkEngineSubsystems( secondScope ).isLinked() ); // 끊은 뒤에는 다시 묶인다
    SW_EXPECT_TRUE( &engine::EngineScopeUtil::getSubsystem<RequiredValue>() == &second );
    list.unlinkEngineSubsystems( secondScope );
}

/** @brief [EngineRegistrationTest] 하네스의 엔진이 선 프로세스에서 엔진 서비스를 또 묶으면 거절되고 지금 엔진의 서비스가 그대로다(프로세스당 엔진 하나) */
SW_TEST_CASE( EngineRegistrationTest, RunningEngineRejectsASecondEngineBinding )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() );
    QuitRequestSubsystem* const             pBefore = &engine::EngineScopeUtil::getSubsystem<QuitRequestSubsystem>();
    SubsystemCollection                     otherScope;
    const engine::EngineSubsystemLinkResult result = engine::EngineScopeUtil::getRegistrationList().linkEngineSubsystems( otherScope );
    SW_EXPECT_TRUE( result._type == engine::EngineSubsystemLinkType::AlreadyLinked );
    engine::EngineScopeUtil::getRegistrationList().unlinkEngineSubsystems( otherScope ); // 두 번째 엔진의 종료 길 — 지금 엔진의 칸을 비우지 않는다
    SW_EXPECT_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() );
    SW_EXPECT_TRUE( &engine::EngineScopeUtil::getSubsystem<QuitRequestSubsystem>() == pBefore );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getEngineSubsystems() != &otherScope );
}

/**
 * @brief [EngineRegistrationTest] 공장이 목록에만 더한 짝(`add`)도 그 공장의 받기에 기댄다 — 짝이 주인과 함께 받은 것보다 늦게 서고 먼저 내린다
 * @details 주인 공장이 짝 단계(`addStep`)를 함께 더하는 꼴(`FrameProfilerSubsystem` · `ModuleLoadPhaseSubsystem`)이다. 간선이 없으면 이름 순(Charlie Echo Foxtrot)이다.
 */
SW_TEST_CASE( EngineRegistrationTest, ListOnlyHelperOfAFactoryDependsOnItsGets )
{
    struct HelperFactory
    {
        static void runFactory( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& build )
        {
            (void)build;
            (void)scope.get<FoxtrotSubsystem>();
            (void)scope.emplaceSubsystem<EchoSubsystem>();
            (void)scope.getScope().add( make_unique<CharlieSubsystem>() );
        }
    };
    engine::EngineRegistrationList                     list{};
    const engine::EngineSubsystemAutoRegister<EchoSubsystem> echoRecord{ list, Util::kStartup, &HelperFactory::runFactory };
    const engine::EngineSubsystemAutoRegister<FoxtrotSubsystem> foxtrotRecord{ list, Util::kStartup, &Util::runFactory<FoxtrotSubsystem> };
    SubsystemCollection                       scope;
    engine::EngineSubsystemFactoryContext              build{ SubsystemHostMask::All };
    list.createSubsystems( Util::kStartup, scope, build );
    SW_REQUIRE_TRUE_MSG( SubsystemCollectionTestAccess::sort( scope ), scope.getError() );
    SW_EXPECT_EQUAL( string( "Foxtrot Charlie Echo" ), Util::joinInitializeOrder( scope ) );
}

/**
 * @brief [EngineRegistrationTest] 호스트가 겹치지 않는 등록은 공장이 돌지 않고, 그 타입을 받는 공장은 받는 자리에서 이유와 함께 진다
 * @details 전용 서버 호스트에서 클라이언트 전용 `ClientOnly` 는 서지 않는다(공장이 역할을 보고 거르지 않는다). 변이: 목록이 거르지 않으면 `ClientOnly` 가 서서 첫 단언이 진다.
 */
SW_TEST_CASE( EngineRegistrationTest, FactoryOfAnotherHostIsSkippedAndGettingItIsRejected )
{
    engine::EngineRegistrationList                                list{};
    const engine::EngineSubsystemAutoRegister<ClientOnlySubsystem> clientRecord{ list, Util::kStartup, &Util::runFactory<ClientOnlySubsystem> };
    const engine::EngineSubsystemAutoRegister<AlphaSubsystem> alphaRecord{ list, Util::kStartup, &Util::runFactory<AlphaSubsystem> };
    SubsystemCollection                                  serverScope;
    engine::EngineSubsystemFactoryContext                         serverBuild{ EngineSubsystemHost::kServer };
    list.createSubsystems( Util::kStartup, serverScope, serverBuild );
    SW_EXPECT_EQUAL( string( "Alpha" ), Util::joinAddedNames( serverScope ) );

    SubsystemCollection          clientScope;
    engine::EngineSubsystemFactoryContext clientBuild{ EngineSubsystemHost::kClient };
    list.createSubsystems( Util::kStartup, clientScope, clientBuild );
    SW_EXPECT_EQUAL( string( "Alpha ClientOnly" ), Util::joinAddedNames( clientScope ) );

    engine::EngineRegistrationList                              testList{};
    const engine::EngineSubsystemAutoRegister<ClientOnlySubsystem> clientOnlyRecord{ testList, Util::kStartup, &Util::runFactory<ClientOnlySubsystem> };
    const engine::EngineSubsystemAutoRegister<BravoSubsystem> bravoRecord{ testList, Util::kStartup, &Util::runRecordingFactory<BravoSubsystem, ClientOnlySubsystem> }; // 서버에서 ClientOnly 를 받는다
    ResolveLog                                                  log;
    SubsystemCollection                                         parentScope;
    SubsystemCollection                                         childScope{ &parentScope };
    SW_REQUIRE_TRUE( parentScope.registerBorrowed( &log ) );
    testList.createSubsystems( Util::kStartup, childScope, serverBuild );
    SW_REQUIRE_EQUAL( size_t{ 1 }, log._listError.size() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( log._listError[0], "이 호스트에서 만들지 않는" ) && StringUtil::contains( log._listError[0], "ClientOnly" ), log._listError[0] );
}

/**
 * @brief [EngineRegistrationTest] 서브시스템이 든 명령줄 · 전역 변수 표의 칸은 주인(명령줄 서브시스템)을 안다 — 빌린 칸이면 초기화 중 조회가 의존 검사를 빠져나간다
 * @details 코어 범위가 `exposeMember` 로 건다(`Engine::initialize`). 예전 `bind` 는 주인이 비어 선언을 빠뜨린 조회가 검사를 지났고, 범위를 허문 뒤에도 칸이 매달렸다.
 */
SW_TEST_CASE( EngineRegistrationTest, CommandLineSlotsKnowTheirOwner )
{
    SW_REQUIRE_TRUE( SubsystemSlotOf<CommandLine>::getSlot()._pBound != nullptr );
    SW_EXPECT_TRUE( SubsystemSlotOf<CommandLine>::getSlot()._pOwner != nullptr );
    SW_REQUIRE_TRUE( SubsystemSlotOf<GlobalVariableManager>::getSlot()._pBound != nullptr );
    SW_EXPECT_TRUE( SubsystemSlotOf<GlobalVariableManager>::getSlot()._pOwner == SubsystemSlotOf<CommandLine>::getSlot()._pOwner );
}

SW_TEST_FILE_END()
