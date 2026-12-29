#include "pch.h"

#include "Core/Container/StructRows.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStructRows )

namespace
{
    struct StructRowsTone
    {
        const utf8* _pName;
        uint32      _rgb;
    };

    /** @brief 줄에 멤버를 더하지 않은 파생 줄 — 종류마다 형식을 가른 칸(`ComputeShaderBuffer` 류)과 같은 꼴. */
    struct StructRowsWarmTone : StructRowsTone
    {
        constexpr explicit StructRowsWarmTone( const utf8* pName ) noexcept
            : StructRowsTone{ pName, 0xFF0000u }
        {
        }
    };

    struct StructRowsPalette
    {
        static constexpr size_t kExpectedRowCount = 3; // 정적 멤버는 줄이 아니다

        StructRowsTone     _sky{ "Sky", 0x0000FFu };
        StructRowsWarmTone _ember{ "Ember" };
        StructRowsTone     _water{ "Water", 0x00FF00u };
    };

    struct StructRowsLabels
    {
        const utf8* _pFirst{ "first" };
        const utf8* _pSecond{ "second" };
    };

    struct StructRowsNumbers
    {
        uint32 _first{ 7 };
        uint32 _second{ 9 };
    };
    constexpr sw::StructRows<StructRowsNumbers, uint32>::RowArray kNumberRows = sw::StructRows<StructRowsNumbers, uint32>::copy( StructRowsNumbers{} );
    static_assert( kNumberRows._arrRow[0] == 7 && kNumberRows._arrRow[1] == 9, "copy 는 상수식이고 선언 순서다" );

    using PaletteRows = sw::StructRows<StructRowsPalette, StructRowsTone>;
    static_assert( PaletteRows::kCount == StructRowsPalette::kExpectedRowCount, "줄 수는 멤버 수다 — 정적 멤버는 세지 않는다" );
    static_assert( ( sw::StructRows<StructRowsLabels, const utf8*>::kCount ) == 2, "클래스가 아닌 줄(글 포인터)도 줄이다" );
} // namespace

/**
 * @brief [StructRowsTest] 구조체의 멤버가 선언 순서의 줄로 보이고, 멤버 포인터가 그 줄의 번호를 준다
 * @details 서수 열거와 표를 따로 적던 자리를 멤버 선언 하나로 바꾼 형식이다. 변이: 줄 수를 크기에서 세지 않으면 끝 줄이 빠지고, 번호를 선언 순서로 내지 않으면 줄마다의 값 배열이 어긋난다.
 */
SW_TEST_CASE( StructRowsTest, MembersAreRowsInDeclarationOrder )
{
    const StructRowsPalette                palette{};
    const sw::span<const StructRowsTone>   listTone = PaletteRows::view( palette );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listTone.size() );
    SW_EXPECT_EQUAL( sw::string_view( "Sky" ), sw::string_view( listTone[0]._pName ) );
    SW_EXPECT_EQUAL( sw::string_view( "Ember" ), sw::string_view( listTone[1]._pName ) );
    SW_EXPECT_EQUAL( 0xFF0000u, listTone[1]._rgb );
    SW_EXPECT_EQUAL( sw::string_view( "Water" ), sw::string_view( listTone[2]._pName ) );
    SW_EXPECT_TRUE( &listTone[2] == &palette._water ); // 사본이 아니라 그 멤버다

    SW_EXPECT_EQUAL( size_t{ 0 }, PaletteRows::getIndex( palette, &StructRowsPalette::_sky ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, PaletteRows::getIndex( palette, &StructRowsPalette::_ember ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, PaletteRows::getIndex( palette, &StructRowsPalette::_water ) );

    const StructRowsLabels source{};
    const sw::span<const utf8* const> listLabel = sw::StructRows<StructRowsLabels, const utf8*>::view( source );
    SW_EXPECT_EQUAL( sw::string_view( "second" ), sw::string_view( listLabel[1] ) );
}

SW_TEST_FILE_END()
