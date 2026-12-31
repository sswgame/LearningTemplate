// TextLayoutTest: 줄 바꿈(UAX #14 단순판) · 정렬 · 줄임표 · 측정. 가짜 래스터라이저: 글자 0.5 em, 공백 0.25 em, 크기 10 이면 글자 5 · 공백 2.5,
// 상승 0.8 · 하강 -0.2 라 줄 높이 10(nogpu).
#include "pch.h"

#include "Core/Container/span.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Text/TextLayoutEngine.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Text/FakeFontRasterizer.h"

SW_TEST_FILE_BEGIN( TestTextLayoutEngine )

namespace
{
    /** @brief 가짜 글꼴 시스템 + 배치기입니다. 기본 가족 "Latin"(라틴 · 한글 · 한자 · 기호 모두), 큰 가족 "Tall"(한글만, 상승 1.0). */
    struct TextLayoutTestFixture
    {
        static constexpr const utf8* kLatinPath = "test/fonts/latin.ttf";
        static constexpr const utf8* kTallPath  = "test/fonts/tall.ttf";

        sw::test::FakeFontSubsystemFixture _fonts;
        sw::TextLayoutEngine               _layout;
        uint8                              _bInitialized : 1;

        TextLayoutTestFixture()
            : _fonts{}
            , _layout{ *_fonts._fontService }
            , _bInitialized{ SW_FALSE }
        {
            sw::test::FakeFontFaceDesc tall{};
            tall.addRange( 0xAC00u, 0xD7A3u );
            tall._ascender = 1.0f;
            _fonts._pRasterizer->setFaceConfig( kTallPath, tall );
            sw::FontCatalogDef catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "Latin" );
            sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Latin", kLatinPath );
            sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Tall", kTallPath );
            _bInitialized = _fonts.initialize( catalog );
        }

        static sw::TextLayoutStyle tryMakeStyle()
        {
            sw::TextLayoutStyle style{};
            style._fontSize = 10.0f;
            return style;
        }

        /** @brief 스타일 글꼴의 연쇄를 열어 배치합니다. */
        void layoutText( sw::string_view text, const sw::TextLayoutStyle& style, float32 maxWidth, sw::TextLayoutResult& outResult )
        {
            _layout.layout( text, style, _layout.openFaces( style, nullptr ), maxWidth, outResult );
        }
    };
} // namespace

/** @brief [TextLayoutTest] 공백에서 끊고 끝 공백은 너비에서 뺀다 — "aaaa bbbb" 를 너비 30 에 두 줄 */
SW_TEST_CASE( TextLayoutTest, WrapsAtSpacesAndTrimsTrailingSpace )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    sw::TextLayoutResult result{};
    fixture.layoutText( "aaaa bbbb", TextLayoutTestFixture::tryMakeStyle(), 30.0f, result );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( result._listLine.size() ) );
    SW_EXPECT_NEAR( 20.0f, result._listLine[0]._width, 1e-4f );
    SW_EXPECT_NEAR( 20.0f, result._listLine[1]._width, 1e-4f );
    SW_EXPECT_EQUAL( 0u, result._listLine[0]._firstByte );
    SW_EXPECT_EQUAL( 5u, result._listLine[0]._byteCount );
    SW_EXPECT_EQUAL( 5u, result._listLine[1]._firstByte );
    SW_EXPECT_EQUAL( 5u, result._listLine[0]._glyphCount ); // 끝 공백 글리프는 남는다
    SW_EXPECT_NEAR( 10.0f, result._listLine[0]._height, 1e-4f );
    SW_EXPECT_NEAR( 8.0f, result._listLine[0]._baseline, 1e-4f );
    SW_EXPECT_NEAR( 18.0f, result._listLine[1]._baseline, 1e-4f );
    SW_EXPECT_NEAR( 20.0f, result._size._y, 1e-4f );
}

/** @brief [TextLayoutTest] KeepAll 은 한글 낱말을 통째로 넘기고(공백에서만), Normal 은 음절 사이에서도 끊어 줄을 채운다 — "가나 다라마" 를 너비 20 에 */
SW_TEST_CASE( TextLayoutTest, KeepAllKeepsHangulWordsWhole )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    const sw::string     text  = "\xEA\xB0\x80\xEB\x82\x98 \xEB\x8B\xA4\xEB\x9D\xBC\xEB\xA7\x88"; // "가나 다라마"
    sw::TextLayoutStyle  style = TextLayoutTestFixture::tryMakeStyle();
    sw::TextLayoutResult keepAll{};
    style._wordBreak = sw::TextWordBreak::KeepAll;
    fixture.layoutText( text, style, 20.0f, keepAll );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( keepAll._listLine.size() ) );
    SW_EXPECT_EQUAL( 7u, keepAll._listLine[0]._byteCount ); // "가나 "
    SW_EXPECT_NEAR( 10.0f, keepAll._listLine[0]._width, 1e-4f );

    sw::TextLayoutResult normal{};
    style._wordBreak = sw::TextWordBreak::Normal;
    fixture.layoutText( text, style, 20.0f, normal );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( normal._listLine.size() ) );
    SW_EXPECT_EQUAL( 10u, normal._listLine[0]._byteCount ); // "가나 다"
    SW_EXPECT_NEAR( 17.5f, normal._listLine[0]._width, 1e-4f );
}

/** @brief [TextLayoutTest] 기회가 없는 긴 낱말은 그 자리에서 끊는다 — "aaaaaaaaaa" 를 너비 20 에 넷 · 넷 · 둘 */
SW_TEST_CASE( TextLayoutTest, LongWordBreaksAnywhere )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    sw::TextLayoutResult result{};
    fixture.layoutText( "aaaaaaaaaa", TextLayoutTestFixture::tryMakeStyle(), 20.0f, result );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( result._listLine.size() ) );
    SW_EXPECT_EQUAL( 4u, result._listLine[0]._glyphCount );
    SW_EXPECT_EQUAL( 4u, result._listLine[1]._glyphCount );
    SW_EXPECT_EQUAL( 2u, result._listLine[2]._glyphCount );
}

/** @brief [TextLayoutTest] 닫는 부호는 줄 머리로 가지 않는다 — 한중일 쉼표 앞 기회는 없고, 강제로 끊을 때도 한 글자 앞으로 물린다 */
SW_TEST_CASE( TextLayoutTest, NoBreakBeforeClosingPunctuation )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    sw::TextLayoutStyle style = TextLayoutTestFixture::tryMakeStyle();
    style._wordBreak          = sw::TextWordBreak::Normal;
    // "가나다、라" 너비 17.5 — 다 뒤(、 앞)는 기회가 아니므로 나 뒤에서 끊는다.
    sw::TextLayoutResult cjk{};
    fixture.layoutText( "\xEA\xB0\x80\xEB\x82\x98\xEB\x8B\xA4\xE3\x80\x81\xEB\x9D\xBC", style, 17.5f, cjk );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( cjk._listLine.size() ) );
    SW_EXPECT_EQUAL( 2u, cjk._listLine[0]._glyphCount );
    SW_EXPECT_EQUAL( 6u, cjk._listLine[1]._firstByte );

    // "aaa, bbb" 너비 17.5 — 기회가 없어 강제로 끊지만 쉼표 앞이 아니라 한 글자 앞에서.
    sw::TextLayoutResult latin{};
    fixture.layoutText( "aaa, bbb", TextLayoutTestFixture::tryMakeStyle(), 17.5f, latin );
    SW_REQUIRE_TRUE( latin._listLine.size() >= 2 );
    SW_EXPECT_EQUAL( 2u, latin._listLine[0]._glyphCount );
    SW_EXPECT_EQUAL( 2u, latin._listLine[1]._firstByte );
}

/** @brief [TextLayoutTest] \n 은 반드시 끊는다 — 줄 바꿈을 끈(_bWrap = false) 글에서도 */
SW_TEST_CASE( TextLayoutTest, MandatoryNewline )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    sw::TextLayoutStyle style = TextLayoutTestFixture::tryMakeStyle();
    style._bWrap              = false;
    sw::TextLayoutResult result{};
    fixture.layoutText( "a\nb", style, 0.0f, result );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( result._listLine.size() ) );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( result._listGlyph.size() ) ); // 줄 바꿈 문자는 그리지 않는다
    SW_EXPECT_NEAR( 5.0f, result._listLine[0]._width, 1e-4f );
    SW_EXPECT_EQUAL( 2u, result._listLine[1]._firstByte );
    SW_EXPECT_NEAR( 0.0f, result._listGlyph[1]._origin._x, 1e-4f );
}

/** @brief [TextLayoutTest] 줄임표 — 줄 수를 넘으면 마지막 줄 끝을 "…" 가 들어갈 만큼 빼고 붙인다 */
SW_TEST_CASE( TextLayoutTest, EllipsisTruncatesLastLine )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    sw::TextLayoutStyle style = TextLayoutTestFixture::tryMakeStyle();
    style._maxLines           = 1;
    style._overflow           = sw::TextOverflow::Ellipsis;
    sw::TextLayoutResult result{};
    fixture.layoutText( "aaaaaaaa", style, 20.0f, result );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( result._listLine.size() ) );
    SW_EXPECT_EQUAL( SW_TRUE, result._bTruncated );
    SW_REQUIRE_TRUE( result._listGlyph.size() <= 4 && result._listGlyph.empty() == false );
    SW_EXPECT_EQUAL( 0x2026u, result._listGlyph.back()._glyphIndex ); // 가짜는 글리프 번호 = 코드 포인트
    SW_EXPECT_TRUE( result._listLine[0]._width <= 20.0f + 1e-4f );

    style._overflow = sw::TextOverflow::Clip;
    fixture.layoutText( "aaaaaaaa", style, 20.0f, result );
    SW_EXPECT_EQUAL( SW_TRUE, result._bTruncated );
    SW_EXPECT_EQUAL( 4u, static_cast<uint32>( result._listGlyph.size() ) );
}

/** @brief [TextLayoutTest] 정렬 — 너비 40 에 "aa"(10) 의 첫 원점이 가운데 15, 끝 30 */
SW_TEST_CASE( TextLayoutTest, AlignmentCenterAndEnd )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    sw::TextLayoutStyle  style = TextLayoutTestFixture::tryMakeStyle();
    sw::TextLayoutResult result{};
    style._alignment = sw::TextAlignment::Center;
    fixture.layoutText( "aa", style, 40.0f, result );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( result._listGlyph.size() ) );
    SW_EXPECT_NEAR( 15.0f, result._listGlyph[0]._origin._x, 1e-4f );
    style._alignment = sw::TextAlignment::End;
    fixture.layoutText( "aa", style, 40.0f, result );
    SW_EXPECT_NEAR( 30.0f, result._listGlyph[0]._origin._x, 1e-4f );
    style._alignment = sw::TextAlignment::Start;
    fixture.layoutText( "aa", style, 40.0f, result );
    SW_EXPECT_NEAR( 0.0f, result._listGlyph[0]._origin._x, 1e-4f );
}

/** @brief [TextLayoutTest] 면이 섞인 줄의 높이는 큰 쪽 메트릭이다 — 라틴(상승 0.8) + 큰 한글 면(상승 1.0) 줄은 12, 라틴만은 10 */
SW_TEST_CASE( TextLayoutTest, MixedFaceLineUsesTallestMetrics )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    sw::TextLayoutStyle style = TextLayoutTestFixture::tryMakeStyle();
    style._font._family       = "Tall"; // 사슬 = [Tall(한글만), Latin]
    sw::TextLayoutResult latinOnly{};
    fixture.layoutText( "ab", style, 0.0f, latinOnly );
    sw::TextLayoutResult mixed{};
    fixture.layoutText( "a\xEA\xB0\x80", style, 0.0f, mixed ); // "a가"
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( mixed._listLine.size() ) );
    SW_EXPECT_NEAR( 12.0f, mixed._listLine[0]._height, 1e-4f );
    SW_EXPECT_NEAR( 10.0f, mixed._listLine[0]._baseline, 1e-4f );
    SW_EXPECT_NOT_EQUAL( mixed._listGlyph[0]._face, mixed._listGlyph[1]._face );

    style._font._family = "Latin";
    fixture.layoutText( "ab", style, 0.0f, latinOnly );
    SW_EXPECT_NEAR( 10.0f, latinOnly._listLine[0]._height, 1e-4f );
}

/** @brief [TextLayoutTest] 연 연쇄를 받은 배치는 스타일로 연쇄를 다시 찾지 않는다 — 나눠 도는 배치 본문이 글꼴 서비스의 표 · 문화권 잠금에 닿지 않는 근거 */
SW_TEST_CASE( TextLayoutTest, OpenedChainLayoutDoesNotLookUpTheStyle )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    const utf8* const   pMixed = "a\xEA\xB0\x80"; // "a가"
    sw::TextLayoutStyle style  = TextLayoutTestFixture::tryMakeStyle();
    style._font._family        = "Tall"; // 사슬 = [Tall(한글만), Latin]
    const sw::TextFaceChains tallChains = fixture._layout.openFaces( style, nullptr );
    SW_REQUIRE_TRUE( tallChains.getBase()._faceCount >= 2 );

    sw::TextLayoutResult byChain{};
    fixture._layout.layout( pMixed, style, tallChains, 0.0f, byChain );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( byChain._listGlyph.size() ) );
    SW_EXPECT_NOT_EQUAL( byChain._listGlyph[0]._face, byChain._listGlyph[1]._face );
    SW_EXPECT_NEAR( 12.0f, byChain._listLine[0]._height, 1e-4f );

    // 스타일은 Latin 인데 받은 연쇄는 Tall 의 것이다 — 스타일로 다시 찾았다면 두 글자 모두 Latin 면이라 줄 높이가 10 이다.
    style._font._family = "Latin";
    sw::TextLayoutResult mismatched{};
    fixture._layout.layout( pMixed, style, tallChains, 0.0f, mismatched );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( mismatched._listLine.size() ) );
    SW_EXPECT_NEAR( 12.0f, mismatched._listLine[0]._height, 1e-4f );

    // 리치 텍스트 구간도 받은 연쇄를 쓴다 — 굵게 칸에 Tall 의 것을 넣으면, 굵은 "가" 가 (Latin 에도 있는데) Tall 면에서 나온다.
    sw::RichTextParseResult parsed{};
    sw::RichTextParseResult::parse( "a[b]\xEA\xB0\x80[/b]", parsed );
    sw::TextFaceChains swapped                      = fixture._layout.openFaces( style, &parsed._listSpan );
    swapped._arrChain[sw::TextFaceChains::kBoldBit] = tallChains.getBase();
    sw::TextLayoutResult rich{};
    fixture._layout.layout( parsed._plainText, style, swapped, 0.0f, rich, &parsed._listSpan );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( rich._listGlyph.size() ) );
    SW_EXPECT_EQUAL( swapped.getBase()._arrFace[0], rich._listGlyph[0]._face );
    SW_EXPECT_EQUAL( tallChains.getBase()._arrFace[0], rich._listGlyph[1]._face );

    // 빈 연쇄(초기화 전의 서비스가 준다)는 아무것도 내지 않는다.
    sw::TextLayoutResult empty{};
    fixture._layout.layout( pMixed, style, sw::TextFaceChains{}, 0.0f, empty );
    SW_EXPECT_TRUE( empty._listGlyph.empty() );
}

/**
 * @brief [TextLayoutTest] 연 연쇄로 나눠 돈 배치는 한 배치기로 차례로 돈 것과 같다 — 리치 텍스트 구간 · 커닝 · 어느 면에도 없는 글자 · 줄 바꿈 · 줄임표
 * @details 배치기는 작업 칸마다 하나(`UIPaintPass::prepareText` 와 같다)이고 글꼴 서비스 · 래스터라이저는 함께 읽는다.
 */
SW_TEST_CASE( TextLayoutTest, ParallelLayoutMatchesSerialLayout )
{
    SW_REQUIRE_TRUE( sw::engine::EngineScopeUtil::isEveryEngineSubsystemBound() ); // 아니면 둘 다 직렬이라 늘 같다
    sw::test::FakeFontSubsystemFixture fonts;
    sw::test::FakeFontFaceDesc         latin{};
    latin.addRange( 0x20u, 0x7Eu );
    fonts._pRasterizer->setFaceConfig( "test/fonts/latin.ttf", latin );
    fonts._pRasterizer->setFaceConfig( "test/fonts/latin_bold.ttf", latin );
    sw::test::FakeFontFaceDesc hangul{};
    hangul.addRange( 0xAC00u, 0xD7A3u );
    fonts._pRasterizer->setFaceConfig( "test/fonts/hangul.ttf", hangul );
    fonts._pRasterizer->setKerning( 'A', 'V', -0.1f );
    fonts._pRasterizer->setKerning( 'V', 'A', -0.05f );
    sw::FontCatalogDef catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "Latin" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Latin", "test/fonts/latin.ttf" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Hangul", "test/fonts/hangul.ttf" );
    sw::FontFaceDef boldFace{};
    boldFace._path   = "test/fonts/latin_bold.ttf";
    boldFace._weight = sw::FontWeight::Bold;
    catalog._listFamily[0]._listFace.push_back( boldFace );
    catalog._listGlobalFallbackFamily.push_back( "Hangul" );
    SW_REQUIRE_TRUE( fonts.initialize( catalog ) );
    SW_EXPECT_LOG( "Text.GlyphMissing" ); // U+4E00 은 어느 면에도 없다

    constexpr uint32      kRequestCount = 96;
    constexpr const utf8* kArrMarkup[]  = {
        "[b]AVAVAV[/b] [i]VAVAVA[/i] plain AV",
        "AVAV [color=#ff0000]\xEA\xB0\x80\xEB\x82\x98[/color] [b][i]VA[/i][/b] AVAV",
        "AV VA \xE4\xB8\x80 AVAV [size=2]AV[/size] VAVA",
    };
    struct Request
    {
        sw::RichTextParseResult _parsed{};
        sw::TextLayoutStyle     _style{};
        sw::TextFaceChains      _chains{};
        float32                 _maxWidth{ 0.0f };
        sw::TextLayoutResult    _serial{};
        sw::TextLayoutResult    _parallel{};
    };
    sw::TextLayoutEngine serialEngine( *fonts._fontService );
    sw::vector<Request>  listRequest( kRequestCount );
    for ( uint32 index = 0; index < kRequestCount; ++index )
    {
        Request& request = listRequest[index];
        sw::RichTextParseResult::parse( kArrMarkup[index % 3], request._parsed );
        request._style    = TextLayoutTestFixture::tryMakeStyle();
        request._maxWidth = index % 2 == 0 ? 0.0f : 40.0f;
        if ( index % 5 == 0 )
        {
            request._style._maxLines = 1;
            request._style._overflow = sw::TextOverflow::Ellipsis;
        }
        request._chains = serialEngine.openFaces( request._style, &request._parsed._listSpan );
        serialEngine.layout( request._parsed._plainText, request._style, request._chains, request._maxWidth, request._serial, &request._parsed._listSpan );
    }
    // 구간의 연쇄가 실제로 쓰였다 — 첫 글의 첫 글자는 굵은 면이다.
    SW_REQUIRE_TRUE( listRequest[0]._serial._listGlyph.empty() == false );
    SW_EXPECT_NOT_EQUAL( listRequest[0]._chains.getBase()._arrFace[0], listRequest[0]._serial._listGlyph[0]._face );

    sw::vector<sw::unique_ptr<sw::TextLayoutEngine>> listEngine;
    for ( uint32 slot = 0; slot < sw::EngineThreadAccess::getParallelScratchSlotCount(); ++slot )
    {
        listEngine.push_back( sw::make_unique<sw::TextLayoutEngine>( *fonts._fontService ) );
    }
    const sw::unique_ptr<sw::TextLayoutEngine>* const pArrEngine = listEngine.data();
    sw::EngineThreadAccess::parallelFor( sw::span<Request>( listRequest ), sw::ParallelSchedule::serialBelow( 1 ), [pArrEngine]( uint32 /*index*/, Request& request )
    {
        sw::TextLayoutEngine& engine = *pArrEngine[sw::EngineThreadAccess::getParallelScratchSlot()];
        engine.layout( request._parsed._plainText, request._style, request._chains, request._maxWidth, request._parallel, &request._parsed._listSpan );
    } );

    for ( const Request& request : listRequest )
    {
        const sw::TextLayoutResult& serial   = request._serial;
        const sw::TextLayoutResult& parallel = request._parallel;
        SW_REQUIRE_EQUAL( serial._listGlyph.size(), parallel._listGlyph.size() );
        SW_REQUIRE_EQUAL( serial._listLine.size(), parallel._listLine.size() );
        SW_EXPECT_EQUAL( serial._bTruncated, parallel._bTruncated );
        SW_EXPECT_NEAR( serial._size._x, parallel._size._x, 0.0f );
        SW_EXPECT_NEAR( serial._size._y, parallel._size._y, 0.0f );
        for ( size_t index = 0; index < serial._listGlyph.size(); ++index )
        {
            const sw::TextLayoutResult::LaidOutGlyph& expected = serial._listGlyph[index];
            const sw::TextLayoutResult::LaidOutGlyph& actual   = parallel._listGlyph[index];
            SW_EXPECT_EQUAL( expected._face, actual._face );
            SW_EXPECT_EQUAL( expected._glyphIndex, actual._glyphIndex );
            SW_EXPECT_EQUAL( expected._cluster, actual._cluster );
            SW_EXPECT_EQUAL( expected._colorRGBA, actual._colorRGBA );
            SW_EXPECT_EQUAL( expected._bFauxBold, actual._bFauxBold );
            SW_EXPECT_EQUAL( expected._bFauxItalic, actual._bFauxItalic );
            SW_EXPECT_NEAR( expected._fontSize, actual._fontSize, 0.0f );
            SW_EXPECT_NEAR( expected._origin._x, actual._origin._x, 0.0f );
            SW_EXPECT_NEAR( expected._origin._y, actual._origin._y, 0.0f );
        }
        for ( size_t index = 0; index < serial._listLine.size(); ++index )
        {
            SW_EXPECT_EQUAL( serial._listLine[index]._glyphCount, parallel._listLine[index]._glyphCount );
            SW_EXPECT_EQUAL( serial._listLine[index]._firstByte, parallel._listLine[index]._firstByte );
            SW_EXPECT_NEAR( serial._listLine[index]._width, parallel._listLine[index]._width, 0.0f );
        }
    }
}

/** @brief [TextLayoutTest] 측정은 배치의 크기와 같다 — 캐시 적중 뒤에도, 너비가 달라지면 다시 측정한다 */
SW_TEST_CASE( TextLayoutTest, MeasureMatchesLayoutSize )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    const sw::TextLayoutStyle style = TextLayoutTestFixture::tryMakeStyle();
    sw::TextLayoutResult      result{};
    fixture.layoutText( "aaaa bbbb cc", style, 30.0f, result );
    const sw::float2 first  = fixture._layout.measure( "aaaa bbbb cc", style, 30.0f );
    const sw::float2 cached = fixture._layout.measure( "aaaa bbbb cc", style, 30.0f );
    SW_EXPECT_NEAR( result._size._x, first._x, 1e-4f );
    SW_EXPECT_NEAR( result._size._y, first._y, 1e-4f );
    SW_EXPECT_NEAR( first._x, cached._x, 1e-4f );
    SW_EXPECT_NEAR( first._y, cached._y, 1e-4f );
    const sw::float2 wide = fixture._layout.measure( "aaaa bbbb cc", style, 0.0f );
    SW_EXPECT_NEAR( 10.0f, wide._y, 1e-4f ); // 한 줄
    SW_EXPECT_NEAR( 0.0f, fixture._layout.measure( "", style, 30.0f )._x, 1e-4f );
}

/**
 * @brief [TextLayoutTest] 글리프 원점이 펜 진행을 따른다 — 글자 0.5 em · 공백 0.25 em · 자간(em)이 글리프마다 더해지고, 줄을 넘기면 새 줄의 원점이 0 에서 다시 시작한다
 * @details 글자 크기 10 에 자간 0.1 em 이면 글자 6 · 공백 3.5 이다. 배치 단계 분리(0cd29b8e5) 전후로 자간이 달라지지 않는다는 보증이다.
 */
SW_TEST_CASE( TextLayoutTest, GlyphOriginsFollowThePenAdvance )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    sw::TextLayoutStyle  style = TextLayoutTestFixture::tryMakeStyle();
    sw::TextLayoutResult plain{};
    fixture.layoutText( "a b", style, 0.0f, plain );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( plain._listGlyph.size() ) );
    SW_EXPECT_NEAR( 0.0f, plain._listGlyph[0]._origin._x, 1e-4f );
    SW_EXPECT_NEAR( 5.0f, plain._listGlyph[1]._origin._x, 1e-4f );
    SW_EXPECT_NEAR( 7.5f, plain._listGlyph[2]._origin._x, 1e-4f );

    style._letterSpacing = 0.1f;
    sw::TextLayoutResult spaced{};
    fixture.layoutText( "a b", style, 0.0f, spaced );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( spaced._listGlyph.size() ) );
    SW_EXPECT_NEAR( 0.0f, spaced._listGlyph[0]._origin._x, 1e-4f );
    SW_EXPECT_NEAR( 6.0f, spaced._listGlyph[1]._origin._x, 1e-4f );
    SW_EXPECT_NEAR( 9.5f, spaced._listGlyph[2]._origin._x, 1e-4f );

    style._letterSpacing = 0.0f;
    sw::TextLayoutResult wrapped{};
    fixture.layoutText( "aaaa bbbb", style, 30.0f, wrapped );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( wrapped._listLine.size() ) );
    const sw::TextLayoutResult::LaidOutLine& second = wrapped._listLine[1];
    SW_REQUIRE_EQUAL( 4u, second._glyphCount );
    for ( uint32 index = 0; index < second._glyphCount; ++index )
    {
        SW_EXPECT_NEAR( 5.0f * static_cast<float32>( index ), wrapped._listGlyph[second._firstGlyph + index]._origin._x, 1e-4f );
    }
}

/** @brief [TextLayoutTest] 셰이퍼의 위치 조정은 y 위가 + 다 — 글자 원점은 기준선(8)에서 그만큼 올라간다(화면 y 는 아래가 +) */
SW_TEST_CASE( TextLayoutTest, ShapedOffsetRaisesGlyphAboveBaseline )
{
    TextLayoutTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._bInitialized );
    fixture._fonts._pRasterizer->setShapingOffset( sw::float2{ 0.1f, 0.2f } );
    sw::TextLayoutResult result{};
    fixture.layoutText( "a", TextLayoutTestFixture::tryMakeStyle(), 0.0f, result );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( result._listGlyph.size() ) );
    SW_EXPECT_NEAR( 1.0f, result._listGlyph[0]._origin._x, 1e-4f );
    SW_EXPECT_NEAR( 6.0f, result._listGlyph[0]._origin._y, 1e-4f );
}

SW_TEST_FILE_END()
