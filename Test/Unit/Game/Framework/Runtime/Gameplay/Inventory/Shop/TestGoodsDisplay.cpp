#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/GoodsDisplayComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGoodsDisplay )
using namespace sw;

namespace
{
    /** @struct GoodsDisplayComponentTestAccess @brief `GoodsDisplayComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GoodsDisplayComponentTestAccess
    {
        static constexpr const utf8* kComputeShown = "computeShown";

        static void computeShown( const ItemStackList& items, const vector<string>& listName, vector<int8>& outListShown ) { test::ReflectedMethod<void( const ItemStackList&, const vector<string>&, vector<int8>& )>::callStatic<GoodsDisplayComponent>( kComputeShown, items, listName, outListShown ); }
    };
} // namespace

// GoodsDisplayTest — `<아이템>_<번호>` 자리를 내용의 수만큼 보이는 규칙(nogpu).

SW_TEST_CASE( GoodsDisplayTest, ShowsSlotsUpToTheCount )
{
    sw::ItemStackList items;
    SW_EXPECT_TRUE( items.addItem( sw::hashed_string( "jerky" ), 2 ) );
    SW_EXPECT_TRUE( items.addItem( sw::hashed_string( "hair_slick" ), 1 ) );
    const sw::vector<sw::string> listName{ "jerky_1", "MeshComponent", "jerky_2", "jerky_3", "rifle_1", "hair_slick_1", "jerky_x" };

    sw::vector<int8> listShown;
    GoodsDisplayComponentTestAccess::computeShown( items, listName, listShown );

    const sw::vector<int8> listExpected{ 1, sw::GoodsDisplayComponent::kNotSlot, 1, 0, 0, 1, sw::GoodsDisplayComponent::kNotSlot };
    SW_EXPECT_TRUE( listShown == listExpected );
}

SW_TEST_FILE_END()
