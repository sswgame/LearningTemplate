// ComplexShapingTest — 실제 글꼴 바이트(아랍어 연결형 모양을 GSUB 로 가진 작은 테스트 글꼴, `ShapingTestFontBytes.h`)로 FreeType 래스터라이저와 셰이퍼를 돌린다. 가짜 래스터라이저에는 바이트가 없어 다른 텍스트 테스트는 단순 셰이퍼를 쓴다.
// 복합 문자 빌드(`SW_ENABLE_COMPLEX_TEXT`)는 연결형 모양이 골라지고, 기본 빌드는 모양 바꾸기 없이 독립형이 나온다 — 두 판의 기대값을 한 테스트에 나란히 적는다(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/IFontRasterizer.h"
#include "Engine/Text/ITextShaper.h"
#include "Engine/Text/Tests/FakeFontRasterizer.h"
#include "Engine/Text/Tests/ShapingTestFontBytes.h"
#include "Engine/Text/TextLayoutEngine.h"

namespace
{
    struct ComplexShapingTestUtil
    {
        static constexpr const utf8*             kFontVirtualPath = "test/fonts/swshapingtest.ttf";
        static constexpr uint32                  kBehIsolated     = 1;
        [[maybe_unused]] static constexpr uint32 kBehInitial      = 2; // 아래 넷은 복합 문자 빌드의 기대에서만 쓴다
        [[maybe_unused]] static constexpr uint32 kBehMedial       = 3;
        [[maybe_unused]] static constexpr uint32 kBehFinal        = 4;
        static constexpr uint32                  kAlefIsolated    = 5;
        [[maybe_unused]] static constexpr uint32 kAlefFinal       = 6;

        static sw::vector<uint8> makeFontBytes() { return sw::vector<uint8>( std::begin( sw::test::kArrShapingTestFontByte ), std::end( sw::test::kArrShapingTestFontByte ) ); }

        /** @brief 글꼴을 연 FreeType 래스터라이저와 면 번호를 내고, 그 래스터라이저의 셰이퍼로 @p text 한 런을 셰이핑합니다. */
        static bool shapeRun( sw::string_view text, sw::TextDirection direction, sw::vector<sw::ShapedGlyph>& outListGlyph )
        {
            const sw::unique_ptr<sw::IFontRasterizer> rasterizer = sw::IFontRasterizer::createDefault();
            if ( rasterizer == nullptr )
                return false;
            const sw::FontFaceID face = rasterizer->loadFace( makeFontBytes(), 0, kFontVirtualPath );
            if ( face == sw::kInvalidFontFaceID )
                return false;
            const sw::unique_ptr<sw::ITextShaper> shaper = rasterizer->createShaper();
            sw::ShapingRun                        run{};
            run._text      = text;
            run._face      = face;
            run._direction = direction;
            shaper->shape( *rasterizer, run, outListGlyph );
            return true;
        }
    };
} // namespace

/**
 * @brief [ComplexShapingTest] 아랍어 바(ب) 셋은 복합 문자 빌드에서 어두 · 어중 · 어말 모양(글리프 2 · 3 · 4, 전진 0.5 · 0.4 · 0.6)이고, 기본 빌드에서는 독립형(1 · 1 · 1, 0.7)이 셋이다
 * @details 결과는 논리 순서(텍스트 순서)다. 클러스터는 원문 바이트 위치(글자당 2 바이트)다. 변이: HarfBuzz 셰이퍼를 단순 셰이퍼로 바꾸면 복합 문자 빌드의 기대가 진다.
 */
SW_TEST_CASE( ComplexShapingTest, BehJoinsIntoInitialMedialFinalForms )
{
    sw::vector<sw::ShapedGlyph> listGlyph;
    SW_REQUIRE_TRUE_MSG( ComplexShapingTestUtil::shapeRun( "\xD8\xA8\xD8\xA8\xD8\xA8", sw::TextDirection::RightToLeft, listGlyph ), "test font did not open" );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( listGlyph.size() ) );
    SW_EXPECT_EQUAL( 0u, listGlyph[0]._cluster );
    SW_EXPECT_EQUAL( 2u, listGlyph[1]._cluster );
    SW_EXPECT_EQUAL( 4u, listGlyph[2]._cluster );
#if defined( SW_TEXT_COMPLEX_SHAPING )
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehInitial, listGlyph[0]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehMedial, listGlyph[1]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehFinal, listGlyph[2]._glyphIndex );
    SW_EXPECT_NEAR( 0.5f, listGlyph[0]._advance, 1e-4f );
    SW_EXPECT_NEAR( 0.4f, listGlyph[1]._advance, 1e-4f );
    SW_EXPECT_NEAR( 0.6f, listGlyph[2]._advance, 1e-4f );
#else
    for ( const sw::ShapedGlyph& glyph : listGlyph )
    {
        SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehIsolated, glyph._glyphIndex );
        SW_EXPECT_NEAR( 0.7f, glyph._advance, 1e-4f );
    }
#endif
}

/** @brief [ComplexShapingTest] 바 + 알리프(با)는 바가 어두형, 알리프가 어말형이 되고(복합 문자 빌드), 낱글자 바는 독립형이다 — 홀로 선 글자는 어느 빌드든 같다 */
SW_TEST_CASE( ComplexShapingTest, AlefAfterBehIsFinalAndLoneLetterIsIsolated )
{
    sw::vector<sw::ShapedGlyph> listPair;
    SW_REQUIRE_TRUE_MSG( ComplexShapingTestUtil::shapeRun( "\xD8\xA8\xD8\xA7", sw::TextDirection::RightToLeft, listPair ), "test font did not open" );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listPair.size() ) );
#if defined( SW_TEXT_COMPLEX_SHAPING )
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehInitial, listPair[0]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kAlefFinal, listPair[1]._glyphIndex );
#else
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehIsolated, listPair[0]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kAlefIsolated, listPair[1]._glyphIndex );
#endif

    sw::vector<sw::ShapedGlyph> listLone;
    SW_REQUIRE_TRUE_MSG( ComplexShapingTestUtil::shapeRun( "\xD8\xA8", sw::TextDirection::RightToLeft, listLone ), "test font did not open" );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listLone.size() ) );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehIsolated, listLone[0]._glyphIndex );
}

/**
 * @brief [ComplexShapingTest] 바 바 알리프(ببا)는 복합 문자 빌드에서 어두 · 어중 · 알리프 어말(2 · 3 · 6)이고, 알리프 뒤의 바(اب)는 알리프가 뒤로 잇지 않아 두 글자 모두 독립형(5 · 1)이다
 * @details 어중형 바 뒤에 알리프가 와도 어말형이 되는 것(3 글자 연결)과, 알리프가 연결을 끊는 것(이어지지 않는 자리는 어느 빌드든 같다)을 함께 본다. 기본 빌드는 앞의 글자가 모두 독립형이다.
 */
SW_TEST_CASE( ComplexShapingTest, AlefJoinsFromBehChainAndBreaksTheChainAfterItself )
{
    sw::vector<sw::ShapedGlyph> listChain;
    SW_REQUIRE_TRUE_MSG( ComplexShapingTestUtil::shapeRun( "\xD8\xA8\xD8\xA8\xD8\xA7", sw::TextDirection::RightToLeft, listChain ), "test font did not open" );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( listChain.size() ) );
#if defined( SW_TEXT_COMPLEX_SHAPING )
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehInitial, listChain[0]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehMedial, listChain[1]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kAlefFinal, listChain[2]._glyphIndex );
#else
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehIsolated, listChain[0]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehIsolated, listChain[1]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kAlefIsolated, listChain[2]._glyphIndex );
#endif

    sw::vector<sw::ShapedGlyph> listBroken;
    SW_REQUIRE_TRUE_MSG( ComplexShapingTestUtil::shapeRun( "\xD8\xA7\xD8\xA8", sw::TextDirection::RightToLeft, listBroken ), "test font did not open" );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listBroken.size() ) );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kAlefIsolated, listBroken[0]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehIsolated, listBroken[1]._glyphIndex );
}

/**
 * @brief [ComplexShapingTest] 배치는 연결형 모양을 눈에 보이는 순서로 놓는다 — RTL 문단 "بب" 는 왼쪽부터 어말(전진 6) · 어두(전진 5)이고 둘째 글리프는 x = 6 이다(기본 빌드는 독립형 둘, x = 7)
 * @details 크기 10. 가짜가 아닌 FreeType 래스터라이저의 `FontSubsystem` 로 돌려 래스터라이저가 고른 셰이퍼가 `TextLayoutEngine` 까지 이어지는지 본다.
 */
SW_TEST_CASE( ComplexShapingTest, LayoutPlacesShapedFormsInVisualOrder )
{
    using Util = ComplexShapingTestUtil;
    sw::FontSubsystem fontService( sw::IFontRasterizer::createDefault() );
    fontService.registerMemoryFontFile( Util::kFontVirtualPath, Util::makeFontBytes() );
    sw::FontCatalogDef catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "Shaping" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Shaping", Util::kFontVirtualPath );
    SW_REQUIRE_TRUE( fontService.initializeFromCatalog( catalog ) );

    sw::TextLayoutEngine layout{ fontService };
    sw::TextLayoutStyle  style{};
    style._fontSize           = 10.0f;
    style._paragraphDirection = sw::TextDirection::RightToLeft;
    sw::TextLayoutResult result{};
    layout.layout( "\xD8\xA8\xD8\xA8", style, 0.0f, result );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( result._listGlyph.size() ) );
#if defined( SW_TEXT_COMPLEX_SHAPING )
    SW_EXPECT_EQUAL( Util::kBehFinal, result._listGlyph[0]._glyphIndex );
    SW_EXPECT_EQUAL( Util::kBehInitial, result._listGlyph[1]._glyphIndex );
    SW_EXPECT_NEAR( 0.0f, result._listGlyph[0]._origin._x, 1e-3f );
    SW_EXPECT_NEAR( 6.0f, result._listGlyph[1]._origin._x, 1e-3f );
#else
    SW_EXPECT_EQUAL( Util::kBehIsolated, result._listGlyph[0]._glyphIndex );
    SW_EXPECT_EQUAL( Util::kBehIsolated, result._listGlyph[1]._glyphIndex );
    SW_EXPECT_NEAR( 7.0f, result._listGlyph[1]._origin._x, 1e-3f );
#endif
}
