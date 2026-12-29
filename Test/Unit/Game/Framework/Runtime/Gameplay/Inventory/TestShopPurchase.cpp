#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/IShopPurchaseProvider.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Character/Control/GameCommandCall.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

SW_TEST_FILE_BEGIN( TestShopPurchase )

// ShopPurchaseTest — 상점 화면의 구매 공급자 규칙: 합계 검사(수량 범위 · 곱 넘침), 오프라인 공급자의 목록 · 구매 명령에 맡기기 · 빈 답 거절, 가게 사기의 잔액 부족 · 재고 · 가방 반영 · 실패 때 되돌림(nogpu).

namespace
{
    /** @brief 가게 하나(포션 무한 · 칼 재고 1 · 잠긴 열쇠)와 지갑 · 가방, 오프라인 공급자(구매 명령은 `_bCommandReady` 일 때만 `_inventory` 에 산다)입니다. */
    struct LocalShopFixture
    {
        sw::ItemCatalog                 _items;
        sw::ShopCatalog                 _shops;
        sw::ShopManager                 _shop;
        sw::Wallet                      _wallet;
        sw::Inventory                   _inventory;  ///< 가게 사기(`ShopManager::buy`)를 바로 보는 가방
        sw::GameObject _characterOwner;
        sw::CharacterEquipmentComponent _character; ///< 공급자의 가방 주인(오브젝트에 붙지 않아 시작하지 않는다)
        sw::string                      _commandProductID;
        int32                           _commandCount;
        int32                           _commandCalls;
        uint8                           _bCommandReady : 1; ///< 거짓이면 명령이 빈 답을 낸다(캐릭터가 시작 전인 판)
        sw::LocalShopPurchaseProvider   _provider;

        LocalShopFixture()
            : _items{}
            , _shops{}
            , _shop{ loadCatalogs( _shops, _items ), _items } // 가게 관리자는 만들 때 진열을 읽으므로 카탈로그를 먼저 채운다
            , _wallet{}
            , _inventory{ _items, 4 }
            , _characterOwner{}
            , _character{ _characterOwner }
            , _commandProductID{}
            , _commandCount{ 0 }
            , _commandCalls{ 0 }
            , _bCommandReady{ SW_FALSE }
            , _provider{ _shops, _items, _shop, _wallet, _character, sw::hashed_string( "general" ),
                         SW_DELEGATE_METHOD( sw::ShopPurchaseCommand, &LocalShopFixture::runPurchaseCommand, this ) }
        {
        }

        /** @brief 공급자가 맡기는 구매 명령입니다(게임에서는 컴포넌트의 `buy`). */
        sw::optional<sw::ShopResult> runPurchaseCommand( sw::string_view productID, int32 count )
        {
            ++_commandCalls;
            _commandProductID.assign( productID.data(), productID.size() );
            _commandCount = count;
            if ( _bCommandReady == SW_FALSE )
                return sw::nullopt;
            return _shop.buy( sw::hashed_string( "general" ), sw::hashed_string( productID ), count, _wallet, _inventory );
        }

        /** @brief 아이템 · 가게 카탈로그를 읽고 가게 카탈로그를 돌려줍니다(`_shop` 의 생성자 인자). */
        static const sw::ShopCatalog& loadCatalogs( sw::ShopCatalog& shops, sw::ItemCatalog& items )
        {
            SW_EXPECT_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="potion" name="Potion" category="Food" maxStack="10" weight="0.1" value="20"/>
  <Item id="sword" name="Sword" category="Weapon" slot="MainHand" maxStack="1" weight="3" value="40"/>
  <Item id="key" name="Key" category="Key" maxStack="1" weight="0.1" value="5"/>
</ItemCatalog>)",
                                                          "ShopPurchaseTest" ) );
            sw::test::TestRunner::declareTestFlags( { "hasMasterKey" } );
            SW_EXPECT_TRUE( shops.loadFromDetachedText( R"xml(<ShopCatalog><Shop id="general" currency="Gold" buybackLimit="0">
  <Stock item="potion" price="20"/>
  <Stock item="sword" count="1"/>
  <Stock item="key" requires="flag(hasMasterKey)"/>
</Shop></ShopCatalog>)xml",
                                                         "ShopPurchaseTest" ) );
            return shops;
        }

        /** @brief 목록에서 @p offerID 를 찾습니다. */
        sw::ShopOffer findOffer( const utf8* pOfferID ) const
        {
            sw::vector<sw::ShopOffer> listOffer;
            _provider.collectOffers( listOffer );
            for ( const sw::ShopOffer& offer : listOffer )
            {
                if ( offer._offerID == pOfferID )
                    return offer;
            }
            return sw::ShopOffer{};
        }

        /** @brief 사고 답을 돌려줍니다(오프라인은 바로 답한다). */
        sw::ShopPurchaseReceipt buy( const sw::ShopOffer& offer, int32 count )
        {
            sw::ShopPurchaseReceipt  receipt{};
            sw::ShopPurchaseReceipt* pReceipt = &receipt;
            int32                    calls    = 0;
            int32*                   pCalls   = &calls;
            _provider.beginPurchase( offer, count, SW_DELEGATE_LAMBDA( sw::ShopPurchaseDelegate, [pReceipt, pCalls]( const sw::ShopPurchaseReceipt& answer )
            {
                *pReceipt = answer;
                ++*pCalls;
            } ) );
            SW_EXPECT_EQUAL( 1, calls ); // 답은 정확히 한 번
            return receipt;
        }
    };
} // namespace

/** @brief [ShopPurchaseTest] 합계는 수량이 1 ~ 최대 안이고 곱이 넘치지 않을 때만 낸다 — 넘친 곱이 음수 값이 되어 재화가 느는 길을 막는다 */
SW_TEST_CASE( ShopPurchaseTest, TotalRejectsBadCountsAndOverflow )
{
    sw::ShopOffer offer{};
    offer._unitPrice = 30;
    offer._maxCount  = 5;
    int64 total      = 0;
    SW_EXPECT_TRUE( offer.tryComputeTotal( 3, total ) );
    SW_EXPECT_EQUAL( int64( 90 ), total );
    SW_EXPECT_FALSE( offer.tryComputeTotal( 0, total ) );
    SW_EXPECT_FALSE( offer.tryComputeTotal( 6, total ) );
    offer._unitPrice = -1;
    SW_EXPECT_FALSE( offer.tryComputeTotal( 1, total ) );
    offer._unitPrice = int64( 1 ) << 62;
    offer._maxCount  = 1000;
    SW_EXPECT_FALSE( offer.tryComputeTotal( 4, total ) );
}

/** @brief [ShopPurchaseTest] 목록은 진열 순서이고 잠긴 진열은 빠진다. 가격 · 재고 · 한 번에 살 수(겹침 수)를 싣는다 */
SW_TEST_CASE( ShopPurchaseTest, LocalOffersFollowTheShop )
{
    LocalShopFixture          fixture;
    sw::vector<sw::ShopOffer> listOffer;
    fixture._provider.collectOffers( listOffer );
    SW_REQUIRE_EQUAL( size_t( 2 ), listOffer.size() );
    SW_EXPECT_EQUAL( sw::string( "potion" ), listOffer[0]._offerID );
    SW_EXPECT_EQUAL( sw::string( "Potion" ), listOffer[0]._displayName );
    SW_EXPECT_EQUAL( int64( 20 ), listOffer[0]._unitPrice );
    SW_EXPECT_EQUAL( 10, listOffer[0]._maxCount );
    SW_EXPECT_EQUAL( sw::ShopOffer::kUnlimitedStock, listOffer[0]._stock );
    SW_EXPECT_EQUAL( sw::string( "sword" ), listOffer[1]._offerID );
    SW_EXPECT_EQUAL( int64( 40 ), listOffer[1]._unitPrice );
    SW_EXPECT_EQUAL( 1, listOffer[1]._stock );
}

/** @brief [ShopPurchaseTest] 사면 지갑이 줄고 가방에 들어온다. 잔액이 모자라면 아무것도 바뀌지 않는다. 재고가 다하면 OutOfStock */
SW_TEST_CASE( ShopPurchaseTest, ShopBuyMovesMoneyAndItems )
{
    LocalShopFixture        fixture;
    const sw::hashed_string gold( "Gold" );
    const sw::hashed_string general( "general" );
    fixture._wallet.add( gold, 70 );

    int64 paid = 0;
    SW_EXPECT_TRUE( fixture._shop.buy( general, sw::hashed_string( "potion" ), 2, fixture._wallet, fixture._inventory, &paid ) == sw::ShopResult::Ok );
    SW_EXPECT_EQUAL( int64( 40 ), paid );
    SW_EXPECT_EQUAL( int64( 30 ), fixture._wallet.getBalance( gold ) );
    SW_EXPECT_EQUAL( 2, fixture._inventory.getItemCount( sw::hashed_string( "potion" ) ) );

    SW_EXPECT_TRUE( fixture._shop.buy( general, sw::hashed_string( "sword" ), 1, fixture._wallet, fixture._inventory ) == sw::ShopResult::NotEnoughMoney );
    SW_EXPECT_EQUAL( int64( 30 ), fixture._wallet.getBalance( gold ) );
    SW_EXPECT_EQUAL( 0, fixture._inventory.getItemCount( sw::hashed_string( "sword" ) ) );

    fixture._wallet.add( gold, 100 );
    SW_EXPECT_TRUE( fixture._shop.buy( general, sw::hashed_string( "sword" ), 1, fixture._wallet, fixture._inventory ) == sw::ShopResult::Ok );
    SW_EXPECT_TRUE( fixture._shop.buy( general, sw::hashed_string( "sword" ), 1, fixture._wallet, fixture._inventory ) == sw::ShopResult::OutOfStock );
}

/** @brief [ShopPurchaseTest] 가방에 다 들어가지 않는 사기는 돈 · 가방 · 재고를 그대로 둔다(넣기를 돈보다 먼저 하고, 지면 넣기 전 가방으로 되돌린다) */
SW_TEST_CASE( ShopPurchaseTest, ShopBuyWithoutRoomKeepsMoneyBagAndStock )
{
    LocalShopFixture        fixture;
    const sw::hashed_string gold( "Gold" );
    const sw::hashed_string general( "general" );
    const sw::hashed_string potion( "potion" );
    fixture._wallet.add( gold, 1000 );
    for ( int32 stack = 0; stack < 3; ++stack )
    {
        SW_REQUIRE_TRUE( fixture._shop.buy( general, potion, 10, fixture._wallet, fixture._inventory ) == sw::ShopResult::Ok );
    }
    SW_REQUIRE_EQUAL( 1, fixture._inventory.countEmptySlots() );
    const int64  balance  = fixture._wallet.getBalance( gold );
    const uint32 revision = fixture._inventory.getRevision();
    const int32  stock    = fixture._shop.getStockCount( general, sw::hashed_string( "sword" ) );

    // 빈 칸 하나에 포션 11 개(겹침 10)는 들어가지 않는다
    SW_EXPECT_TRUE( fixture._shop.buy( general, potion, 11, fixture._wallet, fixture._inventory ) == sw::ShopResult::NoRoom );
    SW_EXPECT_EQUAL( balance, fixture._wallet.getBalance( gold ) );
    SW_EXPECT_EQUAL( revision, fixture._inventory.getRevision() );
    SW_EXPECT_EQUAL( 30, fixture._inventory.getItemCount( potion ) );
    SW_EXPECT_EQUAL( stock, fixture._shop.getStockCount( general, sw::hashed_string( "sword" ) ) );
}

/** @brief [ShopPurchaseTest] 오프라인 공급자는 사는 일을 구매 명령에 맡긴다(기록 · 재생이 부르는 그 몸) — 영수증은 명령의 답과 줄어든 잔액이다 */
SW_TEST_CASE( ShopPurchaseTest, LocalBuyRunsThePurchaseCommand )
{
    LocalShopFixture fixture;
    fixture._bCommandReady = SW_TRUE;
    fixture._wallet.add( sw::hashed_string( "Gold" ), 70 );
    const sw::ShopPurchaseReceipt bought = fixture.buy( fixture.findOffer( "potion" ), 2 );
    SW_EXPECT_EQUAL( 1, fixture._commandCalls );
    SW_EXPECT_EQUAL( sw::string( "potion" ), fixture._commandProductID );
    SW_EXPECT_EQUAL( 2, fixture._commandCount );
    SW_EXPECT_TRUE( bought._status == sw::ShopPurchaseStatus::Succeeded );
    SW_EXPECT_EQUAL( int64( 40 ), bought._paid );
    SW_EXPECT_EQUAL( 2, fixture._inventory.getItemCount( sw::hashed_string( "potion" ) ) );
}

/** @brief [ShopPurchaseTest] 구매 명령의 답이 비면(캐릭터가 없거나 시작 전) Rejected 로 한 번 답한다. 지갑은 그대로다 */
SW_TEST_CASE( ShopPurchaseTest, LocalBuyRejectsWhenTheCommandCannotRun )
{
    LocalShopFixture fixture;
    fixture._wallet.add( sw::hashed_string( "Gold" ), 70 );
    const sw::ShopPurchaseReceipt refused = fixture.buy( fixture.findOffer( "potion" ), 1 );
    SW_EXPECT_TRUE( refused._status == sw::ShopPurchaseStatus::Rejected );
    SW_EXPECT_EQUAL( int64( 0 ), refused._paid );
    SW_EXPECT_EQUAL( int64( 70 ), fixture._provider.getBalance( sw::hashed_string( "Gold" ) ) );
}

// 화면이 공급자보다 오래 살지 않는다 — 공급자가 먼저 사라지면 묶인 화면에 알리고, 화면이 먼저 풀면 알리지 않는다(게임 인스턴스 재시작 뒤 날 포인터 호출 결함).
SW_TEST_CASE( ShopPurchaseTest, ProviderReleaseNotifiesTheBoundScreenOnce )
{
    int32 releasedCount = 0;
    {
        sw::unique_ptr<LocalShopFixture> pFixture = sw::make_unique<LocalShopFixture>();
        pFixture->_provider.registerScreen( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [&releasedCount]()
        { ++releasedCount; } ) );
    }
    SW_EXPECT_EQUAL( releasedCount, 1 );

    {
        sw::unique_ptr<LocalShopFixture> pFixture = sw::make_unique<LocalShopFixture>();
        pFixture->_provider.registerScreen( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [&releasedCount]()
        { ++releasedCount; } ) );
        pFixture->_provider.unregisterScreen();
    }
    SW_EXPECT_EQUAL( releasedCount, 1 );
}

/** @brief [ShopPurchaseTest] 명령 트랙에 싣는 구매(`buy` 호출)는 함수 이름 · 상품 id · 수량의 바이트이고, 상한을 넘는 상품 id 는 쓰지 않는다 */
SW_TEST_CASE( ShopPurchaseTest, PurchaseCallBytes )
{
    sw::BitWriter writer;
    SW_REQUIRE_TRUE( sw::GameCommandCall::write( writer, "buy", sw::string_view( "potion" ), 3 ) );
    sw::BitReader     reader( writer.getBytes().data(), writer.getByteCount() );
    sw::vector<uint8> text;
    SW_REQUIRE_TRUE( reader.readBlob( text, sw::GameCommandCall::kMaxNameBytes ) );
    SW_EXPECT_TRUE( sw::string_view( reinterpret_cast<const utf8*>( text.data() ), text.size() ) == sw::string_view( "buy" ) );
    SW_REQUIRE_TRUE( reader.readBlob( text, sw::GameCommandCall::kMaxNameBytes ) );
    SW_EXPECT_TRUE( sw::string_view( reinterpret_cast<const utf8*>( text.data() ), text.size() ) == sw::string_view( "potion" ) );
    SW_EXPECT_EQUAL( 3, reader.readVarInt<int32>() );
    SW_EXPECT_FALSE( reader.hasFailed() );

    SW_EXPECT_LOG( "GameCommand.TextTooLong" );
    const sw::string longID( static_cast<size_t>( sw::GameCommandCall::kMaxNameBytes ) + 1, 'p' );
    sw::BitWriter    tooLong;
    SW_EXPECT_FALSE( sw::GameCommandCall::write( tooLong, "buy", sw::string_view( longID ), 1 ) );
}

SW_TEST_FILE_END()
