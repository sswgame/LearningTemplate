// StaticRegistrationTest — 겹친 정적 등록은 두 자리(파일 · 줄)를 찍고 시작 단계가 로드 오류로 멈추게 센다. 실행 중 손으로 부른 등록의 겹침은 세지 않는다.
// 모듈 이미지를 올리는 동안 만든 등록자는 모듈 등록이 붙이고 뗀다.
#include "pch.h"

#include "Core/Process/Process.h"
#include "Core/Registry/ModuleObjectAutoRegister.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Registry/ScopedChainHead.h"

SW_TEST_FILE_BEGIN( TestStaticRegistrationSite )

using namespace sw;

namespace
{
    /** @brief 이름만 든 등록 대상입니다. */
    struct DuplicateTestItem
    {
        const utf8* _pName;
        uint32      _siteLine{ 0 }; ///< 이 대상을 올리는 등록자가 넘긴 자리의 줄(중첩 테스트만 채운다)
    };

    /** @brief 이 테스트만의 정적 등록 표입니다(이름 필수). */
    struct DuplicateTestRegistry
    {
        static Subscription subscribe( const DuplicateTestItem* pItem ) { return getList().subscribe( pItem, "Duplicate probe", pItem->_pName ); }

        static SW_DEFINE_REGISTRATION_LIST( getList, const DuplicateTestItem, "DuplicateTestRegistry", RegistrationOrder::Insertion )
    };

    SW_DEFINE_STATIC_AUTO_REGISTER( DuplicateTestAutoRegister, const DuplicateTestItem*, &DuplicateTestRegistry::subscribe );

    /** @brief 올리는 동안 다른 정적 등록자를 세웠다 내리고, 그 뒤에도 "올리는 중" 자리가 바깥 등록자(@p pItem 의 `_siteLine`)인지 봅니다. */
    Subscription subscribeWithNestedAutoRegister( const DuplicateTestItem* pItem )
    {
        {
            const DuplicateTestItem                            inner{ "nestedInner" };
            const StaticAutoRegister<const DuplicateTestItem*> innerAutoRegister{ &inner, &DuplicateTestRegistry::subscribe, source_location::current() };
        }
        const optional<source_location> site = StaticAutoRegisterSite::findActiveRegistrationSite();
        SW_EXPECT_TRUE( site.has_value() );
        if ( site.has_value() )
            SW_EXPECT_EQUAL( pItem->_siteLine, site->line() );
        return DuplicateTestRegistry::subscribe( pItem );
    }
} // namespace

/** @brief [StaticRegistrationTest] 등록 함수 안에서 다른 정적 등록자가 오르내려도 바깥 등록의 "올리는 중" 자리가 남고, 바깥이 끝나면 비운다 */
SW_TEST_CASE( StaticRegistrationTest, NestedRegistrationKeepsTheOuterSite )
{
    const source_location   outerSite = source_location::current();
    const DuplicateTestItem outer{ "nestedOuter", outerSite.line() };
    {
        const StaticAutoRegister<const DuplicateTestItem*> outerAutoRegister{ &outer, &subscribeWithNestedAutoRegister, outerSite };
        SW_EXPECT_TRUE( DuplicateTestRegistry::getList().findByName( "nestedOuter" ) == &outer );
    }
    SW_EXPECT_FALSE( StaticAutoRegisterSite::findActiveRegistrationSite().has_value() );
}

/**
 * @brief 자식 역할: 같은 이름의 정적 등록자 둘을 세우고, 거절된 정적 등록 줄(시작 단계가 로드 오류로 읽는 값)을 표식과 함께 찍는다.
 * @details 정적 등록 거절 수는 프로세스 전역이라 자식에서 센다 — 이 실행의 다른 케이스 · 시나리오가 그 수를 보지 않게.
 */
SW_TEST_CHILD_ROLE( StaticRegistrationTest, DuplicateAutoRegisterChild )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    SW_EXPECT_TRUE( RegistrationListBase::collectRejectedStaticRegistrations().empty() ); // 이 실행 파일의 기동에는 겹친 정적 등록이 없다(있으면 `App --test` 가 시작하지 않았다)
    const DuplicateTestItem                            first{ "probe" };
    const DuplicateTestItem                            second{ "probe" };
    const source_location                              firstSite  = source_location::current();
    const source_location                              secondSite = source_location::current();
    const StaticAutoRegister<const DuplicateTestItem*> firstAutoRegister{ &first, &DuplicateTestRegistry::subscribe, firstSite };
    const StaticAutoRegister<const DuplicateTestItem*> secondAutoRegister{ &second, &DuplicateTestRegistry::subscribe, secondSite };
    const vector<string>                               listRejected = RegistrationListBase::collectRejectedStaticRegistrations();
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listRejected.size() ) );
    SW_EXPECT_TRUE( DuplicateTestRegistry::getList().findByName( "probe" ) == &first ); // 먼저 것을 둔다
    for ( const source_location& site : { firstSite, secondSite } )
    {
        StringBuilder<constant::buffer::kMax256> siteText;
        siteText.appendFormat( "%#(%#)", site.file_name(), site.line() );
        SW_EXPECT_TRUE_MSG( StringUtil::contains( listRejected.front(), siteText.view() ), listRejected.front() );
    }
    StringBuilder<constant::buffer::kMax512> output;
    output.appendFormat( "SW_REJECTED:%#\n", listRejected.front() );
    SW_EXPECT_TRUE( Process::writeStandardOutput( output.view() ) );
}

/**
 * @brief [StaticRegistrationTest] 겹친 정적 등록은 두 자리를 함께 찍은 줄로 남는다 — 시작 단계(`TestRunner::run` · 시나리오 단계)가 이 줄이 있으면 로드 오류로 멈춘다
 * @details 예전에는 오류 로그 한 줄만 남고 뒤의 등록이 조용히 빠졌다 — 두 갈래가 같은 감시 값을 더한 것이 전체 검증 중간에야 드러났다.
 */
SW_TEST_CASE( StaticRegistrationTest, DuplicateStaticRegistrationIsALoadErrorWithBothSites, ._pTags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    const test::ChildRunResult child = test::ChildRunResult::runChildRole( "StaticRegistrationTest.DuplicateAutoRegisterChild", {}, Duration::fromSeconds( 120 ) );
    SW_REQUIRE_TRUE_MSG( child._exitCode.has_value(), child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( *child._exitCode == 0, child.getOutputTail() ); // 두 자리가 줄에 있는지는 자리를 아는 자식이 본다
    SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, "SW_REJECTED:" ), child.getOutputTail() );
}

/**
 * @brief [StaticRegistrationTest] 모듈 이미지를 올리는 구간(`ScopedModuleLibraryLoad`)에서 만든 정적 등록자는 사슬에 달려 붙일 때 오르고, 떼면 내리고, 다시 붙이면 다시 오른다. 구간 밖은 만들 때 오른다
 * @details 핫 리로드는 옛 이미지를 뗀 뒤 새 이미지를 붙여 같은 이름이 겹치지 않는다. 사슬을 걷어 붙이는 쪽은 엔진 모듈 등록이다(`engine::ModuleRegistrationUtil::registerModuleTypes`).
 */
SW_TEST_CASE( StaticRegistrationTest, AutoRegisterBuiltWhileAModuleImageLoadsWaitsForTheAttach )
{
    struct NoSubsystems final : ISubsystemLocator
    {
        void*                    findInScope( uint64 /*typeHash*/ ) const override { return nullptr; }
        const ISubsystemLocator* getParentScope() const override { return nullptr; }
    };
    const NoSubsystems scope;

    RegistrationChain<ModuleObjectAutoRegister>&          chain = ModuleObjectAutoRegister::getChain();
    const test::ScopedChainHead<ModuleObjectAutoRegister> previousHead{ chain }; // 다른 이미지가 단 것은 끝에 되돌린다
    (void)chain.takeAll();
    const DuplicateTestItem immediate{ "immediate" };
    const DuplicateTestItem deferred{ "deferred" };
    {
        const StaticAutoRegister<const DuplicateTestItem*> immediateAutoRegister{ &immediate, &DuplicateTestRegistry::subscribe, source_location::current() };
        SW_EXPECT_TRUE( DuplicateTestRegistry::getList().findByName( "immediate" ) == &immediate );
        SW_EXPECT_TRUE( chain.getHead() == nullptr );

        optional<StaticAutoRegister<const DuplicateTestItem*>> deferredAutoRegister;
        {
            const ScopedModuleLibraryLoad imageLoadScope;
            deferredAutoRegister.emplace( &deferred, &DuplicateTestRegistry::subscribe, source_location::current() );
        }
        SW_EXPECT_FALSE( ScopedModuleLibraryLoad::isActive() );
        ModuleObjectAutoRegister* const pTaken = chain.takeAll();
        SW_EXPECT_TRUE( pTaken == &*deferredAutoRegister );
        SW_EXPECT_TRUE( deferredAutoRegister->getAttachStage() == ModuleObjectAutoRegister::AttachStage::BeforeTypes );
        SW_EXPECT_NULL( DuplicateTestRegistry::getList().findByName( "deferred" ) );

        deferredAutoRegister->attach( scope );
        SW_EXPECT_TRUE( DuplicateTestRegistry::getList().findByName( "deferred" ) == &deferred );
        deferredAutoRegister->detach( scope );
        SW_EXPECT_NULL( DuplicateTestRegistry::getList().findByName( "deferred" ) );
        deferredAutoRegister->attach( scope ); // 같은 이미지로 다시 올린다(`ModuleLibrary::registerTypes`)
        SW_EXPECT_TRUE( DuplicateTestRegistry::getList().findByName( "deferred" ) == &deferred );
    }
    // 소멸이 붙어 있던 것을 내린다.
    SW_EXPECT_NULL( DuplicateTestRegistry::getList().findByName( "deferred" ) );
    SW_EXPECT_NULL( DuplicateTestRegistry::getList().findByName( "immediate" ) );
}

/** @brief [StaticRegistrationTest] `SW_DEFINE_STATIC_AUTO_REGISTER` 형식은 자리를 넘기지 않아도 등록자를 만든 줄을 제 자리로 든다 — 손으로 둔 정적 등록자의 겹침도 두 자리가 찍힌다 */
SW_TEST_CASE( StaticRegistrationTest, DefinedAutoRegisterRecordsTheLineThatBuiltIt )
{
    const DuplicateTestItem         testItem{ "sited" };
    const uint32                    builtLine = source_location::current().line() + 1;
    const DuplicateTestAutoRegister autoRegister{ &testItem };
    const optional<source_location> site = StaticAutoRegisterSite::findSiteOf( &testItem );
    SW_REQUIRE_TRUE( site.has_value() );
    SW_EXPECT_TRUE( StringUtil::contains( site->file_name(), "TestStaticRegistrationSite" ) );
    SW_EXPECT_EQUAL( builtLine, site->line() );
}

/** @brief [StaticRegistrationTest] 실행 중 손으로 부른 등록이 겹치면(테스트가 일부러 겹치는 것) 오류 로그는 남지만 정적 등록 거절로 세지 않는다 — 시작 검사를 흔들지 않는다 */
SW_TEST_CASE( StaticRegistrationTest, RuntimeDuplicateIsNotCountedAsStatic )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    const size_t            before = RegistrationListBase::collectRejectedStaticRegistrations().size();
    const DuplicateTestItem first{ "runtime" };
    const DuplicateTestItem second{ "runtime" };
    const Subscription      firstBinding = DuplicateTestRegistry::subscribe( &first );
    SW_EXPECT_TRUE( firstBinding.isActive() );
    SW_EXPECT_FALSE( DuplicateTestRegistry::subscribe( &second ).isActive() );
    SW_EXPECT_EQUAL( before, RegistrationListBase::collectRejectedStaticRegistrations().size() );
}

SW_TEST_FILE_END()
