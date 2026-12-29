// ShopScreenTest: 확인 창이 보인 상품을 확인한 뒤의 목록에서 찾는 규칙(id · 단가 · 재화). 화면 없음(nogpu).
#include "pch.h"

#include "Game/Framework/Client/Shop/ShopScreen.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestShopScreen )

using namespace sw;

namespace
{
    /** @struct ShopScreenTestAccess @brief `ShopScreen` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShopScreenTestAccess
    {
        static constexpr const utf8* kFindConfirmedOffer = "findConfirmedOffer";

        static const ShopOffer* findConfirmedOffer( const vector<ShopOffer>& listOffer, const ShopOffer& confirmed ) { return test::ReflectedMethod<const ShopOffer*( const vector<ShopOffer>&, const ShopOffer& )>::callStatic<ShopScreen>( kFindConfirmedOffer, listOffer, confirmed ); }
    };

    ShopOffer tryMakeOffer( const utf8* pOfferID, int64 unitPrice )
    {
        ShopOffer offer{};
        offer._offerID   = pOfferID;
        offer._currency  = hashed_string( "gold" );
        offer._unitPrice = unitPrice;
        return offer;
    }
} // namespace

/** @brief [ShopScreenTest] 확인 창이 떠 있는 동안 앞 줄이 빠져 순번이 밀려도 확인한 상품을 id 로 찾는다 */
SW_TEST_CASE( ShopScreenTest, ConfirmedOfferIsFoundByIDAfterTheListShifts )
{
    const ShopOffer   confirmed = tryMakeOffer( "potion", 10 );
    vector<ShopOffer> listOffer{ tryMakeOffer( "sword", 500 ), confirmed, tryMakeOffer( "shield", 300 ) };
    listOffer.erase( listOffer.begin() ); // 확인 창 뒤에 첫 줄이 잠겼다 — 순번 1 은 이제 shield 다
    const ShopOffer* pFound = ShopScreenTestAccess::findConfirmedOffer( listOffer, confirmed );
    SW_REQUIRE_NOT_NULL( pFound );
    SW_EXPECT_EQUAL( string( "potion" ), pFound->_offerID );
}

/** @brief [ShopScreenTest] 확인한 상품이 목록에서 빠졌거나 단가 · 재화가 바뀌었으면 사지 않는다(nullptr) */
SW_TEST_CASE( ShopScreenTest, ChangedOrMissingOfferIsNotBought )
{
    const ShopOffer confirmed = tryMakeOffer( "potion", 10 );
    SW_EXPECT_TRUE( ShopScreenTestAccess::findConfirmedOffer( { tryMakeOffer( "sword", 500 ) }, confirmed ) == nullptr );
    SW_EXPECT_TRUE( ShopScreenTestAccess::findConfirmedOffer( { tryMakeOffer( "potion", 12 ) }, confirmed ) == nullptr );
    ShopOffer otherCurrency = confirmed;
    otherCurrency._currency = hashed_string( "gem" );
    SW_EXPECT_TRUE( ShopScreenTestAccess::findConfirmedOffer( { otherCurrency }, confirmed ) == nullptr );
    SW_EXPECT_TRUE( ShopScreenTestAccess::findConfirmedOffer( {}, confirmed ) == nullptr );
}

SW_TEST_FILE_END()
