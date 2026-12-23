#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Law/CustodyState.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestLawCustody )

// LawCustodyTest — 지역별 법(눈감는 죄 · 탈옥죄), 바로 신고, 항복 · 형기 · 보석 · 탈옥, 압수. 씬 없이 돈다.

using namespace sw;

namespace
{
    constexpr const utf8* kLawXML = R"(<LawCatalog currency="Dollar">
  <Crime id="theft" bounty="60" wanted="1"/>
  <Crime id="jailbreak" bounty="30" wanted="1"/>
  <Crime id="poaching" bounty="10" wanted="1"/>
  <Region id="keep" bountyPerJailDay="25" maxJailDays="7" bailScale="1.5" escapeCrime="jailbreak"/>
  <Region id="wild" ignores="poaching"/>
</LawCatalog>)";

    constexpr const utf8* kBagXML = R"(<ItemCatalog><Item id="lockpick"/></ItemCatalog>)";

    constexpr uint64 kPrisonerID = 7;
} // namespace

SW_TEST_CASE( LawCustodyTest, RegionLawAndDirectReport )
{
    LawCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kLawXML, "LawCustodyTest" ) );
    LawState law{ catalog };
    SW_EXPECT_EQUAL( 0u, law.reportCrime( hashed_string{ "poaching" }, hashed_string{ "wild" } ) ); // 그 지역에서는 죄가 아니다
    SW_EXPECT_TRUE( law.reportCrime( hashed_string{ "poaching" }, hashed_string{ "keep" } ) != 0 );
    SW_EXPECT_EQUAL( 10, law.getBounty( hashed_string{ "keep" } ) );
    law.clearRecord( hashed_string{ "keep" } );
    SW_EXPECT_EQUAL( 0, law.getBounty( hashed_string{ "keep" } ) );
    SW_EXPECT_EQUAL( 0, law.getWantedLevel( hashed_string{ "keep" } ) );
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
    SW_EXPECT_TRUE( custody.findStage( kPrisonerID ) == CustodyStage::Free );
    SW_EXPECT_EQUAL( 30, law.getBounty( region ) );

    SW_EXPECT_EQUAL( 2, custody.arrest( kPrisonerID, region, law ) );
    SW_REQUIRE_TRUE( custody.imprison( kPrisonerID ) );
    SW_EXPECT_EQUAL( 75, custody.computeBail( kPrisonerID ) ); // 2 일 × 25 × 1.5
    SW_EXPECT_TRUE( custody.payBail( kPrisonerID, wallet ) == CustodyBailResult::NotEnoughMoney );
    wallet.setBalance( catalog.getCurrency(), 100 );
    SW_EXPECT_TRUE( custody.payBail( kPrisonerID, wallet ) == CustodyBailResult::Ok );
    SW_EXPECT_EQUAL( 25, static_cast<int32>( wallet.getBalance( catalog.getCurrency() ) ) );
    SW_EXPECT_TRUE( custody.findStage( kPrisonerID ) == CustodyStage::Free );
}

SW_TEST_CASE( LawCustodyTest, IndefiniteCaptivity )
{
    LawCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kLawXML, "LawCustodyTest" ) );
    CustodyState custody{ catalog };
    Wallet       wallet;
    wallet.setBalance( catalog.getCurrency(), 1000 );
    SW_REQUIRE_TRUE( custody.capture( kPrisonerID, hashed_string{ "keep" } ) ); // 동료 · 몬스터처럼 형기 없이 가둔다
    SW_REQUIRE_TRUE( custody.imprison( kPrisonerID ) );
    custody.serveDays( kPrisonerID, 100 );
    SW_EXPECT_TRUE( custody.findStage( kPrisonerID ) == CustodyStage::Jailed );
    SW_EXPECT_TRUE( custody.payBail( kPrisonerID, wallet ) == CustodyBailResult::NoBail );
    SW_EXPECT_TRUE( custody.release( kPrisonerID ) );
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
