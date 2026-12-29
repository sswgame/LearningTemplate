// 표면 상태 → 머티리얼: 영역 없이 칠한 도장도 채널 스칼라에 들고, 마스크 채널은 RGBA 칸에 담기며 몸 전체에 걸린 값은 바닥으로 깔린다(nogpu).
#include "pch.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterSurfaceBinding.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Character/Fit/SurfaceChannelTableTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCharacterSurfaceBinding )

using namespace sw;

namespace
{
    /** @struct CharacterSurfaceBindingTestAccess @brief `CharacterSurfaceBinding` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CharacterSurfaceBindingTestAccess
    {
        static constexpr const utf8* kMakeMaskPixels = "makeMaskPixels";

        template <typename... Args>
        static decltype( auto ) makeMaskPixels( Args&&... args )
        {
            return test::ReflectedMethod<void( const CharacterSurfaceBinding::MaskSlot ( & )[SurfaceChannelDef::kMaskSlotsPerTexture], uint32, const int2&, const int2&, vector<uint8>& )>::callStatic<CharacterSurfaceBinding>( kMakeMaskPixels, std::forward<Args>( args )... );
        }
    };

    struct CharacterSurfaceBindingTestUtil
    {
        /** @brief 마스크 채널 둘(흙 = 칸 0, 피 = 칸 1)의 표입니다. */
        static SurfaceChannelTable makeTable()
        {
            SurfaceChannelTable table;
            const bool          bRead = SurfaceChannelTableTestAccess::loadFromDetachedText( table, R"(<SurfaceChannels>
                <Channel name="Dirt" maskResolution="8"/>
                <Channel name="Blood" maskResolution="8" maskSlot="1"/>
            </SurfaceChannels>)",
                                                                                             "test.surfacechannels.xml" );
            SW_EXPECT_TRUE( bRead );
            return table;
        }
    };
} // namespace

/** @brief [CharacterSurfaceBindingTest] 영역 없이 칠한 피는 영역 값이 0 이어도 채널 최댓값에 들고(셰이더의 문), 바닥값은 0 이다 */
SW_TEST_CASE( CharacterSurfaceBindingTest, PaintWithoutRegionOpensChannelScalar )
{
    CharacterSurfaceState state;
    state.initialize( CharacterSurfaceBindingTestUtil::makeTable(), 2, 2 );
    SW_REQUIRE_TRUE( state.paintHit( 1, CharacterGeometryConstant::kNoGroup, "Blood", float2{ 0.5f, 0.5f }, 0.2f, 0.7f ) );
    SW_EXPECT_NEAR( 0.7f, state.computeMaxValue( "Blood" ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, state.computeFloorValue( "Blood" ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, state.computeMaxValue( "Dirt" ), 1.0e-6f );
}

/** @brief [CharacterSurfaceBindingTest] 픽셀은 칸마다 도장과 바닥 가운데 큰 값이고, 모든 영역에 건 값이 바닥이 된다 */
SW_TEST_CASE( CharacterSurfaceBindingTest, MaskPixelsPackSlotsOverFloor )
{
    CharacterSurfaceState state;
    state.initialize( CharacterSurfaceBindingTestUtil::makeTable(), 2, 1 );
    SW_REQUIRE_TRUE( state.addAllRegionsValue( "Dirt", 0.5f ) );
    SW_REQUIRE_TRUE( state.paintHit( 0, CharacterGeometryConstant::kNoGroup, "Blood", float2{ 0.5f, 0.5f }, 0.2f, 1.0f ) );

    CharacterSurfaceBinding::MaskSlot arrSlot[SurfaceChannelDef::kMaskSlotsPerTexture];
    arrSlot[0] = { state.findMask( 0, "Dirt" ), 1.0f, state.computeFloorValue( "Dirt" ) };
    arrSlot[1] = { state.findMask( 0, "Blood" ), 1.0f, state.computeFloorValue( "Blood" ) };
    vector<uint8> listPixel;
    CharacterSurfaceBindingTestAccess::makeMaskPixels( arrSlot, 8, int2{}, int2{ 8, 8 }, listPixel );

    SW_REQUIRE_EQUAL( size_t{ 256 }, listPixel.size() );
    const size_t center = ( 4 * 8 + 4 ) * 4;
    SW_EXPECT_EQUAL( 128, static_cast<int32>( listPixel[0] ) ); // 흙은 몸 전체(바닥)
    SW_EXPECT_EQUAL( 0, static_cast<int32>( listPixel[1] ) );   // 피는 맞은 자리만
    SW_EXPECT_EQUAL( 255, static_cast<int32>( listPixel[center + 1] ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( listPixel[center + 2] ) );
}

SW_TEST_FILE_END()
