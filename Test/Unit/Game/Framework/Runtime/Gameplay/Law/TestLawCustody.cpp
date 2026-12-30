#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/ObjectIDRemap.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Law/CustodyState.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLawCustody )

// LawCustodyTest — 지역별 법(눈감는 죄 · 탈옥죄), 바로 신고, 항복 · 형기 · 보석 · 탈옥, 압수. 씬 없이 돈다.

using namespace sw;

namespace
{
    /** @struct CustodyStateTestAccess @brief `CustodyState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CustodyStateTestAccess
    {
        static constexpr const utf8* kComputeBail = "computeBail";

        static int32 computeBail( const CustodyState& self, uint64 prisonerID ) { return test::ReflectedMethod<int32( uint64 )>::call( self, kComputeBail, prisonerID ); }
    };

    constexpr const utf8* kLawXML = R"(<LawCatalog currency="Dollar">
  <Crime id="theft" bounty="60" wanted="1"/>
  <Crime id="jailbreak" bounty="30" wanted="1"/>
  <Crime id="poaching" bounty="10" wanted="1"/>
  <Region id="keep" bountyPerJailDay="25" maxJailDays="7" bailScale="1.5" escapeCrime="jailbreak"/>
  <Region id="wild" ignores="poaching"/>
</LawCatalog>)";

    constexpr const utf8* kBagXML = R"(<ItemCatalog><Item id="lockpick"/></ItemCatalog>)";

    constexpr uint64 kPrisonerID = 7;

    struct AlwaysSight : ILawWitnessSight
    {
        bool canWitnessSee( const LawWitness& /*witness*/, const float3& /*crimePosition*/ ) const override { return true; }
    };
} // namespace

SW_TEST_CASE( LawCustodyTest, RegionLawAndDirectReport )
{
    LawCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kLawXML, "LawCustodyTest" ) );
    LawState law{ catalog };
    SW_EXPECT_EQUAL( 0u, law.reportCrime( hashed_string{ "poaching" }, hashed_string{ "wild" } ) ); // 그 지역에서는 죄가 아니다
    SW_EXPECT_TRUE( law.reportCrime( hashed_string{ "poaching" }, hashed_string{ "keep" } ) != 0 );
    SW_EXPECT_EQUAL( 10, law.getBounty( hashed_string{ "keep" } ) );
    SW_EXPECT_EQUAL( 0, law.getBounty( hashed_string{ "wild" } ) ); // 관할(진영 · 지역)마다 따로 쌓인다
    SW_EXPECT_EQUAL( 0, law.getWantedLevel( hashed_string{ "wild" } ) );
    law.clearRecord( hashed_string{ "keep" } );
    SW_EXPECT_EQUAL( 0, law.getBounty( hashed_string{ "keep" } ) );
    SW_EXPECT_EQUAL( 0, law.getWantedLevel( hashed_string{ "keep" } ) );
}

/** @brief [LawCustodyTest] 같은 수배 단계의 `<Pursuit>` 를 두 번 적으면 읽기가 실패한다(서부 카탈로그도 같은 읽기를 지난다) */
SW_TEST_CASE( LawCustodyTest, RepeatedPursuitLevelIsRejected )
{
    SW_EXPECT_LOG( "LawCatalog.DuplicatePursuit" );
    LawCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<LawCatalog currency="Dollar"><Pursuit level="1" lawmen="1"/><Pursuit level="1" lawmen="3"/></LawCatalog>)", "LawCustodyTest" ) );
}

SW_TEST_CASE( LawCustodyTest, SurrenderServeEscapeAndBail )
{
    LawCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kLawXML, "LawCustodyTest" ) );
    const hashed_string region{ "keep" };
    LawState            law{ catalog };
    CustodyState        custody{ catalog };
    Wallet              wallet;
    SW_EXPECT_EQUAL( 0, custody.arrest( kPrisonerID, region, law ) ); // 현상금이 없다

    SW_REQUIRE_TRUE( law.reportCrime( hashed_string{ "theft" }, region ) != 0 );
    SW_EXPECT_EQUAL( 3, custody.arrest( kPrisonerID, region, law ) ); // ceil(60 / 25)
    SW_EXPECT_EQUAL( 0, law.getBounty( region ) );
    SW_REQUIRE_TRUE( custody.imprison( kPrisonerID ) );
    SW_EXPECT_EQUAL( 2, custody.serveDays( kPrisonerID, 1 ) );

    SW_REQUIRE_TRUE( custody.escape( kPrisonerID, law ) );
    SW_EXPECT_TRUE( custody.findStage( kPrisonerID ) == CustodyPhase::Free );
    SW_EXPECT_EQUAL( 30, law.getBounty( region ) );

    SW_EXPECT_EQUAL( 2, custody.arrest( kPrisonerID, region, law ) );
    SW_REQUIRE_TRUE( custody.imprison( kPrisonerID ) );
    SW_EXPECT_EQUAL( 75, CustodyStateTestAccess::computeBail( custody, kPrisonerID ) ); // 2 일 × 25 × 1.5
    SW_EXPECT_TRUE( custody.payBail( kPrisonerID, wallet ) == CustodyBailResult::NotEnoughMoney );
    wallet.setBalance( catalog.getCurrency(), 100 );
    SW_EXPECT_TRUE( custody.payBail( kPrisonerID, wallet ) == CustodyBailResult::Ok );
    SW_EXPECT_EQUAL( 25, static_cast<int32>( wallet.getBalance( catalog.getCurrency() ) ) );
    SW_EXPECT_TRUE( custody.findStage( kPrisonerID ) == CustodyPhase::Free );
}

SW_TEST_CASE( LawCustodyTest, OnlySentLawmenWatch )
{
    LawCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<LawCatalog currency="Dollar">
  <Crime id="theft" bounty="60" wanted="1"/>
  <Region id="keep"/>
  <Pursuit name="guards" level="1" lawmen="1"/>
</LawCatalog>)",
                                                   "LawCustodyTest" ) );
    const hashed_string region{ "keep" };
    LawState            law{ catalog };
    SW_REQUIRE_TRUE( law.reportCrime( hashed_string{ "theft" }, region ) != 0 );
    vector<LawWitness> listWitness( 2 );
    listWitness[1]._bLawman = SW_TRUE;
    law.updateSeenByLaw( region, float3{}, listWitness, AlwaysSight{} );
    SW_EXPECT_TRUE( law.isSeenByLaw( region ) );
    listWitness[1]._bLawman = SW_FALSE;
    law.updateSeenByLaw( region, float3{}, listWitness, AlwaysSight{} );
    SW_EXPECT_FALSE( law.isSeenByLaw( region ) ); // 시민은 쫓지 않는다

    // 번호가 앞선 순찰이 멀리 있어도, 가까이 온 보안관이 보면 법이 본 것이다
    const LawPerceptionSight sight{ AIPerceptionSettings{}, nullptr };
    listWitness[0]._id       = 1;
    listWitness[0]._bLawman  = SW_TRUE;
    listWitness[0]._position = float3{ 100.0f, 0.0f, 0.0f };
    listWitness[1]._id       = 2;
    listWitness[1]._bLawman  = SW_TRUE;
    listWitness[1]._position = float3{ 0.0f, 0.0f, -5.0f };
    law.updateSeenByLaw( region, float3{}, listWitness, sight );
    SW_EXPECT_TRUE( law.isSeenByLaw( region ) );
    listWitness[1]._forward = float3{ 0.0f, 0.0f, -1.0f };
    law.updateSeenByLaw( region, float3{}, listWitness, sight );
    SW_EXPECT_FALSE( law.isSeenByLaw( region ) );
}

SW_TEST_CASE( LawCustodyTest, IndefiniteCaptivity )
{
    LawCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kLawXML, "LawCustodyTest" ) );
    CustodyState custody{ catalog };
    Wallet       wallet;
    wallet.setBalance( catalog.getCurrency(), 1000 );
    SW_REQUIRE_TRUE( custody.capture( kPrisonerID, hashed_string{ "keep" } ) ); // 동료 · 몬스터처럼 형기 없이 가둔다
    SW_EXPECT_TRUE( custody.findStage( kPrisonerID ) == CustodyPhase::Jailed );
    custody.serveDays( kPrisonerID, 100 );
    SW_EXPECT_TRUE( custody.findStage( kPrisonerID ) == CustodyPhase::Jailed );
    SW_EXPECT_TRUE( custody.payBail( kPrisonerID, wallet ) == CustodyBailResult::NoBail );
    SW_EXPECT_TRUE( custody.release( kPrisonerID ) );
}

/** @brief [LawCustodyTest] 갇힌 쪽과 신고 대기 목격자의 id 는 읽을 때 표의 새 id 가 되고, 짝 없는 죄수 기록은 지워져 다음 저장본이 읽힌다 */
SW_TEST_CASE( LawCustodyTest, StateRemapsObjectIDs )
{
    LawCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kLawXML, "LawCustodyTest" ) );
    const hashed_string region{ "keep" };
    CustodyState        custody{ catalog };
    SW_REQUIRE_TRUE( custody.capture( 7, region ) );
    SW_REQUIRE_TRUE( custody.capture( 8, region ) );
    SW_REQUIRE_TRUE( custody.capture( 9, region ) );
    LawState   law{ catalog };
    LawWitness witness;
    witness._id = 71;
    SW_REQUIRE_TRUE( law.commitCrime( hashed_string{ "theft" }, region, float3{}, { witness }, AlwaysSight{}, false ) != 0 );

    vector<uint64> listRecorded;
    Archive        written;
    written.setObjectIDRecord( &listRecorded );
    custody.writeState( written );
    law.writeState( written );
    SW_EXPECT_TRUE( listRecorded == ( vector<uint64>{ 7, 8, 9, 71 } ) );

    ObjectIDRemap remap;
    remap._mapObjectID.insert_or_assign( uint64{ 7 }, uint64{ 107 } );
    remap._mapObjectID.insert_or_assign( uint64{ 71 }, uint64{ 171 } );
    Archive reading( written.getData(), written.getSize() );
    reading.setObjectIDRemap( &remap );
    CustodyState loadedCustody{ catalog };
    LawState     loadedLaw{ catalog };
    SW_REQUIRE_TRUE( loadedCustody.readState( reading ) );
    SW_REQUIRE_TRUE( loadedLaw.readState( reading ) );
    SW_EXPECT_TRUE( loadedCustody.findStage( 107 ) == CustodyPhase::Jailed );

    vector<uint64> listAfter;
    Archive        again;
    again.setObjectIDRecord( &listAfter );
    loadedCustody.writeState( again );
    loadedLaw.writeState( again );
    SW_EXPECT_TRUE( listAfter == ( vector<uint64>{ 107, 171 } ) );
    Archive      rereading( again.getData(), again.getSize() );
    CustodyState reloaded{ catalog };
    SW_EXPECT_TRUE( reloaded.readState( rereading ) );
}

SW_TEST_CASE( LawCustodyTest, BelongingsMoveAndReturn )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kBagXML, "LawCustodyTestItems" ) );
    Inventory bag{ items, 2 };
    Inventory locker{ items, 2 };
    SW_REQUIRE_EQUAL( 1, bag.addItem( hashed_string{ "lockpick" }, 1 ) );
    CustodyState::transferBelongings( bag, locker );
    SW_EXPECT_EQUAL( 0, bag.getSlot( 0 )._count );
    SW_EXPECT_EQUAL( 1, locker.getSlot( 0 )._count );
    CustodyState::transferBelongings( locker, bag );
    SW_EXPECT_EQUAL( 1, bag.getSlot( 0 )._count );
}

SW_TEST_FILE_END()
