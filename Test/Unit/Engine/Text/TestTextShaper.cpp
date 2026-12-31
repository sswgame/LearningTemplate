// TextShaperTest — 단순 셰이퍼(cmap + 커닝 · 클러스터 = 바이트 위치)와 런 나누기(면 · 방향). 가짜 래스터라이저(nogpu).
#include "pch.h"

#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"

#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/ITextShaper.h"
#include "Engine/Text/TextItemizer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Text/FakeFontRasterizer.h"
#include "Unit/Engine/Text/ITextShaperTestAccess.h"

SW_TEST_FILE_BEGIN( TestTextShaper )

namespace
{
    struct TextShaperTestUtil
    {
        static constexpr const utf8* kLatinPath  = "test/fonts/latin.ttf";
        static constexpr const utf8* kHangulPath = "test/fonts/hangul.ttf";
        static constexpr const utf8* kAllPath    = "test/fonts/all.ttf";

        /** @brief 모든 코드 포인트를 가진 가족 하나("All")의 카탈로그로 시작합니다. */
        [[nodiscard]] static bool initializeAllCoverage( sw::test::FakeFontSubsystemFixture& fixture )
        {
            sw::FontCatalogDef catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "All" );
            sw::test::FakeFontSubsystemFixture::addFamily( catalog, "All", kAllPath );
            return fixture.initialize( catalog );
        }

        /** @brief 라틴(고른 가족) · 한글(기본 가족) 카탈로그로 시작합니다. 둘 다 공백을 가진다. */
        [[nodiscard]] static bool initializeLatinHangul( sw::test::FakeFontSubsystemFixture& fixture )
        {
            sw::test::FakeFontFaceDesc latin{};
            latin.addRange( 0x20u, 0x7Eu );
            fixture._pRasterizer->setFaceConfig( kLatinPath, latin );
            sw::test::FakeFontFaceDesc hangul{};
            hangul.addRange( 0x20u, 0x20u ).addRange( 0xAC00u, 0xD7A3u );
            fixture._pRasterizer->setFaceConfig( kHangulPath, hangul );
            sw::FontCatalogDef catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "Hangul" );
            sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Latin", kLatinPath );
            sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Hangul", kHangulPath );
            return fixture.initialize( catalog );
        }

        static sw::string_view runText( const sw::ShapingRun& run ) { return run._text; }
    };
} // namespace

/** @brief [TextShaperTest] 클러스터는 원문 바이트 위치다 — "A가B" 는 0 · 1 · 4, 런의 시작 바이트를 더한다 */
SW_TEST_CASE( TextShaperTest, ClustersAreByteOffsets )
{
    sw::test::FakeFontSubsystemFixture fixture;
    SW_REQUIRE_TRUE( TextShaperTestUtil::initializeAllCoverage( fixture ) );
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( sw::FontDesc{} );

    const sw::unique_ptr<sw::ITextShaper> shaper = sw::ITextShaperTestAccess::createSimple();
    sw::vector<sw::ShapedGlyph>           listGlyph;
    sw::ShapingRun                        run{};
    run._text = "A\xEA\xB0\x80"
                "B"; // "A가B"
    run._face = chain._arrFace[0];
    shaper->shape( fixture._fontService->getRasterizer(), run, listGlyph );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( listGlyph.size() ) );
    SW_EXPECT_EQUAL( 0u, listGlyph[0]._cluster );
    SW_EXPECT_EQUAL( 1u, listGlyph[1]._cluster );
    SW_EXPECT_EQUAL( 4u, listGlyph[2]._cluster );
    SW_EXPECT_EQUAL( 0xAC00u, listGlyph[1]._codepoint );

    run._byteOffset = 10;
    listGlyph.clear();
    shaper->shape( fixture._fontService->getRasterizer(), run, listGlyph );
    SW_EXPECT_EQUAL( 14u, listGlyph[2]._cluster );
}

/**
 * @brief [TextShaperTest] 이 빌드의 셰이퍼(`ITextShaper::createDefault`)가 있다 — 기본 빌드는 단순 셰이퍼와 같은 결과다
 * @details 복합 문자 빌드(`SW_ENABLE_COMPLEX_TEXT`)는 실제 폰트 바이트가 있어야 셰이핑하므로 가짜 래스터라이저로는 비교하지 않는다.
 */
SW_TEST_CASE( TextShaperTest, DefaultShaperIsChosenByTheBuild )
{
    const sw::unique_ptr<sw::ITextShaper> pShaper = sw::ITextShaper::createDefault();
    SW_REQUIRE_NOT_NULL( pShaper.get() );
#if !defined( SW_TEXT_COMPLEX_SHAPING )
    sw::test::FakeFontSubsystemFixture fixture;
    SW_REQUIRE_TRUE( TextShaperTestUtil::initializeAllCoverage( fixture ) );
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( sw::FontDesc{} );
    sw::ShapingRun          run{};
    run._text = "AB";
    run._face = chain._arrFace[0];
    sw::vector<sw::ShapedGlyph> listDefault;
    sw::vector<sw::ShapedGlyph> listSimple;
    pShaper->shape( fixture._fontService->getRasterizer(), run, listDefault );
    sw::ITextShaperTestAccess::createSimple()->shape( fixture._fontService->getRasterizer(), run, listSimple );
    SW_REQUIRE_EQUAL( listSimple.size(), listDefault.size() );
    SW_EXPECT_EQUAL( listSimple[1]._glyphIndex, listDefault[1]._glyphIndex );
#endif
}

/** @brief [TextShaperTest] 커닝은 앞 글리프의 전진에 더한다 — ('A','V') = -0.1 이면 첫 전진 0.4 · 결합 분음은 글리프를 내지 않는다 */
SW_TEST_CASE( TextShaperTest, KerningAddsToPreviousAdvance )
{
    sw::test::FakeFontSubsystemFixture fixture;
    SW_REQUIRE_TRUE( TextShaperTestUtil::initializeAllCoverage( fixture ) );
    fixture._pRasterizer->setKerning( 'A', 'V', -0.1f );
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( sw::FontDesc{} );

    const sw::unique_ptr<sw::ITextShaper> shaper = sw::ITextShaperTestAccess::createSimple();
    sw::vector<sw::ShapedGlyph>           listGlyph;
    sw::ShapingRun                        run{};
    run._text = "AV\xCC\x81"; // "AV" + U+0301(결합 예음)
    run._face = chain._arrFace[0];
    shaper->shape( fixture._fontService->getRasterizer(), run, listGlyph );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listGlyph.size() ) );
    SW_EXPECT_NEAR( 0.4f, listGlyph[0]._advance, 1e-5f );
    SW_EXPECT_NEAR( sw::test::FakeFontRasterizer::kGlyphAdvance, listGlyph[1]._advance, 1e-5f );
}

/** @brief [TextShaperTest] RTL 런의 커닝은 눈에 보이는 쌍(지금, 앞)으로 지금 글리프의 전진에 더한다 — 배치가 뒤집으면 지금 글리프가 왼쪽이다 */
SW_TEST_CASE( TextShaperTest, RightToLeftRunKernsVisualPair )
{
    sw::test::FakeFontSubsystemFixture fixture;
    SW_REQUIRE_TRUE( TextShaperTestUtil::initializeAllCoverage( fixture ) );
    fixture._pRasterizer->setKerning( 0x05D1u, 0x05D0u, -0.1f ); // 눈에 보이는 (ב, א)
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( sw::FontDesc{} );

    const sw::unique_ptr<sw::ITextShaper> shaper = sw::ITextShaperTestAccess::createSimple();
    sw::vector<sw::ShapedGlyph>           listGlyph;
    sw::ShapingRun                        run{};
    run._text      = "\xD7\x90\xD7\x91"; // 논리 "אב" — 눈에는 "בא"
    run._face      = chain._arrFace[0];
    run._direction = sw::TextDirection::RightToLeft;
    shaper->shape( fixture._fontService->getRasterizer(), run, listGlyph );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listGlyph.size() ) );
    SW_EXPECT_NEAR( sw::test::FakeFontRasterizer::kGlyphAdvance, listGlyph[0]._advance, 1e-5f );
    SW_EXPECT_NEAR( 0.4f, listGlyph[1]._advance, 1e-5f );
}

/** @brief [TextShaperTest] 커닝 쌍은 처음 볼 때만 래스터라이저에 묻고(면 잠금), 커닝 표가 없는 면에는 묻지 않는다 — 다시 셰이핑한 결과는 같다 */
SW_TEST_CASE( TextShaperTest, KerningPairIsQueriedOnce )
{
    sw::test::FakeFontSubsystemFixture fixture;
    SW_REQUIRE_TRUE( TextShaperTestUtil::initializeAllCoverage( fixture ) );
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( sw::FontDesc{} );

    const sw::unique_ptr<sw::ITextShaper> shaper = sw::ITextShaperTestAccess::createSimple();
    sw::ShapingRun                        run{};
    run._text = "AVAVAV"; // 쌍은 (A, V) · (V, A) 둘
    run._face = chain._arrFace[0];
    sw::vector<sw::ShapedGlyph> listNoTable;
    shaper->shape( fixture._fontService->getRasterizer(), run, listNoTable );
    SW_EXPECT_EQUAL( 0u, fixture._pRasterizer->getKerningQueryCount() );

    fixture._pRasterizer->setKerning( 'A', 'V', -0.1f );
    sw::vector<sw::ShapedGlyph> listFirst;
    sw::vector<sw::ShapedGlyph> listSecond;
    shaper->shape( fixture._fontService->getRasterizer(), run, listFirst );
    SW_EXPECT_EQUAL( 2u, fixture._pRasterizer->getKerningQueryCount() );
    shaper->shape( fixture._fontService->getRasterizer(), run, listSecond );
    SW_EXPECT_EQUAL( 2u, fixture._pRasterizer->getKerningQueryCount() );

    SW_REQUIRE_EQUAL( 6u, static_cast<uint32>( listSecond.size() ) );
    SW_EXPECT_NEAR( 0.4f, listSecond[0]._advance, 1e-5f );
    for ( uint32 index = 0; index < 6u; ++index )
    {
        SW_EXPECT_NEAR( listFirst[index]._advance, listSecond[index]._advance, 0.0f );
    }
}

/** @brief [TextShaperTest] 면이 바뀌는 곳에서 런을 끊고, 공백(중립)은 앞 런에 붙는다 — "Hi 안녕 OK" 는 셋 */
SW_TEST_CASE( TextShaperTest, ItemizerSplitsOnFaceCoverage )
{
    sw::test::FakeFontSubsystemFixture fixture;
    SW_REQUIRE_TRUE( TextShaperTestUtil::initializeLatinHangul( fixture ) );
    sw::FontDesc desc{};
    desc._family                  = "Latin";
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( desc );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( chain._faceCount ) );

    const sw::string           text = "Hi \xEC\x95\x88\xEB\x85\x95 OK"; // "Hi 안녕 OK"
    sw::vector<sw::ShapingRun> listRun;
    sw::unordered_set<uint32>  uniqueReported;
    sw::TextItemizer::itemize( *fixture._fontService, chain, text, listRun, uniqueReported );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( listRun.size() ) );
    SW_EXPECT_TRUE( TextShaperTestUtil::runText( listRun[0] ) == "Hi " );
    SW_EXPECT_TRUE( TextShaperTestUtil::runText( listRun[1] ) == "\xEC\x95\x88\xEB\x85\x95 " );
    SW_EXPECT_TRUE( TextShaperTestUtil::runText( listRun[2] ) == "OK" );
    SW_EXPECT_EQUAL( chain._arrFace[0], listRun[0]._face );
    SW_EXPECT_EQUAL( chain._arrFace[1], listRun[1]._face );
    SW_EXPECT_EQUAL( chain._arrFace[0], listRun[2]._face );
    SW_EXPECT_EQUAL( 3u, listRun[1]._byteOffset );
}

/** @brief [TextShaperTest] 강한 RTL 문자에서 방향이 바뀌고, 숫자 · 공백은 앞 런에 붙는다 — "abc שלום 12" 는 둘, 둘째가 RTL */
SW_TEST_CASE( TextShaperTest, ItemizerMarksRightToLeftRuns )
{
    sw::test::FakeFontSubsystemFixture fixture;
    SW_REQUIRE_TRUE( TextShaperTestUtil::initializeAllCoverage( fixture ) );
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( sw::FontDesc{} );

    const sw::string           text = "abc \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D 12"; // "abc שלום 12"
    sw::vector<sw::ShapingRun> listRun;
    sw::unordered_set<uint32>  uniqueReported;
    sw::TextItemizer::itemize( *fixture._fontService, chain, text, listRun, uniqueReported );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listRun.size() ) );
    SW_EXPECT_TRUE( listRun[0]._direction == sw::TextDirection::LeftToRight );
    SW_EXPECT_TRUE( listRun[1]._direction == sw::TextDirection::RightToLeft );
    SW_EXPECT_TRUE( TextShaperTestUtil::runText( listRun[0] ) == "abc " );
    SW_EXPECT_EQUAL( 4u, listRun[1]._byteOffset );
    SW_EXPECT_EQUAL( static_cast<uint32>( text.size() ) - 4u, static_cast<uint32>( listRun[1]._text.size() ) );
    SW_EXPECT_TRUE( sw::TextItemizer::isStrongRightToLeft( 0x05D0u ) );
    SW_EXPECT_FALSE( sw::TextItemizer::isStrongRightToLeft( 0x0661u ) ); // 아랍 숫자는 약하다
}

SW_TEST_FILE_END()
