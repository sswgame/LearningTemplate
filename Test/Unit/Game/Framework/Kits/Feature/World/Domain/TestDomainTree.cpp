#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Domain/DomainTree.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDomainTree )

using namespace sw;

namespace
{
    struct DomainTreeFixture
    {
        static DomainDef makeDef( const utf8* pID, DomainMode mode, int32 priority = 0 )
        {
            DomainDef def;
            def._id       = hashed_string( pID );
            def._mode     = mode;
            def._radius   = 5.0f;
            def._priority = priority;
            return def;
        }

        static GameObjectHandle makeHandle( uint64 id ) { return GameObjectHandle::make( id, 0 ); }

        /** @brief 열고, 시전자를 들이고, `Open` 으로 바꿉니다(디렉터가 참가자를 들이는 차례). 실패하면 0 입니다. */
        static uint32 openAndEnter( DomainTree& tree, const DomainDef& def, GameObjectHandle caster )
        {
            const expected<uint32> opened = tree.open( def, caster, 2, 4 );
            if ( opened.has_value() == false )
                return 0;
            if ( tree.canClaim( *opened, caster ) )
                tree.claim( *opened, caster, float3{ 0.0f, 0.0f, 0.0f }, "" );
            tree.find( *opened )->_phase = DomainPhase::Open;
            return *opened;
        }
    };
} // namespace

SW_TEST_CASE( DomainTreeTest, DepthAndConcurrencyLimitsRefuseOpening )
{
    DomainTree             tree;
    const DomainDef        world  = DomainTreeFixture::makeDef( "world", DomainMode::NewWorld );
    const GameObjectHandle hero   = DomainTreeFixture::makeHandle( 1 );
    const GameObjectHandle other  = DomainTreeFixture::makeHandle( 2 );
    const uint32           first  = DomainTreeFixture::openAndEnter( tree, world, hero );
    const uint32           second = DomainTreeFixture::openAndEnter( tree, world, hero );
    SW_REQUIRE_TRUE( first != 0 && second != 0 );
    SW_EXPECT_EQUAL( first, tree.find( second )->_parentSerial );
    SW_EXPECT_EQUAL( 2, tree.computeDepth( second ) );

    const expected<uint32> tooDeep = tree.open( world, hero, 2, 4 );
    SW_EXPECT_TRUE( tooDeep.has_value() == false && tooDeep.error().type() == Error::Type::AccessDenied );
    const expected<uint32> tooMany = tree.open( world, other, 2, 2 );
    SW_EXPECT_TRUE( tooMany.has_value() == false && tooMany.error().type() == Error::Type::Conflict );
    const expected<uint32> pending = tree.open( world, other, 2, 4 );
    SW_REQUIRE_TRUE( pending.has_value() );
    const expected<uint32> twice = tree.open( world, other, 2, 4 ); // 아직 여는 중이다
    SW_EXPECT_TRUE( twice.has_value() == false && twice.error().type() == Error::Type::AlreadyExists );
}

SW_TEST_CASE( DomainTreeTest, HigherPriorityTakesAParticipant )
{
    DomainTree             tree;
    const GameObjectHandle low    = DomainTreeFixture::makeHandle( 1 );
    const GameObjectHandle high   = DomainTreeFixture::makeHandle( 2 );
    const GameObjectHandle victim = DomainTreeFixture::makeHandle( 3 );
    const uint32           weak   = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "weak", DomainMode::InPlace, 1 ), low );
    tree.claim( weak, victim, float3{ 0.0f, 0.0f, 0.0f }, "" );

    const uint32 lower = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "lower", DomainMode::InPlace, 0 ), high );
    SW_EXPECT_FALSE( tree.canClaim( lower, victim ) );
    tree.remove(lower );

    const uint32 strong = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "strong", DomainMode::InPlace, 2 ), high );
    SW_REQUIRE_TRUE( tree.canClaim( strong, victim ) );
    tree.claim( strong, victim, float3{ 0.0f, 0.0f, 0.0f }, "" );
    SW_EXPECT_EQUAL( strong, tree.findHolder( victim ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, tree.find( weak )->_listMember.size() );
}

SW_TEST_CASE( DomainTreeTest, ObjectsBelongToOneWorldAndChildrenCloseFirst )
{
    DomainTree             tree;
    const GameObjectHandle hero     = DomainTreeFixture::makeHandle( 1 );
    const GameObjectHandle observer = DomainTreeFixture::makeHandle( 2 );
    const uint32           world    = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "world", DomainMode::NewWorld ), hero );
    const uint32           field    = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "field", DomainMode::InPlace ), hero );
    SW_REQUIRE_TRUE( world != 0 && field != 0 );
    SW_EXPECT_EQUAL( field, tree.findHolder( hero ) );
    SW_EXPECT_EQUAL( world, tree.findWorld( hero ) ); // 제자리 영역은 부모의 세계에 있다
    SW_EXPECT_EQUAL( field, tree.findByCaster( hero ) );

    // 바탕 세계에서 연 영역은 새 세계 안의 대상을 끌어가지 못한다
    const uint32 base = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "base", DomainMode::InPlace, 9 ), observer );
    SW_EXPECT_FALSE( tree.canClaim( base, hero ) );

    vector<uint32> listSerial;
    tree.collectCloseOrder( world, listSerial );
    SW_REQUIRE_TRUE( listSerial.size() == 2 );
    SW_EXPECT_EQUAL( field, listSerial[0] );
    SW_EXPECT_EQUAL( world, listSerial[1] );

    tree.removeMember( world, hero );
    SW_EXPECT_EQUAL( 0u, tree.findHolder( hero ) );
}

SW_TEST_CASE( DomainTreeTest, CasterLeavingItsDomainIsDetected )
{
    DomainTree             tree;
    const GameObjectHandle hero  = DomainTreeFixture::makeHandle( 1 );
    const GameObjectHandle other = DomainTreeFixture::makeHandle( 2 );
    const uint32           outer= DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "outer", DomainMode::InPlace ), hero );
    const uint32           inner = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "inner", DomainMode::InPlace ), hero );
    SW_REQUIRE_TRUE( tree.isCasterInside( outer ) && tree.isCasterInside( inner ) );

    tree.removeMember( outer, hero ); // 부모 경계를 넘어 나갔다
    SW_EXPECT_FALSE( tree.isCasterInside( outer ) );
    SW_EXPECT_FALSE( tree.isCasterInside( inner ) );

    const uint32 weak   = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "weak", DomainMode::InPlace, 0 ), other );
    const uint32 strong = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "strong", DomainMode::InPlace, 1 ), hero );
    SW_REQUIRE_TRUE( tree.canClaim( strong, other ) );
    tree.claim( strong, other, float3{ 0.0f, 0.0f, 0.0f }, "" );
    SW_EXPECT_FALSE( tree.isCasterInside( weak ) ); // 시전자가 더 높은 우선순위에 끌려갔다
}

SW_TEST_CASE( DomainTreeTest, CatalogRejectsNewWorldWithoutScene )
{
    DomainCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText(
        R"(<DomainCatalog><Entry id="arena" name="Arena" mode="NewWorld" radius="6" duration="10" scene="dev/game/maps/world/domain_arena.scene.xml"/></DomainCatalog>)", "test" ) );
    const DomainDef* const pDef = catalog.findEntry( hashed_string( "arena" ) );
    SW_REQUIRE_TRUE( pDef != nullptr );
    SW_EXPECT_TRUE( pDef->_duration == Duration::fromSeconds( 10 ) );

    DomainCatalog broken;
    SW_EXPECT_LOG( "DomainCatalog.EntryInvalid" );
    SW_EXPECT_FALSE( broken.loadFromDetachedText( R"(<DomainCatalog><Entry id="arena" name="Arena" mode="NewWorld" radius="6"/></DomainCatalog>)", "test" ) );
}

SW_TEST_CASE( DomainTreeTest, CatalogReadsPreloadOnlyForNewWorlds )
{
    DomainCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText(
        R"(<DomainCatalog><Entry id="arena" name="Arena" mode="NewWorld" radius="6" preload="true" scene="dev/game/maps/world/domain_arena.scene.xml"/><Entry id="field" name="Field" mode="InPlace" radius="4"/></DomainCatalog>)",
        "test" ) );
    SW_EXPECT_TRUE( catalog.findEntry( hashed_string( "arena" ) )->_bPreload );
    SW_EXPECT_FALSE( catalog.findEntry( hashed_string( "field" ) )->_bPreload );

    DomainCatalog broken;
    SW_EXPECT_LOG( "DomainCatalog.EntryInvalid" );
    SW_EXPECT_FALSE( broken.loadFromDetachedText( R"(<DomainCatalog><Entry id="field" name="Field" mode="InPlace" radius="4" preload="true"/></DomainCatalog>)", "test" ) );
}

SW_TEST_CASE( DomainTreeTest, MembersOfADeeperWorldAreCollectedOnce )
{
    DomainTree             tree;
    const GameObjectHandle hero  = DomainTreeFixture::makeHandle( 3 );
    const GameObjectHandle rival = DomainTreeFixture::makeHandle( 1 );
    const GameObjectHandle guest = DomainTreeFixture::makeHandle( 2 );
    const uint32           outer = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "outer", DomainMode::NewWorld ), hero );
    tree.claim( outer, rival, float3{ 0.0f, 0.0f, 0.0f }, "" );
    tree.claim( outer, guest, float3{ 0.0f, 0.0f, 0.0f }, "" );

    vector<GameObjectHandle> listNested;
    tree.collectNestedWorldMembers( outer, listNested );
    SW_EXPECT_TRUE( listNested.empty() );

    // 제자리 영역은 부모의 세계에 있어 부모의 경계를 그대로 본다
    const uint32 field = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "field", DomainMode::InPlace ), rival );
    tree.collectNestedWorldMembers( outer, listNested );
    SW_REQUIRE_TRUE( field != 0 );
    SW_EXPECT_TRUE( listNested.empty() );
    tree.remove(field );

    const uint32 inner = DomainTreeFixture::openAndEnter( tree, DomainTreeFixture::makeDef( "inner", DomainMode::NewWorld ), hero );
    tree.claim( inner, rival, float3{ 0.0f, 0.0f, 0.0f }, "Domain_1" );
    tree.collectNestedWorldMembers( outer, listNested );
    SW_REQUIRE_TRUE( inner != 0 && listNested.size() == 2 );
    SW_EXPECT_TRUE( listNested[0] == rival && listNested[1] == hero ); // 번호 순서로 정렬한다
    tree.collectNestedWorldMembers( inner, listNested );
    SW_EXPECT_TRUE( listNested.empty() );
}

SW_TEST_FILE_END()
