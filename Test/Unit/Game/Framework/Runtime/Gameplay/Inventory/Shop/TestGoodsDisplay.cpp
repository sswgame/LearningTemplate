#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/GoodsDisplayComponent.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct GoodsDisplayComponentTestAccess @brief `GoodsDisplayComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GoodsDisplayComponentTestAccess
    {
        static void computeShown( const ItemStackList& items, const vector<string>& listName, vector<int8>& outListShown ) { GoodsDisplayComponent::computeShown( items, listName, outListShown ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestGoodsDisplay )

// GoodsDisplayTest — `<아이템>_<번호>` 자리를 내용의 수만큼 보이는 규칙(nogpu).

SW_TEST_CASE( GoodsDisplayTest, ShowsSlotsUpToTheCount )
{
    sw::ItemStackList items;
    SW_EXPECT_TRUE( items.addItem( sw::hashed_string( "jerky" ), 2 ) );
    SW_EXPECT_TRUE( items.addItem( sw::hashed_string( "hair_slick" ), 1 ) );
    const sw::vector<sw::string> listName{ "jerky_1", "MeshComponent", "jerky_2", "jerky_3", "rifle_1", "hair_slick_1", "jerky_x" };

    sw::vector<int8> listShown;
    sw::GoodsDisplayComponentTestAccess::computeShown( items, listName, listShown );

    const sw::vector<int8> listExpected{ 1, sw::GoodsDisplayComponent::kNotSlot, 1, 0, 0, 1, sw::GoodsDisplayComponent::kNotSlot };
    SW_EXPECT_TRUE( listShown == listExpected );
}

SW_TEST_FILE_END()
