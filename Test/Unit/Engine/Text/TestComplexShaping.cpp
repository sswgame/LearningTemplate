// ComplexShapingTest — 실제 글꼴 바이트(아랍어 연결형 모양을 GSUB 로 가진 작은 테스트 글꼴, `ShapingTestFontBytes.h`)로 FreeType 래스터라이저와 셰이퍼를 돌린다. 가짜 래스터라이저에는 바이트가 없어 다른 텍스트 테스트는 단순 셰이퍼를 쓴다.
// 복합 문자 빌드(`SW_ENABLE_COMPLEX_TEXT`)는 연결형 모양이 골라지고, 기본 빌드는 모양 바꾸기 없이 독립형이 나온다 — 두 판의 기대값을 한 테스트에 나란히 적는다(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/IFontRasterizer.h"
#include "Engine/Text/ITextShaper.h"
#include "Engine/Text/TextLayoutEngine.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Serialization/ByteWriterTestAccess.h"
#include "Unit/Engine/Text/FakeFontRasterizer.h"
#include "Unit/Engine/Text/FontSubsystemTestAccess.h"
#include "Unit/Engine/Text/ShapingTestFontBytes.h"

SW_TEST_FILE_BEGIN( TestComplexShaping )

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

        /**
         * @brief 면 둘의 컬렉션(.ttc)입니다. 면 0 은 표가 하나도 없는 빈 면(모든 글자가 글리프 0)이고, 면 1 이 테스트 글꼴이다.
         * @details TTC 머리는 `ttcf` · 판 1.0 · 면 수 · 면마다 표 디렉터리 위치다. 표 레코드의 위치는 파일 머리 기준이라 테스트 글꼴 앞에 붙인 길이를 더한다.
         *          출처: https://learn.microsoft.com/en-us/typography/opentype/spec/otff#collections
         */
        static sw::vector<uint8> makeCollectionBytes()
        {
            using sw::ByteOrder;
            constexpr uint32 kCollectionTag   = sw::ByteOrderCodec::makeFourCC( "ttcf" );
            constexpr uint32 kVersionOne      = 0x00010000u;                // TTC 판 1.0 · sfnt 판 1.0(TrueType 윤곽) 둘 다 이 값이다
            constexpr uint32 kFaceCount       = 2;
            constexpr uint32 kHeaderSize      = 12 + 4 * kFaceCount;        // 태그 · 판 · 면 수 + 면 위치들
            constexpr uint32 kOffsetTableSize = 12;                         // sfnt 판 · 표 수 · 검색 칸 셋
            constexpr uint32 kSearchFieldSize = 6;                          // searchRange · entrySelector · rangeShift
            constexpr uint32 kFontOffset      = kHeaderSize + kOffsetTableSize;

            sw::vector<uint8> bytes;
            sw::ByteWriter    writer( bytes );
            writer.writeUint32<ByteOrder::Little>( kCollectionTag ); // FourCC 는 낮은 바이트가 첫 글자다
            writer.writeUint32<ByteOrder::Big>( kVersionOne );
            writer.writeUint32<ByteOrder::Big>( kFaceCount );
            writer.writeUint32<ByteOrder::Big>( kHeaderSize );
            writer.writeUint32<ByteOrder::Big>( kFontOffset );
            writer.writeUint32<ByteOrder::Big>( kVersionOne ); // 빈 면: 표 수 · 검색 칸이 모두 0
            writer.writeUint64<ByteOrder::Big>( 0 );

            const sw::vector<uint8> font = makeFontBytes();
            sw::ByteReader          reader( font.data(), font.size() );
            writer.writeUint32<ByteOrder::Big>( reader.readUint32<ByteOrder::Big>() ); // sfnt 판
            const uint16 tableCount = reader.readUint16<ByteOrder::Big>();
            sw::ByteWriterTestAccess::writeUint16<ByteOrder::Big>( writer, tableCount );
            writer.writeBytes( reader.readView( kSearchFieldSize ), kSearchFieldSize );
            for ( uint16 table = 0; table < tableCount; ++table )
            {
                writer.writeUint32<ByteOrder::Big>( reader.readUint32<ByteOrder::Big>() ); // 태그
                writer.writeUint32<ByteOrder::Big>( reader.readUint32<ByteOrder::Big>() ); // 체크섬
                writer.writeUint32<ByteOrder::Big>( reader.readUint32<ByteOrder::Big>() + kFontOffset );
                writer.writeUint32<ByteOrder::Big>( reader.readUint32<ByteOrder::Big>() ); // 길이
            }
            const size_t restCount = reader.getRemainingByteCount();
            writer.writeBytes( reader.readView( restCount ), restCount );
            return bytes;
        }

        /** @brief 글꼴을 연 FreeType 래스터라이저와 면 번호를 내고, 그 래스터라이저의 셰이퍼로 @p text 한 런을 셰이핑합니다. */
        static bool shapeRun( sw::string_view text, sw::TextDirection direction, sw::vector<sw::ShapedGlyph>& outListGlyph )
        {
            return shapeRunInFace( makeFontBytes(), 0, text, direction, outListGlyph );
        }

        /** @brief @p fontBytes 의 면 @p faceIndex 를 열어 `shapeRun` 처럼 셰이핑합니다. */
        static bool shapeRunInFace( sw::vector<uint8> fontBytes, uint32 faceIndex, sw::string_view text, sw::TextDirection direction, sw::vector<sw::ShapedGlyph>& outListGlyph )
        {
            const sw::unique_ptr<sw::IFontRasterizer> rasterizer = sw::IFontRasterizer::createDefault();
            if ( rasterizer == nullptr )
                return false;
            const sw::FontFaceID face = rasterizer->loadFace( sw::FontFaceBytes{ std::move( fontBytes ), sw::MappedFile{}, faceIndex }, kFontVirtualPath );
            if ( face == sw::kInvalidFontFaceID )
                return false;
            const sw::unique_ptr<sw::ITextShaper> shaper = rasterizer->createShaper();
            sw::ShapingRun                        run{};
            run._text      = text;
            run._face      = face;
            run._direction = direction;
            run._language  = "ar";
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
    sw::FontSubsystemTestAccess::registerMemoryFontFile( fontService, Util::kFontVirtualPath, Util::makeFontBytes() );
    sw::FontCatalogDef catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "Shaping" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Shaping", Util::kFontVirtualPath );
    SW_REQUIRE_TRUE( sw::FontSubsystemTestAccess::initializeFromCatalog( fontService, catalog ) );

    sw::TextLayoutEngine layout{ fontService };
    sw::TextLayoutStyle  style{};
    style._fontSize           = 10.0f;
    style._paragraphDirection = sw::TextDirection::RightToLeft;
    sw::TextLayoutResult result{};
    layout.layout( "\xD8\xA8\xD8\xA8", style, layout.openFaces( style, nullptr ), 0.0f, result );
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

/**
 * @brief [ComplexShapingTest] 컬렉션(.ttc)의 면 1 을 열면 셰이퍼도 면 1 의 글리프 번호를 낸다 — 낱글자 바는 어느 빌드든 독립형(1)이고 전진 0.7 이다
 * @details 면 0 은 표가 없는 빈 면이다. 변이: 셰이퍼가 면 번호를 버리고 면 0 을 열면(`hb_face_create( blob, 0 )`) 글리프 0 · 전진 0 이 나와 진다.
 */
SW_TEST_CASE( ComplexShapingTest, CollectionFaceIndexReachesTheShaper )
{
    sw::vector<sw::ShapedGlyph> listGlyph;
    SW_REQUIRE_TRUE_MSG( ComplexShapingTestUtil::shapeRunInFace( ComplexShapingTestUtil::makeCollectionBytes(), 1, "\xD8\xA8", sw::TextDirection::RightToLeft, listGlyph ),
                         "collection face 1 did not open" );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listGlyph.size() ) );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehIsolated, listGlyph[0]._glyphIndex );
    SW_EXPECT_NEAR( 0.7f, listGlyph[0]._advance, 1e-4f );
}

/**
 * @brief [ComplexShapingTest] 한 런에 라틴 글자가 먼저 와도 뒤의 아랍 글자는 아랍 문자 체계로 셰이핑된다 — "aبب" 의 바 둘은 어두 · 어말형(복합 문자 빌드)
 * @details 결과는 논리 순서이고 클러스터는 0 · 1 · 3 이다. 변이: 런의 첫 강한 글자로 문자 체계를 하나만 정하면 라틴이 되어 바 둘이 잇지 않고 독립형이 된다.
 *          언어는 런이 준 "ar" 이다(기계 로캘을 읽지 않는다).
 */
SW_TEST_CASE( ComplexShapingTest, MixedScriptRunShapesEachScriptOnItsOwn )
{
    sw::vector<sw::ShapedGlyph> listGlyph;
    SW_REQUIRE_TRUE_MSG( ComplexShapingTestUtil::shapeRun( "a\xD8\xA8\xD8\xA8", sw::TextDirection::RightToLeft, listGlyph ), "test font did not open" );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( listGlyph.size() ) );
    SW_EXPECT_EQUAL( 0u, listGlyph[0]._cluster );
    SW_EXPECT_EQUAL( 1u, listGlyph[1]._cluster );
    SW_EXPECT_EQUAL( 3u, listGlyph[2]._cluster );
#if defined( SW_TEXT_COMPLEX_SHAPING )
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehInitial, listGlyph[1]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehFinal, listGlyph[2]._glyphIndex );
#else
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehIsolated, listGlyph[1]._glyphIndex );
    SW_EXPECT_EQUAL( ComplexShapingTestUtil::kBehIsolated, listGlyph[2]._glyphIndex );
#endif
}

/**
 * @brief [ComplexShapingTest] 결함: FreeType SDF 가 인자의 거리 폭(`SDFRasterParams::_spreadPx`)을 버리고 시작 때 건 기본값만 써서, 폭 2 로 푸는 Wayland 글 그리기가 3 배 번졌다
 *        — 폭을 바꾸면 비트맵 테두리가 그만큼 넓어진다(FreeType `sdf` 는 폭만큼 둘레를 덧댄다)
 */
SW_TEST_CASE( ComplexShapingTest, SDFSpreadFollowsRasterParams )
{
    const sw::unique_ptr<sw::IFontRasterizer> rasterizer = sw::IFontRasterizer::createDefault();
    SW_REQUIRE_NOT_NULL( rasterizer.get() );
    const sw::FontFaceID face = rasterizer->loadFace( sw::FontFaceBytes{ ComplexShapingTestUtil::makeFontBytes() }, ComplexShapingTestUtil::kFontVirtualPath );
    SW_REQUIRE_TRUE( face != sw::kInvalidFontFaceID );
    sw::SDFRasterParams params{};
    params._pixelSize = 32;
    params._spreadPx  = 2;
    sw::SDFGlyphBitmap narrow{};
    SW_REQUIRE_TRUE( rasterizer->rasterizeSDF( face, ComplexShapingTestUtil::kBehIsolated, params, narrow ) );
    params._spreadPx = 8;
    sw::SDFGlyphBitmap wide{};
    SW_REQUIRE_TRUE( rasterizer->rasterizeSDF( face, ComplexShapingTestUtil::kBehIsolated, params, wide ) );
    SW_EXPECT_TRUE( narrow._width > 0u );
    SW_EXPECT_TRUE( wide._width > narrow._width );
    SW_EXPECT_TRUE( wide._height > narrow._height );
}

/** @brief [ComplexShapingTest] 떼어 낸 윤곽은 면과 무관하다 — 같은 면에서 여럿을 떼어 두고 워커에서 함께 구워도 하나씩 구운 것과 바이트가 같다(SDF · MSDF) */
SW_TEST_CASE( ComplexShapingTest, DetachedOutlinesRasterizeInParallel )
{
    struct PendingOutline
    {
        sw::unique_ptr<sw::IGlyphOutline> _outline{};
        sw::SDFGlyphBitmap                _bitmap{};
        bool                              _bRasterized{ false };
    };
    constexpr uint32                          kRepeatCount = 16;
    const sw::unique_ptr<sw::IFontRasterizer> rasterizer   = sw::IFontRasterizer::createDefault();
    SW_REQUIRE_NOT_NULL( rasterizer.get() );
    const sw::FontFaceID face = rasterizer->loadFace( sw::FontFaceBytes{ ComplexShapingTestUtil::makeFontBytes() }, ComplexShapingTestUtil::kFontVirtualPath );
    SW_REQUIRE_TRUE( face != sw::kInvalidFontFaceID );
    const sw::SDFRasterParams params{};
    for ( const sw::GlyphFieldType type : { sw::GlyphFieldType::Sdf, sw::GlyphFieldType::MSDF } )
    {
        sw::vector<sw::SDFGlyphBitmap> listExpected;
        for ( uint32 glyphIndex = ComplexShapingTestUtil::kBehIsolated; glyphIndex <= ComplexShapingTestUtil::kAlefFinal; ++glyphIndex )
        {
            const sw::unique_ptr<sw::IGlyphOutline> outline = rasterizer->loadOutline( face, glyphIndex, type, params );
            SW_REQUIRE_NOT_NULL( outline.get() );
            listExpected.emplace_back();
            SW_REQUIRE_TRUE( outline->rasterize( listExpected.back() ) );
            SW_EXPECT_TRUE( listExpected.back()._width > 0u );
        }
        sw::vector<PendingOutline> listPending;
        listPending.resize( listExpected.size() * kRepeatCount );
        for ( size_t index = 0; index < listPending.size(); ++index )
        {
            listPending[index]._outline = rasterizer->loadOutline( face, ComplexShapingTestUtil::kBehIsolated + static_cast<uint32>( index % listExpected.size() ), type, params );
            SW_REQUIRE_NOT_NULL( listPending[index]._outline.get() );
        }
        sw::EngineThreadAccess::parallelFor( sw::span<PendingOutline>( listPending ), sw::ParallelSchedule::serialBelow( 0 ), []( uint32 /*index*/, PendingOutline& pending )
        { pending._bRasterized = pending._outline->rasterize( pending._bitmap ); } );
        for ( size_t index = 0; index < listPending.size(); ++index )
        {
            const sw::SDFGlyphBitmap& expected = listExpected[index % listExpected.size()];
            const sw::SDFGlyphBitmap& bitmap   = listPending[index]._bitmap;
            SW_REQUIRE_TRUE( listPending[index]._bRasterized );
            SW_EXPECT_EQUAL( expected._width, bitmap._width );
            SW_EXPECT_EQUAL( expected._height, bitmap._height );
            SW_EXPECT_EQUAL( expected._advancePx, bitmap._advancePx );
            SW_EXPECT_TRUE( expected._bytes == bitmap._bytes );
        }
    }
}

SW_TEST_FILE_END()
