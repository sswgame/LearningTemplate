#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/World/Estate/Component/EstateGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Estate/EstateCatalog.h"
#include "Game/Framework/Kits/Feature/World/Estate/EstateState.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestEstateState )

using namespace sw;

namespace
{
    constexpr const utf8* kEstateXML = R"(<EstateCatalog contribution="3" transportSpeed="5" trader="pierre" affinityBonus="0" tradeXP="1">
        <Node id="village" town="village" x="0" y="0"/>
        <Node id="harbor" town="harbor" x="10" y="0"/>
        <Node id="herb_field" town="village" cost="1" x="0" y="2" product="wild_herb" amount="2" jobHours="4" knowledge="herbs"/>
        <Node id="copper_mine" town="village" cost="2" x="0" y="4" product="copper_ore" jobHours="6" knowledge="ores"/>
        <Node id="pier" town="harbor" cost="1" x="10" y="2" product="sardine" jobHours="4" knowledge="tides"/>
        <Link from="village" to="herb_field"/>
        <Link from="herb_field" to="copper_mine"/>
        <Link from="harbor" to="pier"/>
        <Worker id="milo" hire="100" speed="1" stamina="3"/>
        <Good item="wild_herb" origin="village" price="10" perKm="0.1" drop="0.1" recovery="0"/>
        <Topic id="herbs" group="nature" interest="1" affinity="1"/>
        <Topic id="ores" group="craft" interest="1" affinity="1"/>
        <Topic id="tides" group="nature" interest="1" affinity="1"/>
        <Person id="pierre" turns="1" need="1" energy="1" combo="0" knowledge="herbs"/>
    </EstateCatalog>)";

    const hashed_string kVillage( "village" );
    const hashed_string kHarbor( "harbor" );
    const hashed_string kHerbField( "herb_field" );
    const hashed_string kMine( "copper_mine" );
    const hashed_string kHarborNode( "pier" );
    const hashed_string kWorker( "milo" );
    const hashed_string kHerb( "wild_herb" );
} // namespace

/** @brief [EstateStateTest] 거점은 이어진 길로만 기여도 안에서 잇는다. 다른 거점이 지나는 거점은 끊지 못하고, 끊으면 기여도를 돌려받는다 */
SW_TEST_CASE( EstateStateTest, NodesFollowLinksAndContribution )
{
    EstateCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEstateXML, "estate" ) );
    EstateState state;

    SW_EXPECT_TRUE( state.connect( catalog, kMine ) == EstateResult::NotLinked );
    SW_REQUIRE_TRUE( state.connect( catalog, kHerbField ) == EstateResult::Ok );
    SW_REQUIRE_TRUE( state.connect( catalog, kMine ) == EstateResult::Ok );
    SW_EXPECT_TRUE( state.connect( catalog, kHarborNode ) == EstateResult::NoContribution );
    SW_EXPECT_TRUE( state.disconnect( catalog, kHerbField ) == EstateResult::InUse );
    SW_EXPECT_TRUE( state.disconnect( catalog, kMine ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( 1, state.computeUsedContribution( catalog ) );
}

/** @brief [EstateStateTest] 일꾼 산출은 마을 창고에 쌓이고, 운송은 거리만큼 걸리며, 먼 마을에서 비싸게 팔리고 팔수록 시세가 떨어진다 */
SW_TEST_CASE( EstateStateTest, WorkerShipmentAndDistanceTrade )
{
    EstateCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEstateXML, "estate" ) );
    EstateState state;
    Wallet      wallet;
    SW_REQUIRE_TRUE( state.connect( catalog, kHerbField ) == EstateResult::Ok );
    SW_EXPECT_TRUE( state.hire( catalog, kWorker, kHerbField, wallet ) == EstateResult::NoMoney );
    SW_REQUIRE_TRUE( wallet.add( Wallet::getDefaultCurrency(), 100 ) );
    SW_REQUIRE_TRUE( state.hire( catalog, kWorker, kHerbField, wallet ) == EstateResult::Ok );

    state.advanceHours( catalog, 4 );
    SW_EXPECT_EQUAL( 2, state.getStock( kVillage, kHerb ) );
    SW_REQUIRE_TRUE( state.ship( catalog, kVillage, kHarbor, kHerb, 2 ) == EstateResult::Ok );
    state.advanceHours( catalog, 1 );
    SW_EXPECT_EQUAL( 0, state.getStock( kHarbor, kHerb ) );
    state.advanceHours( catalog, 1 );
    SW_EXPECT_EQUAL( 2, state.getStock( kHarbor, kHerb ) );

    SW_EXPECT_EQUAL( 20, state.computePrice( catalog, kHarbor, kHerb ) );
    SW_REQUIRE_TRUE( state.sell( catalog, kHarbor, kHerb, 2, wallet, nullptr ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( int64( 38 ), wallet.getBalance( Wallet::getDefaultCurrency() ) );
}

/** @brief [EstateStateTest] 이은 거점 · 일꾼 · 창고 · 가는 짐 · 친밀도는 디렉터 상태 바이트를 거쳐 다른 오브젝트에 그대로 옮는다 */
SW_TEST_CASE( EstateStateTest, StateRoundTrip )
{
    EstateCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEstateXML, "estate" ) );
    GameObjectManager              manager;
    GameObject* const              pSource = manager.createGameObject( hashed_string( "Source" ) );
    GameObject* const              pTarget = manager.createGameObject( hashed_string( "Target" ) );
    EstateGameModeComponent* const pFrom   = pSource->addComponent<EstateGameModeComponent>();
    EstateGameModeComponent* const pTo     = pTarget->addComponent<EstateGameModeComponent>();
    SW_REQUIRE_TRUE( pFrom != nullptr && pTo != nullptr );

    EstateState& state = test::ReflectedFieldRead::edit<EstateState>( *pFrom, "_state" );
    Wallet       wallet;
    SW_REQUIRE_TRUE( wallet.add( Wallet::getDefaultCurrency(), 100 ) );
    SW_REQUIRE_TRUE( state.connect( catalog, kHerbField ) == EstateResult::Ok );
    SW_REQUIRE_TRUE( state.hire( catalog, kWorker, kHerbField, wallet ) == EstateResult::Ok );
    state.advanceHours( catalog, 4 );
    SW_REQUIRE_TRUE( state.ship( catalog, kVillage, kHarbor, kHerb, 1 ) == EstateResult::Ok );
    state._listBond.push_back( EstateBond{ hashed_string( "pierre" ), 7 } );

    // 판을 열지 않은 디렉터는 코덱이 받은 바이트를 들고만 있어, 상태 바이트를 직접 읽힌다.
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( StateIO::writeBytes( *pFrom, bytes ) );
    Archive reading( bytes.data(), bytes.size() );
    SW_REQUIRE_TRUE( pTo->readState( reading ) );

    const EstateState& restored = pTo->getState();
    SW_EXPECT_TRUE( restored.isConnected( catalog, kHerbField ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), restored._listHire.size() );
    SW_EXPECT_EQUAL( 2, restored._listHire[0]._stamina );
    SW_EXPECT_EQUAL( 1, restored.getStock( kVillage, kHerb ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), restored._listShipment.size() );
    SW_EXPECT_EQUAL( 2, restored._listShipment[0]._left );
    SW_EXPECT_EQUAL( 7, restored.getAffinity( hashed_string( "pierre" ) ) );
}

SW_TEST_FILE_END()
