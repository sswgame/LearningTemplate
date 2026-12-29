// RegistrationList — 중복 · nullptr 거절과 빼기의 순서, 저장소 유지 · 보관 저장소로 돌아가기, 이름 사본 · 이름 중복, (순서, 이름) 정렬, 전역 열거.
// 구독으로 올리기(`subscribe`): 구독이 풀리면 주인의 해제 함수가 그 항목으로 불리고, 거절은 빈 구독이며, 목록이 먼저 사라지면 구독이 무효가 된다.
#include "pch.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/Container/unordered_set.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Registry/ModuleObjectAutoRegister.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Registry/ScopedChainHead.h"

namespace sw
{
    /** @struct RegistrationListBaseTestAccess @brief `RegistrationListBase` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RegistrationListBaseTestAccess
    {
        static void   collect( vector<const RegistrationListBase*>& outListRegistration ) { RegistrationListBase::collect( outListRegistration ); }
        static uint32 getListCount() { return RegistrationListBase::getListCount(); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestRegistrationList )

using namespace sw;

namespace
{
    /** @brief 등록 대상 역할만 하는 객체입니다. 레지스트리는 소유하지 않으므로 테스트가 들고 있습니다. */
    struct RegistrationTestItem
    {
        int32 _value{ 0 };
    };

    /** @brief 해제 함수에서 빼고 뒷정리 횟수를 세는 주인입니다(레지스트리가 하는 일과 같은 모양). */
    class SubscribedOwner
    {
    public:
        RegistrationList<RegistrationTestItem> _list{ "Test.SubscribedItem", SW_DELEGATE_METHOD( RegistrationList<RegistrationTestItem>::ReleaseFunction, &SubscribedOwner::releaseItem, this ) };
        int32                                  _releaseCount{ 0 };
        void                                   releaseItem( RegistrationTestItem* pItem )
        {
            if ( _list.remove( pItem ) )
                ++_releaseCount;
        }
    };

    /** @brief 잠금 없는 정적 목록에 오르는 이름 표 줄입니다(`NamedEntryRegistry`). */
    struct SubscribedEntry
    {
        static constexpr const utf8* kEntryType = "Test subscribed entry";

        const utf8* _pName{ nullptr };

        const utf8* getEntryName() const { return _pName; }
        static SW_DEFINE_REGISTRATION_LIST( getEntries, const SubscribedEntry, "Test.SubscribedEntry" )
    };

    /** @brief 잠금 목록에 오르는 이름 표 줄입니다 — `subscribeEntry` 가 두 목록 꼴에서 같은 호출로 컴파일되는지 본다. */
    struct SubscribedLockedEntry
    {
        static constexpr const utf8* kEntryType = "Test subscribed locked entry";

        const utf8* _pName{ nullptr };

        const utf8* getEntryName() const { return _pName; }
        static SW_DEFINE_LOCKED_REGISTRATION_LIST( getEntries, const SubscribedLockedEntry, "Test.SubscribedLockedEntry" )
    };

    /** @brief 서브시스템을 찾지 않는 범위입니다(정적 등록자의 attach · detach 인자). */
    struct NoSubsystemScope final : ISubsystemLocator
    {
        void*                    findInScope( uint64 /*typeHash*/ ) const override { return nullptr; }
        const ISubsystemLocator* getParentScope() const override { return nullptr; }
    };
} // namespace

// ------------------------------------------------------------------------------
// RegistrationListTest — 엔진 · 에디터 레지스트리의 공통 모양
// ------------------------------------------------------------------------------
/**
 * @brief [RegistrationListTest] 같은 객체 · nullptr 는 한 번도 더 오르지 않고, 빼기는 남은 것의 등록 순서를 지킨다
 * @details 빛 · 카메라 · 모듈 언로드 리스너가 이 모양이다. 빼기가 맨 뒤를 빈자리로 옮기면(swap-and-pop) "등록된 첫 빛" 이 빼기마다 바뀐다.
 */
SW_TEST_CASE( RegistrationListTest, RejectsDuplicatesAndKeepsInsertionOrderOnRemove )
{
    RegistrationTestItem first{ 1 };
    RegistrationTestItem second{ 2 };
    RegistrationTestItem third{ 3 };

    RegistrationList<RegistrationTestItem> list{ "TestList" };
    SW_EXPECT_TRUE( list.add( &first ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.add( &second ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.add( &third ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.add( &second ) == RegistrationResult::AlreadyPresent );
    SW_EXPECT_TRUE( list.add( nullptr ) == RegistrationResult::NullItem );
    SW_REQUIRE_EQUAL( 3u, list.getCount() );

    SW_EXPECT_TRUE( list.remove( &first ) );
    SW_EXPECT_FALSE( list.remove( &first ) );
    SW_REQUIRE_EQUAL( 2u, list.getCount() );
    SW_EXPECT_EQUAL( &second, list.getAt( 0 ) );
    SW_EXPECT_EQUAL( &third, list.getAt( 1 ) );
    SW_EXPECT_FALSE( list.contains( &first ) );
    SW_EXPECT_TRUE( list.contains( &third ) );
}

/**
 * @brief [RegistrationListTest] 빼기는 남은 항목을 새 저장소로 옮기지 않고, 마지막 항목을 빼면 저장소를 놓는다
 * @details 종료 누수 보고는 창 안에서 태어나 살아 있는 블록을 센다. 빼기가 줄이려고 다시 잡으면 기동 전에 오른 남은 등록이 창 안에서 태어난 새 블록으로
 *          옮겨 가 "EngineMisc 가 늘었다" 고 남았다(모듈 언로드마다 레지스트리 다섯 곳, Debug 약 10 KB).
 */
SW_TEST_CASE( RegistrationListTest, RemoveKeepsTheStorageAndReleasesItWhenEmpty )
{
    RegistrationTestItem first{ 1 };
    RegistrationTestItem second{ 2 };
    RegistrationTestItem third{ 3 };

    RegistrationList<RegistrationTestItem> list{ "TestList" };
    SW_EXPECT_TRUE( list.add( &first, "first registration with a name longer than the small buffer" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.add( &second, "second" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.add( &third, "third" ) == RegistrationResult::Added );
    RegistrationTestItem* const* const pStorage = list.getItems().data();

    SW_EXPECT_TRUE( list.remove( &first ) );
    SW_EXPECT_EQUAL( pStorage, list.getItems().data() );
    SW_EXPECT_TRUE( list.remove( &third ) );
    SW_EXPECT_EQUAL( pStorage, list.getItems().data() );
    SW_EXPECT_EQUAL( &second, list.findByName( "second" ) );

    SW_EXPECT_TRUE( list.remove( &second ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, list.getItems().capacity() );
}

/**
 * @brief [RegistrationListTest] 넣기가 저장소를 키우면 처음 저장소를 보관했다가, 키운 뒤 오른 항목이 다 빠지면 그 저장소로 돌아간다
 * @details 기동 뒤에 오른 에디터 모듈 · Undo 스택이 프로세스 정적 레지스트리를 키우면 키운 저장소가 프로세스 끝까지 살아 종료 누수 보고에 남았다(Debug 약 47 KB).
 *          보관은 기준선(`MemoryProfiler::captureMemoryLeakBaseline`)이 켠 뒤에만 한다 — 그 전 키우기(항목 하나 → 둘)의 블록을 들고 있으면 돌아갈 일이 없다.
 *          키우기 전 항목 하나를 그동안 빼도(남은 것이 처음 저장소의 부분집합) 돌아가고, 이름 · 순서는 그대로다.
 */
SW_TEST_CASE( RegistrationListTest, GrowthReturnsToTheKeptStorageWhenLaterItemsLeave )
{
    // 기준선 전에는 끄고, 이른 항목을 올린 뒤 기준선처럼 켠다. 케이스가 끝나면 원래 값으로 되돌린다.
    const bool      bWasKeeping = RegistrationListBase::setStorageKeptOnGrowth( false );
    const ScopeExit restoreKeeping{ [bWasKeeping]()
    { (void)RegistrationListBase::setStorageKeptOnGrowth( bWasKeeping ); } };

    RegistrationTestItem arrEarly[4]{};
    RegistrationTestItem late{};
    RegistrationTestItem lateSecond{};

    RegistrationList<RegistrationTestItem> list{ "TestList" };
    const string                           arrName[4] = { "early zero with a name longer than the small buffer", "early one", "early two", "early three" };
    for ( uint32 index = 0; index < 4; ++index )
    {
        SW_EXPECT_TRUE( list.add( &arrEarly[index], arrName[index] ) == RegistrationResult::Added );
    }
    SW_REQUIRE_EQUAL( list.getItems().size(), list.getItems().capacity() ); // 다음 넣기가 키운다
    RegistrationTestItem* const* const pEarlyStorage = list.getItems().data();
    (void)RegistrationListBase::setStorageKeptOnGrowth( true );

    SW_EXPECT_TRUE( list.add( &late, "late" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.add( &lateSecond, "late second" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( pEarlyStorage != list.getItems().data() );

    SW_EXPECT_TRUE( list.remove( &arrEarly[1] ) );
    SW_EXPECT_TRUE( list.remove( &late ) );
    SW_EXPECT_TRUE( pEarlyStorage != list.getItems().data() ); // 키운 뒤 오른 항목이 아직 남았다
    SW_EXPECT_TRUE( list.remove( &lateSecond ) );
    SW_EXPECT_EQUAL( pEarlyStorage, list.getItems().data() );

    SW_REQUIRE_EQUAL( 3u, list.getCount() );
    SW_EXPECT_EQUAL( &arrEarly[0], list.getAt( 0 ) );
    SW_EXPECT_EQUAL( &arrEarly[2], list.getAt( 1 ) );
    SW_EXPECT_EQUAL( &arrEarly[3], list.getAt( 2 ) );
    SW_EXPECT_EQUAL( &arrEarly[0], list.findByName( arrName[0] ) );
    SW_EXPECT_EQUAL( &arrEarly[3], list.findByName( "early three" ) );
    SW_EXPECT_TRUE( list.findByName( "late" ) == nullptr );

    // 돌아간 뒤에 다시 키워도 같은 규칙이다.
    SW_EXPECT_TRUE( list.add( &late, "late" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.add( &arrEarly[1], "early one" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.remove( &late ) );
    SW_EXPECT_TRUE( list.remove( &arrEarly[1] ) );
    SW_EXPECT_EQUAL( pEarlyStorage, list.getItems().data() );
}

/**
 * @brief [RegistrationListTest] 이름은 올릴 때 복사하고, 같은 이름의 다른 객체는 거절해 먼저 것을 둔다
 * @details 에셋 캐시 레지스트리가 이 모양이다 — 모듈이 내리지 않고 사라진 캐시의 이름을 그 객체에 묻지 않고 말해야 한다.
 */
SW_TEST_CASE( RegistrationListTest, CopiesNamesAndRejectsADuplicateName )
{
    RegistrationTestItem material{};
    RegistrationTestItem impostor{};
    RegistrationTestItem nameless{};

    RegistrationList<RegistrationTestItem> list{ "TestList" };
    {
        string transientName = "Material";
        SW_EXPECT_TRUE( list.add( &material, transientName ) == RegistrationResult::Added );
        transientName = "Overwritten";
    }
    SW_EXPECT_TRUE( list.add( &impostor, "Material" ) == RegistrationResult::DuplicateName );
    SW_EXPECT_TRUE( list.add( &nameless ) == RegistrationResult::Added );

    SW_EXPECT_EQUAL( &material, list.findByName( "Material" ) );
    SW_EXPECT_NULL( list.findByName( "Overwritten" ) );
    SW_EXPECT_NULL( list.findByName( "" ) );
    SW_EXPECT_EQUAL( string( "Material" ), list.getNameAt( 0 ) );
    SW_EXPECT_FALSE( list.contains( &impostor ) );

    // 이름으로 찾지 못하는 것은 이름 없는 항목뿐이다 — 빼면 이름도 같이 빠진다.
    SW_EXPECT_TRUE( list.remove( &material ) );
    SW_EXPECT_NULL( list.findByName( "Material" ) );
    SW_EXPECT_TRUE( list.add( &impostor, "Material" ) == RegistrationResult::Added );
}

/**
 * @brief [RegistrationListTest] 잠금을 든 목록의 한 줄 판(subscribe · 구독 해제 · contains · findByName · collectNames · joinNames)은 목록과 같은 결과를 내고
 *        잠금을 쥔 채 돌아오지 않는다(이어 부르는 호출이 멈추지 않는다)
 */
SW_TEST_CASE( RegistrationListTest, LockedListCallsMatchTheListOnes )
{
    RegistrationTestItem first{};
    RegistrationTestItem second{};

    LockedRegistrationList<RegistrationTestItem> list{ "TestLockedList" };
    Subscription                                 firstRegistration  = list.subscribe( &first, "Probe", "First" );
    Subscription                                 secondRegistration = list.subscribe( &second, "Probe", "Second" );
    SW_EXPECT_TRUE( firstRegistration.isActive() );
    SW_EXPECT_TRUE( secondRegistration.isActive() );
    SW_EXPECT_TRUE( list.contains( &second ) );
    SW_EXPECT_EQUAL( &first, list.findByName( "First" ) );
    SW_EXPECT_TRUE( list.joinNames() == "First, Second" );

    vector<string> listName{ "Kept" };
    list.collectNames( listName ); // 뒤에 붙인다 — 있던 것은 둔다
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listName.size() );
    SW_EXPECT_TRUE( listName[0] == "Kept" && listName[2] == "Second" );

    // 같은 항목을 다시 올리면 빈 구독이고, 구독이 범위를 벗어나면 그 항목만 빠진다.
    const Subscription again = list.subscribe( &first, "Probe", "Again" );
    SW_EXPECT_FALSE( again.isActive() );
    RegistrationTestItem scoped{};
    {
        const Subscription scopedRegistration = list.subscribe( &scoped, "Probe", "Scoped" );
        SW_EXPECT_TRUE( list.contains( &scoped ) );
    }
    SW_EXPECT_FALSE( list.contains( &scoped ) );
    SW_EXPECT_TRUE( list.contains( &first ) );

    const uint32 generation = list.getRemovalGeneration();
    firstRegistration.reset();
    SW_EXPECT_FALSE( list.contains( &first ) );
    SW_EXPECT_NULL( list.findByName( "First" ) );
    SW_EXPECT_TRUE( list.getRemovalGeneration() != generation );
    secondRegistration.reset(); // 비우고 끝낸다 — 저장소를 놓는다
    SW_EXPECT_FALSE( list.contains( &second ) );
}

/** @brief [RegistrationListTest] `Reject`(기본) 목록의 `addOrLogError` 는 겹친 이름에 공용 겹침 줄을 남기고 먼저 것을 둔 채 `DuplicateName` 을 돌려준다 */
SW_TEST_CASE( RegistrationListTest, RejectPolicyKeepsTheFirstAndReturnsDuplicateName )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    RegistrationTestItem                   first{ 1 };
    RegistrationTestItem                   second{ 2 };
    RegistrationList<RegistrationTestItem> list{ "TestRejectPolicyList" };
    SW_EXPECT_TRUE( list.addOrLogError( &first, "Probe", "Same" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.addOrLogError( &second, "Probe", "Same" ) == RegistrationResult::DuplicateName );
    SW_EXPECT_EQUAL( &first, list.findByName( "Same" ) );
    SW_EXPECT_EQUAL( 1u, list.getCount() );
    SW_EXPECT_TRUE( list.remove( &first ) );
}

/** @brief [RegistrationListTest] 자식 역할: `Fatal` 목록에 같은 이름을 두 번 올린다. 둘째 `addOrLogError` 에서 멈춰야 한다. */
SW_TEST_CHILD_ROLE( RegistrationListTest, FatalPolicyDuplicateChild )
{
    RegistrationTestItem                                               first{ 1 };
    RegistrationTestItem                                               second{ 2 };
    RegistrationList<RegistrationTestItem, DuplicateNamePolicy::Fatal> list{ "TestFatalPolicyList" };
    SW_EXPECT_TRUE( list.addOrLogError( &first, "Fatal probe", "Same" ) == RegistrationResult::Added );
    (void)list.addOrLogError( &second, "Fatal probe", "Same" );
    SW_EXPECT_TRUE( false ); // 여기까지 오면 멈추지 않은 것이다
}

/** @brief [RegistrationListTest] `Fatal` 목록에서 겹친 이름은 오류 줄을 남긴 뒤 프로세스를 멈춘다(0 이 아닌 종료 코드와 멈춘 까닭 글) */
SW_TEST_CASE( RegistrationListTest, FatalPolicyStopsTheProcessOnDuplicateName, ._pTags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    const test::ChildRunResult child = test::ChildRunResult::runChildRole( "RegistrationListTest.FatalPolicyDuplicateChild", {}, Duration::fromSeconds( 120 ) );
    SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, "Fatal probe 'Same' is registered twice" ), child.getOutputTail() );
}

/**
 * @brief [RegistrationListTest] (순서 값, 이름) 정렬 목록은 등록 순서와 무관하게 같은 순서이고, 이름을 요구하면 빈 이름을 거절한다
 * @details 에디터 확장 레지스트리가 이 모양이다 — 정적 초기화 순서는 번역 단위마다 달라 등록 순서로 보여 주면 빌드마다 메뉴가 바뀐다.
 */
SW_TEST_CASE( RegistrationListTest, OrdersByOrderThenNameAndRequiresNames )
{
    RegistrationTestItem late{};
    RegistrationTestItem earlyB{};
    RegistrationTestItem earlyA{};
    RegistrationTestItem unnamed{};

    RegistrationList<RegistrationTestItem> list{ "TestList", RegistrationOrder::ByOrderThenName };
    SW_EXPECT_TRUE( list.add( &late, "Late", 10 ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.add( &earlyB, "B", 0 ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.add( &earlyA, "A", 0 ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( list.add( &unnamed ) == RegistrationResult::EmptyName );
    SW_REQUIRE_EQUAL( 3u, list.getCount() );
    SW_EXPECT_EQUAL( &earlyA, list.getAt( 0 ) );
    SW_EXPECT_EQUAL( &earlyB, list.getAt( 1 ) );
    SW_EXPECT_EQUAL( &late, list.getAt( 2 ) );

    list.clear();
    SW_EXPECT_EQUAL( 0u, list.getCount() );
    SW_EXPECT_NULL( list.findByName( "A" ) );
}

/**
 * @brief [RegistrationListTest] 이름 색인 찾기는 목록의 대소문자 규칙을 따르고, 가운데 빼기 · 정렬 넣기 뒤에도 같은 항목을 찾는다
 * @details 대소문자를 보는 목록은 `Foo` 와 `foo` 를 따로 올리고(해시는 접어도 비교가 가른다), 무시하는 목록은 겹친 이름으로 거절한다.
 */
SW_TEST_CASE( RegistrationListTest, NameIndexFollowsTheCaseRuleAndSurvivesRemoval )
{
    RegistrationTestItem upper{ 1 };
    RegistrationTestItem lower{ 2 };
    RegistrationTestItem middle{ 3 };

    RegistrationList<RegistrationTestItem> caseSensitive{ "TestList", RegistrationOrder::ByOrderThenName };
    SW_EXPECT_TRUE( caseSensitive.add( &upper, "Foo", 5 ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( caseSensitive.add( &lower, "foo", 0 ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( caseSensitive.add( &middle, "Bar", 1 ) == RegistrationResult::Added );
    SW_EXPECT_EQUAL( &upper, caseSensitive.findByName( "Foo" ) );
    SW_EXPECT_EQUAL( &lower, caseSensitive.findByName( "foo" ) );
    SW_EXPECT_NULL( caseSensitive.findByName( "FOO" ) );
    SW_EXPECT_EQUAL( &lower, caseSensitive.getAt( 0 ) ); // 정렬 넣기는 색인과 무관하다
    SW_EXPECT_TRUE( caseSensitive.remove( &middle ) );
    SW_EXPECT_NULL( caseSensitive.findByName( "Bar" ) );
    SW_EXPECT_EQUAL( &upper, caseSensitive.findByName( "Foo" ) );

    RegistrationList<RegistrationTestItem> ignoreCase{ "TestList", RegistrationOrder::Insertion, TextCase::IgnoreCase };
    SW_EXPECT_TRUE( ignoreCase.add( &upper, "Foo" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( ignoreCase.add( &lower, "FOO" ) == RegistrationResult::DuplicateName );
    SW_EXPECT_TRUE( ignoreCase.add( &middle, "Bar" ) == RegistrationResult::Added );
    SW_EXPECT_EQUAL( &upper, ignoreCase.findByName( "fOO" ) );
    SW_EXPECT_EQUAL( &middle, ignoreCase.findByName( "BAR" ) );
    // 순번 찾기도 같은 규칙이고, 올린 철자는 그 순번의 이름으로 읽는다(리그 노드 종류의 등록 이름).
    const optional<uint32> middleIndex = ignoreCase.findIndexByName( "bar" );
    SW_REQUIRE_TRUE( middleIndex.has_value() );
    SW_EXPECT_EQUAL( 1u, *middleIndex );
    SW_EXPECT_EQUAL( string( "Bar" ), ignoreCase.getNameAt( *middleIndex ) );
    SW_EXPECT_FALSE( ignoreCase.findIndexByName( "Baz" ).has_value() );
    SW_EXPECT_FALSE( ignoreCase.findIndexByName( "" ).has_value() );
    SW_EXPECT_TRUE( ignoreCase.remove( &upper ) );
    SW_EXPECT_NULL( ignoreCase.findByName( "foo" ) );
    SW_EXPECT_TRUE( ignoreCase.add( &lower, "FOO" ) == RegistrationResult::Added );
    SW_EXPECT_EQUAL( &lower, ignoreCase.findByName( "Foo" ) );
}

/**
 * @brief [RegistrationListTest] 목록은 살아 있는 동안만 전역 열거(`RegistrationListBase::collect`)에 이름 · 항목 수와 함께 나오고, 사라지면 빠진다
 * @details 열거는 모듈 로드 · 언로드 뒤 항목이 빠졌는지, 같은 이름이 둘 올랐는지를 한곳에서 보는 길이다.
 */
SW_TEST_CASE( RegistrationListTest, ListAppearsInTheGlobalEnumerationWhileAlive )
{
    const uint32 listCountBefore = RegistrationListBaseTestAccess::getListCount();
    {
        RegistrationTestItem                   first{ 1 };
        RegistrationTestItem                   second{ 2 };
        RegistrationList<RegistrationTestItem> list{ "EnumerationProbeList" };
        SW_EXPECT_TRUE( list.add( &first, "first" ) == RegistrationResult::Added );
        SW_EXPECT_TRUE( list.add( &second, "second" ) == RegistrationResult::Added );
        SW_EXPECT_EQUAL( listCountBefore + 1u, RegistrationListBaseTestAccess::getListCount() );

        vector<const RegistrationListBase*> listRegistration;
        RegistrationListBaseTestAccess::collect( listRegistration );
        SW_REQUIRE_EQUAL( static_cast<size_t>( listCountBefore + 1u ), listRegistration.size() );

        const RegistrationListBase* pFound = nullptr;
        for ( const RegistrationListBase* pList : listRegistration )
        {
            if ( string_view{ pList->getListName() } == "EnumerationProbeList" )
                pFound = pList;
        }
        SW_REQUIRE_NOT_NULL( pFound );
        SW_EXPECT_EQUAL( 2u, pFound->getCount() );
        SW_EXPECT_TRUE( string_view{ pFound->getNameAt( 0 ) } == "first" );
        SW_EXPECT_TRUE( string_view{ pFound->getNameAt( 1 ) } == "second" );

        // 살아 있는 모든 목록에서 같은 이름이 둘 오르지 않았다(리로드 표지 밖의 중복은 목록이 거절한다).
        for ( const RegistrationListBase* pList : listRegistration )
        {
            unordered_set<string> uniqueName; // 테스트 케이스 목록만 1 만 줄이 넘는다 — 이름 쌍마다 견주지 않는다
            for ( uint32 index = 0; index < pList->getCount(); ++index )
            {
                const string& name = pList->getNameAt( index );
                if ( name.empty() == false )
                    SW_EXPECT_TRUE_MSG( uniqueName.insert( name ).second, pList->getListName() );
            }
        }
    }
    SW_EXPECT_EQUAL( listCountBefore, RegistrationListBaseTestAccess::getListCount() );
}

// ------------------------------------------------------------------------------
// 구독으로 올리기(`subscribe`) — 잠금 목록 · 하나만 받는 대상(`bindOrLogError`) · 이름 표(`subscribeEntry`) · 정적 등록자의 구독 꼴도 같은 규칙이다
// ------------------------------------------------------------------------------
SW_TEST_CASE( RegistrationListTest, SubscriptionReleaseCallsTheOwnerWithTheItem )
{
    SubscribedOwner      owner;
    RegistrationTestItem first;
    RegistrationTestItem second;
    Subscription         firstSubscription  = owner._list.subscribe( &first, "Test item", "First" );
    Subscription         secondSubscription = owner._list.subscribe( &second, "Test item", "Second" );
    SW_EXPECT_TRUE( firstSubscription.isActive() );
    SW_EXPECT_EQUAL( 2u, owner._list.getCount() );
    firstSubscription.reset();
    SW_EXPECT_EQUAL( 1, owner._releaseCount );
    SW_EXPECT_FALSE( owner._list.contains( &first ) );
    SW_EXPECT_TRUE( owner._list.getAt( 0 ) == &second ); // 남은 것의 순서는 그대로
}

SW_TEST_CASE( RegistrationListTest, RejectedSubscribedAddIsAnEmptySubscription )
{
    SubscribedOwner      owner;
    RegistrationTestItem item;
    const Subscription   subscription = owner._list.subscribe( &item, "Test item" );
    const Subscription   again        = owner._list.subscribe( &item, "Test item" ); // 이미 올라 있다 — 먼저 받은 구독이 쥔다
    SW_EXPECT_TRUE( subscription.isActive() );
    SW_EXPECT_FALSE( again.isActive() );
    SW_EXPECT_EQUAL( 1u, owner._list.getCount() );
}

SW_TEST_CASE( RegistrationListTest, ClearInvalidatesSubscriptionsWithoutCallingTheOwner )
{
    SubscribedOwner      owner;
    RegistrationTestItem item;
    Subscription         subscription = owner._list.subscribe( &item, "Test item" );
    owner._list.clear();
    SW_EXPECT_FALSE( subscription.isActive() );
    subscription.reset();
    SW_EXPECT_EQUAL( 0, owner._releaseCount );
}

/** @brief [RegistrationListTest] 잠금 목록이 겹친 이름을 거절하면 빈 구독이고 먼저 것을 둔다. 목록이 먼저 사라지면 남은 구독은 무효다 */
SW_TEST_CASE( RegistrationListTest, LockedSubscriptionRejectsADuplicateAndOutlivesTheList )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    RegistrationTestItem first;
    RegistrationTestItem impostor;
    Subscription         survivor;
    {
        LockedRegistrationList<RegistrationTestItem> list{ "Test.LockedSubscribedItem" };
        survivor                    = list.subscribe( &first, "Test item", "Name" );
        const Subscription rejected = list.subscribe( &impostor, "Test item", "Name" );
        SW_EXPECT_FALSE( rejected.isActive() );
        SW_EXPECT_TRUE( list.findByName( "Name" ) == &first );
    }
    SW_EXPECT_FALSE( survivor.isActive() );
    survivor.reset();
}

/** @brief [RegistrationListTest] 함수 형식 대상(`Subscription::Target<void( X& ), Single>`)도 `bindOrLogError` 로 걸고 구독이 풀리면 빈다 — 렌더 진단 · 렌더 설정 덮기 창구가 이 꼴이다 */
SW_TEST_CASE( RegistrationListTest, FunctionTargetBindSubscriptionClearsTheTarget )
{
    struct FunctionItem
    {
        static void fill( int32& inoutValue ) { inoutValue = 7; }
    };
    Subscription::Target<void( int32& ), Subscription::Capacity::Single> target{ "Test.FunctionTarget" };
    Subscription                                                         subscription = RegistrationUtil::bindOrLogError( target, &FunctionItem::fill, "Test target function" );
    SW_REQUIRE_TRUE( subscription.isActive() );
    SW_REQUIRE_TRUE( target.get() == &FunctionItem::fill );
    int32 value = 0;
    target.get()( value );
    SW_EXPECT_EQUAL( 7, value );
    subscription.reset();
    SW_EXPECT_TRUE( target.get() == nullptr );
}

/** @brief [RegistrationListTest] 하나만 받는 대상에 둘째 항목 · null 을 `bindOrLogError` 하면 거절 로그와 빈 구독이고, 같은 항목은 로그 없이 빈 구독이다. 먼저 건 항목이 남는다 */
SW_TEST_CASE( RegistrationListTest, TargetBindRejectsASecondItem )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    SW_EXPECT_LOG( "Registration.NullItem" );
    Subscription::Target<RegistrationTestItem, Subscription::Capacity::Single> target{ "Test.SingleTarget" };
    RegistrationTestItem                                                       first;
    RegistrationTestItem                                                       second;
    const Subscription                                                         firstSubscription  = RegistrationUtil::bindOrLogError( target, &first, "Test target item" );
    const Subscription                                                         secondSubscription = RegistrationUtil::bindOrLogError( target, &second, "Test target item" );
    const Subscription                                                         nullSubscription   = RegistrationUtil::bindOrLogError( target, nullptr, "Test target item" );
    const Subscription                                                         againSubscription  = RegistrationUtil::bindOrLogError( target, &first, "Test target item" );
    SW_EXPECT_TRUE( firstSubscription.isActive() );
    SW_EXPECT_FALSE( secondSubscription.isActive() );
    SW_EXPECT_FALSE( nullSubscription.isActive() );
    SW_EXPECT_FALSE( againSubscription.isActive() );
    SW_EXPECT_TRUE( target.get() == &first );
}

/** @brief [RegistrationListTest] 실행 중에 지은 줄도 `subscribeEntry` 로 올리고, 구독이 풀리면 빠진다. 잠금 목록 표도 같은 호출이다 */
SW_TEST_CASE( RegistrationListTest, SubscribeEntryRegistersUntilTheSubscriptionEnds )
{
    using Registry       = NamedEntryRegistry<SubscribedEntry>;
    using LockedRegistry = NamedEntryRegistry<SubscribedLockedEntry>;
    const SubscribedEntry       entry{ "runtime entry" };
    const SubscribedLockedEntry lockedEntry{ "runtime locked entry" };
    Subscription                subscription       = Registry::subscribeEntry( &entry );
    Subscription                lockedSubscription = LockedRegistry::subscribeEntry( &lockedEntry );
    SW_EXPECT_TRUE( Registry::find( "runtime entry" ) == &entry );
    SW_EXPECT_TRUE( LockedRegistry::find( "runtime locked entry" ) == &lockedEntry );
    SW_EXPECT_FALSE( Registry::subscribeEntry( &entry ).isActive() ); // 이미 올라 있다. 먼저 받은 구독이 쥔다
    subscription.reset();
    lockedSubscription.reset();
    SW_EXPECT_NULL( Registry::find( "runtime entry" ) );
    SW_EXPECT_NULL( LockedRegistry::find( "runtime locked entry" ) );
}

/** @brief [RegistrationListTest] 이름이 빈 줄은 `subscribeEntry` 가 공용 로그와 함께 거절해 빈 구독이다 */
SW_TEST_CASE( RegistrationListTest, SubscribeEntryRejectsAnEmptyName )
{
    SW_EXPECT_LOG( "Registration.EmptyName" );
    const SubscribedEntry nameless{};
    const Subscription    subscription = NamedEntryRegistry<SubscribedEntry>::subscribeEntry( &nameless );
    SW_EXPECT_FALSE( subscription.isActive() );
    SW_EXPECT_EQUAL( 0u, NamedEntryRegistry<SubscribedEntry>::getCount() );
}

/**
 * @brief [RegistrationListTest] 구독 꼴 정적 등록자는 만들 때(모듈 이미지 밖) 오르고 사라질 때 내린다. 모듈 이미지 안에서 만든 것은 붙일 때 오르고, 떼면 내리고, 다시 붙이면 다시 오른다
 */
SW_TEST_CASE( RegistrationListTest, StaticAutoRegisterSubscriptionHoldsTheRegistration )
{
    using Registry = NamedEntryRegistry<SubscribedEntry>;
    const NoSubsystemScope scope;
    const SubscribedEntry  immediate{ "immediate entry" };
    const SubscribedEntry  deferred{ "deferred entry" };

    RegistrationChain<ModuleObjectAutoRegister>&          chain = ModuleObjectAutoRegister::getChain();
    const test::ScopedChainHead<ModuleObjectAutoRegister> previousHead{ chain }; // 다른 이미지가 단 것은 끝에 되돌린다
    (void)chain.takeAll();
    {
        const StaticAutoRegister<const SubscribedEntry*> immediateAutoRegister{ &immediate, &Registry::subscribeEntry, source_location::current() };
        SW_EXPECT_TRUE( Registry::find( "immediate entry" ) == &immediate );
        SW_EXPECT_TRUE( StaticAutoRegisterSite::findSiteOf( &immediate ).has_value() );

        optional<StaticAutoRegister<const SubscribedEntry*>> deferredAutoRegister;
        {
            const ScopedModuleLibraryLoad imageLoadScope;
            deferredAutoRegister.emplace( &deferred, &Registry::subscribeEntry, source_location::current() );
        }
        SW_EXPECT_TRUE( chain.takeAll() == &*deferredAutoRegister );
        SW_EXPECT_NULL( Registry::find( "deferred entry" ) );
        deferredAutoRegister->attach( scope );
        SW_EXPECT_TRUE( Registry::find( "deferred entry" ) == &deferred );
        deferredAutoRegister->attach( scope ); // 다시 붙여도 하나로 남고 등록을 쥔다
        SW_EXPECT_TRUE( Registry::find( "deferred entry" ) == &deferred );
        deferredAutoRegister->detach( scope );
        SW_EXPECT_NULL( Registry::find( "deferred entry" ) );
        deferredAutoRegister->attach( scope );
        SW_EXPECT_TRUE( Registry::find( "deferred entry" ) == &deferred );
    }
    SW_EXPECT_NULL( Registry::find( "deferred entry" ) );
    SW_EXPECT_NULL( Registry::find( "immediate entry" ) );
}

SW_TEST_FILE_END()
