// FontSubsystemTest — 글꼴 카탈로그 · 가족 고르기(굵기 · 가짜 굵게) · 문화권 대체 사슬 · 못 찾은 가족의 경고 한 번. 디바이스 없음(nogpu).
// 실제 글꼴 테스트(CatalogDefaultFamilyOpens)은 저장소 글꼴로만 단언한다 — 시스템 글꼴은 기계마다 달라 보지 않는다.
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/ByteRange.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/IFontRasterizer.h"
#include "Engine/Text/TextItemizer.h"
#include "Engine/Text/TextLayoutEngine.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Memory/MemoryTestAccess.h"
#include "Unit/Engine/Base/Subsystem/HeldWorkers.h"
#include "Unit/Engine/Text/FakeFontRasterizer.h"
#include "Unit/Engine/Text/FontSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestFontSubsystem )

namespace
{
    struct FontSubsystemTestUtil
    {
        static constexpr const utf8* kLatinPath  = "test/fonts/latin.ttf";
        static constexpr const utf8* kHangulPath = "test/fonts/hangul.ttf";

        /** @brief 라틴 가족(기본) · 한글 가족 둘의 카탈로그입니다. 한글 가족은 공백도 가진다. */
        static sw::FontCatalogDef makeLatinHangulCatalog()
        {
            sw::FontCatalogDef catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "Latin" );
            sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Latin", kLatinPath );
            sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Hangul", kHangulPath );
            return catalog;
        }

        static void configureLatinHangul( sw::test::FakeFontRasterizer& rasterizer )
        {
            sw::test::FakeFontFaceDesc latin{};
            latin.addRange( 0x20u, 0x7Eu );
            rasterizer.setFaceConfig( kLatinPath, latin );
            sw::test::FakeFontFaceDesc hangul{};
            hangul.addRange( 0x20u, 0x20u ).addRange( 0xAC00u, 0xD7A3u );
            rasterizer.setFaceConfig( kHangulPath, hangul );
        }
    };
} // namespace

/** @brief [FontSubsystemTest] FreeType 의 할당은 엔진 할당기를 지난다 — 라이브러리를 열면 모듈마다 블록이 세이고, 닫으면 모두 돌아온다 */
SW_TEST_CASE( FontSubsystemTest, RasterizerLibraryUsesTheEngineAllocator )
{
    if constexpr ( sw::kMemoryTagScopesEnabled )
    {
        constexpr uint64          kMinLibraryBlocks = 8; // 엔진 쪽 할당은 래스터라이저 객체 하나다
        const sw::ScopedMemoryTag memoryScope{ sw::MemoryTag::UI };
        const int64               beforeBytes = sw::Memory::getThreadLiveBytes( sw::MemoryTag::UI );
        const uint64              beforeCount = sw::MemoryTestAccess::getThreadAllocationCount();
        {
            const sw::unique_ptr<sw::IFontRasterizer> pRasterizer = sw::IFontRasterizer::createDefault();
            SW_REQUIRE_NOT_NULL( pRasterizer.get() );
            SW_EXPECT_TRUE( sw::MemoryTestAccess::getThreadAllocationCount() - beforeCount > kMinLibraryBlocks );
        }
        SW_EXPECT_EQUAL( beforeBytes, sw::Memory::getThreadLiveBytes( sw::MemoryTag::UI ) );
    }
}

/**
 * @brief [FontSubsystemTest] CJK 글꼴의 면을 열어도 파일 바이트 말고는 작게 든다 — 문자 표와 메트릭은 글자마다가 아니라 쓰는 쪽마다 자리를 잡는다
 * @details 글자마다 표 칸(8 바이트)과 글리프마다 메트릭 칸(21 바이트)을 잡으면 이 면 하나가 표만 0.4 MB 를 넘는다.
 */
SW_TEST_CASE( FontSubsystemTest, OpenedFaceKeepsSmallTables )
{
    if constexpr ( sw::kMemoryTagScopesEnabled )
    {
        constexpr int64           kMaxTableBytes = 384 * 1024;
        const sw::ScopedMemoryTag memoryScope{ sw::MemoryTag::UI };
        const sw::unique_ptr<sw::IFontRasterizer> pRasterizer = sw::IFontRasterizer::createDefault();
        SW_REQUIRE_NOT_NULL( pRasterizer.get() );
        sw::FontFaceBytes source;
        SW_REQUIRE_TRUE( sw::AssetIO::readBinaryAsset( sw::AssetID{ "engine/fonts/pretendard_regular.otf" }, sw::ByteRange::whole(), source._bytes ) );
        const int64          beforeBytes = sw::Memory::getThreadLiveBytes( sw::MemoryTag::UI );
        const sw::FontFaceID face        = pRasterizer->loadFace( std::move( source ), "pretendard_regular" );
        SW_REQUIRE_TRUE( face != sw::kInvalidFontFaceID );
        sw::GlyphMetrics metrics{};
        for ( const uint32 codepoint : { static_cast<uint32>( 'A' ), 0xAC00u, 0xD7A3u } )
        {
            const sw::optional<uint32> glyphIndex = pRasterizer->findGlyphIndex( face, codepoint );
            SW_REQUIRE_TRUE( glyphIndex.has_value() );
            SW_EXPECT_TRUE( pRasterizer->tryGetGlyphMetrics( face, *glyphIndex, metrics ) );
        }
        SW_EXPECT_TRUE( sw::Memory::getThreadLiveBytes( sw::MemoryTag::UI ) - beforeBytes < kMaxTableBytes );
    }
}

/** @brief [FontSubsystemTest] 기본 가족은 처음 쓸 때 읽는 가족일 수 없다 — 다른 가족을 읽는 동안 대신 그리는 글꼴이다 */
SW_TEST_CASE( FontSubsystemTest, DefaultFamilyMustLoadAtStartup )
{
    sw::FontCatalogDef catalog = FontSubsystemTestUtil::makeLatinHangulCatalog();
    catalog._listFamily[1]._loadPolicy = sw::FontLoadPolicy::OnDemand; // 한글 가족은 된다
    sw::ValidationContext accepted( "test" );
    catalog.validate( accepted );
    SW_EXPECT_FALSE( accepted.hasError() );

    catalog._listFamily[0]._loadPolicy = sw::FontLoadPolicy::OnDemand;
    sw::ValidationContext rejected( "test" );
    catalog.validate( rejected );
    SW_EXPECT_EQUAL( 1u, sw::ValidationContextTestAccess::countWithLogID( rejected, "FontCatalog.DefaultFamilyOnDemand" ) );
}

/** @brief [FontSubsystemTest] 엔진 카탈로그가 읽히고 기본 가족(저장소 글꼴)이 열린다 — 'A' 는 사슬에서 글리프를 찾는다 */
SW_TEST_CASE( FontSubsystemTest, CatalogDefaultFamilyOpens )
{
    sw::FontSubsystem fontService;
    SW_REQUIRE_TRUE( sw::FontSubsystemTestAccess::initialize( fontService, sw::AssetID{ sw::engine::EngineScopeUtil::getSubsystem<sw::EngineDefaultAssets>()._fontCatalog.get() } ) );
    SW_EXPECT_TRUE( fontService.isInitialized() );
    const sw::FontFallbackChain chain = fontService.getOrCreateFallbackChain( sw::FontDesc{} );
    SW_REQUIRE_TRUE( chain._faceCount >= 1 );
    sw::unordered_set<uint32> uniqueReported;
    uint32                    glyphIndex = 0;
    const sw::FontFaceID      face       = fontService.findFaceForCodepoint( chain, 'A', glyphIndex, uniqueReported );
    SW_EXPECT_NOT_EQUAL( sw::kInvalidFontFaceID, face );
    SW_EXPECT_NOT_EQUAL( 0u, glyphIndex );
}

/** @brief [FontSubsystemTest] 기동이 대체 사슬의 글꼴 파일을 모두 연다 — 굵기 · 기울기를 처음 쓰는 레이아웃이 시스템 글꼴 파일을 열지 않는다 */
SW_TEST_CASE( FontSubsystemTest, StartupOpensTheFallbackChainFiles )
{
    sw::FontSubsystem fontService;
    SW_REQUIRE_TRUE( fontService.initializeSubsystem() == sw::SubsystemInitResult::Succeeded );
    const size_t openedCount = sw::FontSubsystemTestAccess::getOpenedFileCount( fontService );
    for ( const sw::FontWeight weight : { sw::FontWeight::Regular, sw::FontWeight::SemiBold, sw::FontWeight::Bold } )
    {
        for ( const sw::FontSlant slant : { sw::FontSlant::Upright, sw::FontSlant::Italic } )
        {
            sw::FontDesc desc{};
            desc._weight = weight;
            desc._slant  = slant;
            SW_EXPECT_TRUE( fontService.getOrCreateFallbackChain( desc )._faceCount >= 1 );
        }
    }
    SW_EXPECT_EQUAL( openedCount, sw::FontSubsystemTestAccess::getOpenedFileCount( fontService ) );
}

/** @brief [FontSubsystemTest] 실제 래스터라이저의 글리프 조회는 읽어 둔 값을 다시 내도 같다 — 첫 조회와 둘째 조회의 메트릭, 없는 글자와 범위 밖 글리프 */
SW_TEST_CASE( FontSubsystemTest, RepeatedGlyphLookupsReturnTheSameValues )
{
    sw::FontSubsystem fontService;
    SW_REQUIRE_TRUE( sw::FontSubsystemTestAccess::initialize( fontService, sw::AssetID{ sw::engine::EngineScopeUtil::getSubsystem<sw::EngineDefaultAssets>()._fontCatalog.get() } ) );
    const sw::FontFallbackChain chain      = fontService.getOrCreateFallbackChain( sw::FontDesc{} );
    sw::unordered_set<uint32>   uniqueReported;
    uint32                      glyphIndex = 0;
    const sw::FontFaceID        face       = fontService.findFaceForCodepoint( chain, 'A', glyphIndex, uniqueReported );
    SW_REQUIRE_TRUE( face != sw::kInvalidFontFaceID );

    const sw::IFontRasterizer& rasterizer = fontService.getRasterizer();
    sw::GlyphMetrics           first{};
    sw::GlyphMetrics           second{};
    SW_REQUIRE_TRUE( rasterizer.tryGetGlyphMetrics( face, glyphIndex, first ) );
    SW_REQUIRE_TRUE( rasterizer.tryGetGlyphMetrics( face, glyphIndex, second ) );
    SW_EXPECT_TRUE( first._advance > 0.0f );
    SW_EXPECT_NEAR( first._advance, second._advance, 0.0f );
    SW_EXPECT_NEAR( first._size._x, second._size._x, 0.0f );
    SW_EXPECT_NEAR( first._bearing._y, second._bearing._y, 0.0f );
    SW_EXPECT_FALSE( rasterizer.findGlyphIndex( face, 0x10FFFFu ).has_value() );
    SW_EXPECT_FALSE( rasterizer.tryGetGlyphMetrics( face, 0xFFFFFFu, second ) );
}

/** @brief [FontSubsystemTest] 고른 가족에 없는 글자는 사슬의 다음 면에서 찾는다 — 한글 가족 → 라틴 기본 가족 */
SW_TEST_CASE( FontSubsystemTest, ChainFallsBackForMissingCodepoints )
{
    sw::test::FakeFontSubsystemFixture fixture;
    FontSubsystemTestUtil::configureLatinHangul( *fixture._pRasterizer );
    SW_REQUIRE_TRUE( fixture.initialize( FontSubsystemTestUtil::makeLatinHangulCatalog() ) );

    sw::FontDesc desc{};
    desc._family                  = "Hangul";
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( desc );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( chain._faceCount ) );

    sw::unordered_set<uint32> uniqueReported;
    uint32                    glyphIndex = 0;
    const sw::FontFaceID      hangulFace = fixture._fontService->findFaceForCodepoint( chain, 0xAC00u, glyphIndex, uniqueReported );
    SW_EXPECT_EQUAL( 0xAC00u, glyphIndex );
    const sw::FontFaceID latinFace = fixture._fontService->findFaceForCodepoint( chain, 'A', glyphIndex, uniqueReported );
    SW_EXPECT_EQUAL( static_cast<uint32>( 'A' ), glyphIndex );
    SW_EXPECT_EQUAL( chain._arrFace[0], hangulFace );
    SW_EXPECT_EQUAL( chain._arrFace[1], latinFace );
    SW_EXPECT_NOT_EQUAL( hangulFace, latinFace );
}

/**
 * @brief [FontSubsystemTest] 전역 대체 가족이 사슬 칸보다 많아도 마지막 칸은 기본 가족이다 — 대체의 뒤쪽만 버리고, 버렸다고 한 번 알린다
 * @details 변이: 기본 가족 몫의 칸을 남기지 않으면 고른 가족 + 대체가 칸을 다 채워 기본 가족이 빠진다. 버린 것을 알리지 않으면 그 글자가 상자로 그려질 때까지 드러나지 않는다.
 */
SW_TEST_CASE( FontSubsystemTest, DefaultFamilyKeepsLastSlotWhenFallbacksOverflow )
{
    sw::test::FakeFontSubsystemFixture fixture;
    sw::FontCatalogDef                 catalog = FontSubsystemTestUtil::makeLatinHangulCatalog();
    for ( uint32 index = 0; index < sw::FontFallbackChain::kMaxFaceCount + 1; ++index )
    {
        sw::string name( "Fallback" );
        name += static_cast<utf8>( 'A' + index );
        sw::string path( "test/fonts/" );
        path += name;
        path += ".ttf";
        sw::test::FakeFontSubsystemFixture::addFamily( catalog, name, path );
        catalog._listGlobalFallbackFamily.push_back( name );
    }
    SW_EXPECT_LOG( "Text.FontFallbackOverflow" );
    SW_REQUIRE_TRUE( fixture.initialize( catalog ) );

    sw::FontDesc latin{};
    latin._family                        = "Latin";
    const sw::FontFaceID    defaultFace = fixture._fontService->getOrCreateFallbackChain( latin )._arrFace[0];
    sw::FontDesc            hangul{};
    hangul._family                       = "Hangul";
    const sw::FontFallbackChain chain       = fixture._fontService->getOrCreateFallbackChain( hangul );
    SW_REQUIRE_EQUAL( sw::FontFallbackChain::kMaxFaceCount, static_cast<uint32>( chain._faceCount ) );
    SW_EXPECT_EQUAL( defaultFace, chain._arrFace[sw::FontFallbackChain::kMaxFaceCount - 1] );
}

/** @brief [FontSubsystemTest] 없는 가족 이름은 사슬에서 빠지고 경고는 한 번뿐이다 — 어디에도 없는 글자도 두부 + 경고 한 번 */
SW_TEST_CASE( FontSubsystemTest, MissingFamilyWarnsOnceAndIsSkipped )
{
    sw::test::FakeFontSubsystemFixture fixture;
    FontSubsystemTestUtil::configureLatinHangul( *fixture._pRasterizer );
    SW_REQUIRE_TRUE( fixture.initialize( FontSubsystemTestUtil::makeLatinHangulCatalog() ) );
    SW_EXPECT_LOG( "Text.FontFamilyMissing" ); // 없는 가족과 없는 글리프가 한 번씩 경고한다
    SW_EXPECT_LOG( "Text.GlyphMissing" );

    sw::FontDesc desc{};
    desc._family                  = "No Such Family";
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( desc );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( chain._faceCount ) ); // 기본 가족만
    SW_EXPECT_EQUAL( 1u, sw::FontSubsystemTestAccess::getWarnedOnceCount( *fixture._fontService ) );

    desc._weight = sw::FontWeight::Bold;
    (void)fixture._fontService->getOrCreateFallbackChain( desc );
    fixture._fontService->invalidateFallbackChains();
    (void)fixture._fontService->getOrCreateFallbackChain( desc );
    SW_EXPECT_EQUAL( 1u, sw::FontSubsystemTestAccess::getWarnedOnceCount( *fixture._fontService ) );

    // 부른 쪽이 이미 알린 글자는 서비스의 경고 표(잠금)에 닿지 않는다
    sw::unordered_set<uint32> alreadyReported;
    alreadyReported.insert( 0x0627u ); // 아랍 알리프 — 어느 면에도 없다
    uint32 glyphIndex = 7;
    (void)fixture._fontService->findFaceForCodepoint( chain, 0x0627u, glyphIndex, alreadyReported );
    SW_EXPECT_EQUAL( 1u, sw::FontSubsystemTestAccess::getWarnedOnceCount( *fixture._fontService ) );

    sw::unordered_set<uint32> firstCaller;
    const sw::FontFaceID      face = fixture._fontService->findFaceForCodepoint( chain, 0x0627u, glyphIndex, firstCaller );
    SW_EXPECT_EQUAL( chain._arrFace[0], face );
    SW_EXPECT_EQUAL( 0u, glyphIndex );
    sw::unordered_set<uint32> secondCaller;
    (void)fixture._fontService->findFaceForCodepoint( chain, 0x0627u, glyphIndex, secondCaller ); // 부른 쪽이 달라도 경고는 한 번이다
    SW_EXPECT_EQUAL( 2u, sw::FontSubsystemTestAccess::getWarnedOnceCount( *fixture._fontService ) );
}

/**
 * @brief [FontSubsystemTest] 카탈로그의 시스템 가족이 이 기계에 설치되지 않은 것은 경고가 아니다 — 사슬에서 빠지고 Info 한 줄이다
 * @details 현지화 대체 목록의 시스템 글꼴(Noto Sans 등)은 기계마다 설치가 달라, 없을 때마다 깨끗한 에디터 실행이 Warning 을 남겼다.
 */
SW_TEST_CASE( FontSubsystemTest, MissingSystemFallbackIsNotAWarning )
{
    sw::test::FakeFontSubsystemFixture fixture;
    FontSubsystemTestUtil::configureLatinHangul( *fixture._pRasterizer );
    sw::FontCatalogDef      catalog = FontSubsystemTestUtil::makeLatinHangulCatalog();
    sw::SystemFontFamilyDef systemFamily{};
    systemFamily._name = "Sw Not Installed Sans";
    systemFamily._listPlatformFace.push_back( sw::SystemFontFaceDef{ sw::build::kPlatformName, "SwNotInstalledSans-Regular.ttf", {}, 0 } );
    catalog._listSystemFamily.push_back( systemFamily );
    SW_REQUIRE_TRUE( fixture.initialize( catalog ) );

    // 경고가 나오면 케이스의 로그 게이트가 실패로 센다(이 케이스는 아무 id 도 적지 않는다). 카탈로그에 없는 가족의 경고는 MissingFamilyWarnsOnceAndIsSkipped 가 본다.
    sw::FontDesc desc{};
    desc._family                  = "Sw Not Installed Sans";
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( desc );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( chain._faceCount ) ); // 기본 가족만
}

/**
 * @brief [FontSubsystemTest] 기동 뒤에 처음 고른 시스템 글꼴 파일은 부른 스레드가 열지 않는다 — 워커가 읽는 동안 사슬은 기본 가족이고, 도착하면 그 면이 든다
 * @details 변이: 시스템 가족을 부른 스레드에서 열면 워커를 붙든 동안에도 사슬에 그 면이 들고 연 파일 수가 는다.
 */
SW_TEST_CASE( FontSubsystemTest, SystemFontFileIsReadOnAWorker )
{
    sw::test::FakeFontSubsystemFixture fixture;
    // 이 기계에 있는 본문 글꼴 하나를 시스템 가족으로 둔다 — 가짜 래스터라이저는 바이트의 내용을 보지 않는다
    sw::string fileName;
    for ( const sw::string_view candidate : sw::SystemFontLocator::kArrBaseCandidate )
    {
        if ( fileName.empty() && fixture._fontService->findSystemFontFile( candidate ).empty() == false )
            fileName = candidate;
    }
    SW_REQUIRE_TRUE( fileName.empty() == false );
    sw::FontCatalogDef      catalog = FontSubsystemTestUtil::makeLatinHangulCatalog();
    sw::SystemFontFamilyDef systemFamily{};
    systemFamily._name = "Sw Machine Sans";
    systemFamily._listPlatformFace.push_back( sw::SystemFontFaceDef{ sw::build::kPlatformName, fileName, {}, 0 } );
    catalog._listSystemFamily.push_back( systemFamily );
    SW_REQUIRE_TRUE( fixture.initialize( catalog ) );
    const size_t startupFileCount = sw::FontSubsystemTestAccess::getOpenedFileCount( *fixture._fontService );

    sw::FontDesc desc{};
    desc._family = "Sw Machine Sans";
    {
        const sw::test::HeldWorkers heldWorkers; // 읽기 태스크가 돌지 못한다
        const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( desc );
        SW_EXPECT_EQUAL( 1u, static_cast<uint32>( chain._faceCount ) ); // 기본 가족이 대신 그린다
        SW_EXPECT_EQUAL( SW_TRUE, chain._bLoading );
        SW_EXPECT_EQUAL( startupFileCount, sw::FontSubsystemTestAccess::getOpenedFileCount( *fixture._fontService ) );
    }
    sw::FontSubsystemTestAccess::waitPendingReads( *fixture._fontService );
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( desc );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( chain._faceCount ) );
    SW_EXPECT_EQUAL( SW_FALSE, chain._bLoading );
    SW_EXPECT_EQUAL( startupFileCount + 1, sw::FontSubsystemTestAccess::getOpenedFileCount( *fixture._fontService ) );
}

/** @brief [FontSubsystemTest] 굵기는 가장 가까운 면을 고르고, 굵은 면이 없으면 일반 면 + 가짜 굵게 · 기운 면이 없으면 가짜 기울임 */
SW_TEST_CASE( FontSubsystemTest, WeightPicksNearestFaceAndMarksFauxBold )
{
    sw::test::FakeFontSubsystemFixture fixture;
    sw::FontCatalogDef                 catalog = FontSubsystemTestUtil::makeLatinHangulCatalog();
    sw::FontFaceDef                    boldFace{};
    boldFace._path   = "test/fonts/latin_bold.ttf";
    boldFace._weight = sw::FontWeight::Bold;
    catalog._listFamily[0]._listFace.push_back( boldFace );
    SW_REQUIRE_TRUE( fixture.initialize( catalog ) );

    sw::FontDesc hangulRegular{};
    hangulRegular._family                = "Hangul";
    sw::FontDesc hangulBold              = hangulRegular;
    hangulBold._weight                   = sw::FontWeight::Bold;
    const sw::FontFallbackChain regularChain = fixture._fontService->getOrCreateFallbackChain( hangulRegular );
    const sw::FontFallbackChain boldChain    = fixture._fontService->getOrCreateFallbackChain( hangulBold );
    SW_EXPECT_EQUAL( regularChain._arrFace[0], boldChain._arrFace[0] ); // 한글 가족엔 Regular 하나
    SW_EXPECT_EQUAL( SW_FALSE, regularChain._arrFauxBold[0] );
    SW_EXPECT_EQUAL( SW_TRUE, boldChain._arrFauxBold[0] );

    sw::FontDesc latinRegular{};
    latinRegular._family                      = "Latin";
    sw::FontDesc latinSemi                    = latinRegular;
    latinSemi._weight                         = sw::FontWeight::SemiBold;
    sw::FontDesc latinItalic                  = latinRegular;
    latinItalic._slant                        = sw::FontSlant::Italic;
    const sw::FontFallbackChain latinRegularChain = fixture._fontService->getOrCreateFallbackChain( latinRegular );
    const sw::FontFallbackChain latinSemiChain    = fixture._fontService->getOrCreateFallbackChain( latinSemi );
    const sw::FontFallbackChain latinItalicChain  = fixture._fontService->getOrCreateFallbackChain( latinItalic );
    SW_EXPECT_NOT_EQUAL( latinRegularChain._arrFace[0], latinSemiChain._arrFace[0] ); // SemiBold(600) 은 Bold(700) 이 더 가깝다
    SW_EXPECT_EQUAL( SW_FALSE, latinSemiChain._arrFauxBold[0] );
    SW_EXPECT_EQUAL( latinRegularChain._arrFace[0], latinItalicChain._arrFace[0] );
    SW_EXPECT_EQUAL( SW_TRUE, latinItalicChain._arrFauxItalic[0] );
    SW_EXPECT_EQUAL( 3u, fixture._pRasterizer->getLoadCount() ); // 라틴 일반 · 라틴 굵게 · 한글 — 같은 파일은 한 번만 연다
}

/** @brief [FontSubsystemTest] 가짜 굵게는 글리프가 고른 면마다 정한다 — 굵은 면이 없는 라틴은 켜지고, 굵은 면이 있는 대체 한글은 켜지지 않는다(결함: 진짜 굵은 면을 한 번 더 굵게 그렸다) */
SW_TEST_CASE( FontSubsystemTest, FauxBoldFollowsTheFaceOfEachGlyph )
{
    sw::test::FakeFontSubsystemFixture fixture;
    FontSubsystemTestUtil::configureLatinHangul( *fixture._pRasterizer );
    sw::test::FakeFontFaceDesc hangulBold{};
    hangulBold.addRange( 0xAC00u, 0xD7A3u );
    fixture._pRasterizer->setFaceConfig( "test/fonts/hangul_bold.ttf", hangulBold );
    sw::FontCatalogDef catalog = FontSubsystemTestUtil::makeLatinHangulCatalog();
    sw::FontFaceDef    boldFace{};
    boldFace._path   = "test/fonts/hangul_bold.ttf";
    boldFace._weight = sw::FontWeight::Bold;
    catalog._listFamily[1]._listFace.push_back( boldFace );
    catalog._listGlobalFallbackFamily.push_back( "Hangul" );
    SW_REQUIRE_TRUE( fixture.initialize( catalog ) );

    sw::TextLayoutEngine layout( *fixture._fontService );
    sw::TextLayoutStyle  style{};
    style._font._weight = sw::FontWeight::Bold;
    sw::TextLayoutResult result{};
    layout.layout( "A\xEA\xB0\x80", style, layout.openFaces( style, nullptr ), 0.0f, result ); // A · 가
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( result._listGlyph.size() ) );
    SW_EXPECT_NOT_EQUAL( result._listGlyph[0]._face, result._listGlyph[1]._face );
    SW_EXPECT_EQUAL( SW_TRUE, result._listGlyph[0]._bFauxBold );
    SW_EXPECT_EQUAL( SW_FALSE, result._listGlyph[1]._bFauxBold );
}

/** @brief [FontSubsystemTest] 일본어 · 중국어 화면은 가나 · 문장부호와 한자를 한 면으로 그린다 — 문화권 목록이 기본 가족의 자리를 정한다. 적지 않은 문화권 · 따로 고른 가족은 맨 앞 그대로다 */
SW_TEST_CASE( FontSubsystemTest, CultureListPlacesTheDefaultFamily )
{
    constexpr const utf8* kDefaultPath = "test/fonts/pretendard.ttf";
    sw::LocalizationSubsystem localization;
    SW_REQUIRE_TRUE( localization.loadCultureTable( sw::AssetID{ "engine/localization/engine.cultures.xml" } ) );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "en" ) );

    sw::test::FakeFontSubsystemFixture fixture( &localization );
    sw::test::FakeFontFaceDesc         defaultConfig{};
    defaultConfig.addRange( 0x20u, 0x7Eu ).addRange( 0x3001u, 0x30FFu );
    fixture._pRasterizer->setFaceConfig( kDefaultPath, defaultConfig );
    sw::FontCatalogDef catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "Pretendard" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Pretendard", kDefaultPath );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Icons", "test/fonts/icons.ttf" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Noto Sans", "test/fonts/notosans.ttf" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Noto Sans JP", "test/fonts/notosansjp.ttf" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Noto Sans SC", "test/fonts/notosanssc.ttf" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Noto Sans TC", "test/fonts/notosanstc.ttf" );
    SW_EXPECT_LOG( "Text.FontFamilyMissing" ); // 테스트 카탈로그에 없는 문화권 대체 가족이 한 번씩 경고한다
    SW_REQUIRE_TRUE( fixture.initialize( catalog ) );

    // 영어 목록(Noto Sans …)은 기본 가족을 적지 않으므로 라틴은 기본 가족이 맡고 한자만 넘어간다.
    sw::unordered_set<uint32>   uniqueReported;
    uint32                      glyphIndex   = 0;
    const sw::FontFallbackChain englishChain = fixture._fontService->getOrCreateFallbackChain( sw::FontDesc{} );
    const sw::FontFaceID        defaultFace  = fixture._fontService->findFaceForCodepoint( englishChain, 'A', glyphIndex, uniqueReported );
    SW_EXPECT_NOT_EQUAL( defaultFace, fixture._fontService->findFaceForCodepoint( englishChain, 0x65E5u, glyphIndex, uniqueReported ) );
    for ( const utf8* pLanguage : { "ja", "zh", "zh_tw" } )
    {
        SW_REQUIRE_TRUE( localization.setCurrentLanguage( pLanguage ) );
        const sw::FontFallbackChain chain   = fixture._fontService->getOrCreateFallbackChain( sw::FontDesc{} );
        const sw::FontFaceID        ideographicFace = fixture._fontService->findFaceForCodepoint( chain, 0x65E5u, glyphIndex, uniqueReported ); // 日
        SW_EXPECT_NOT_EQUAL( defaultFace, ideographicFace );
        SW_EXPECT_EQUAL( ideographicFace, fixture._fontService->findFaceForCodepoint( chain, 0x3042u, glyphIndex, uniqueReported ) ); // あ
        SW_EXPECT_EQUAL( ideographicFace, fixture._fontService->findFaceForCodepoint( chain, 0x3002u, glyphIndex, uniqueReported ) ); // 。
    }

    sw::FontDesc icons{};
    icons._family                         = "Icons";
    const sw::FontFallbackChain iconChain = fixture._fontService->getOrCreateFallbackChain( icons );
    SW_EXPECT_NOT_EQUAL( defaultFace, iconChain._arrFace[0] );
    SW_EXPECT_EQUAL( iconChain._arrFace[0], fixture._fontService->findFaceForCodepoint( iconChain, 0xE000u, glyphIndex, uniqueReported ) );
}

/**
 * @brief [FontSubsystemTest] 스타일이 언어를 적지 않은 글은 지금 문화권으로 셰이핑하고, 적은 글은 그 언어로 한다
 * @details 변이: 배치기가 스타일의 빈 언어를 그대로 넘기면 UI 글이 `und` 로 셰이핑돼 일본어 화면의 한자가 언어별 글리프(`locl`)를 고르지 못한다.
 */
SW_TEST_CASE( FontSubsystemTest, LayoutShapesWithTheCurrentCultureLanguage )
{
    constexpr const utf8*     kShapingLanguageField = "_shapingLanguage"; ///< `TextLayoutEngine` 의 `PROPERTY( NoSave )` 칸
    sw::LocalizationSubsystem localization;
    SW_REQUIRE_TRUE( localization.loadCultureTable( sw::AssetID{ "engine/localization/engine.cultures.xml" } ) );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "ja" ) );

    sw::test::FakeFontSubsystemFixture fixture( &localization );
    FontSubsystemTestUtil::configureLatinHangul( *fixture._pRasterizer );
    const sw::FontCatalogDef catalog = FontSubsystemTestUtil::makeLatinHangulCatalog();
    SW_EXPECT_LOG( "Text.FontFamilyMissing" ); // 테스트 카탈로그에 없는 문화권 대체 가족이 한 번씩 경고한다
    SW_REQUIRE_TRUE( fixture.initialize( catalog ) );
    SW_EXPECT_EQUAL( sw::string( "ja" ), sw::FontSubsystemTestAccess::getCurrentLanguage( *fixture._fontService ) );

    sw::TextLayoutEngine layout( *fixture._fontService );
    sw::TextLayoutStyle  style{};
    sw::TextLayoutResult result{};
    layout.layout( "A", style, layout.openFaces( style, nullptr ), 0.0f, result );
    SW_EXPECT_EQUAL( sw::string( "ja" ), sw::test::ReflectedFieldRead::read<sw::string>( layout, kShapingLanguageField ) );

    style._language = "ko"; // 화면 언어와 다른 언어의 글
    layout.layout( "A", style, layout.openFaces( style, nullptr ), 0.0f, result );
    SW_EXPECT_EQUAL( sw::string( "ko" ), sw::test::ReflectedFieldRead::read<sw::string>( layout, kShapingLanguageField ) );

    // 연 사슬로 도는 배치는 사슬에 실린 언어를 쓴다 — 나눠 도는 본문이 건마다 문화권 잠금을 잡지 않는 근거다. 글꼴 서비스에 물었다면 바뀐 문화권 "ko" 가 나온다.
    style._language.clear();
    const sw::TextFaceChains japaneseChains = layout.openFaces( style, nullptr );
    SW_EXPECT_EQUAL( sw::string( "ja" ), japaneseChains.getBase()._language );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "ko" ) );
    layout.layout( "A", style, japaneseChains, 0.0f, result );
    SW_EXPECT_EQUAL( sw::string( "ja" ), sw::test::ReflectedFieldRead::read<sw::string>( layout, kShapingLanguageField ) );
}

/** @brief [FontSubsystemTest] 문화권 대체 가족이 사슬에 들어가고, 문화권을 바꾸고 사슬을 비우면 새 문화권의 가족으로 다시 만든다 */
SW_TEST_CASE( FontSubsystemTest, LanguageChangeRebuildsChain )
{
    // 사슬은 문화권 표의 대체 목록만 읽는다 — 번역 프로젝트는 필요 없다.
    sw::LocalizationSubsystem localization;
    SW_REQUIRE_TRUE( localization.loadCultureTable( sw::AssetID{ "engine/localization/engine.cultures.xml" } ) );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "ko" ) );

    // 문화권 표의 대체 가족 이름(ko: Noto Sans KR · ar: Noto Sans Arabic)을 저장소 가족으로 둔다 — 시스템 글꼴 없이 사슬만 본다.
    sw::test::FakeFontSubsystemFixture fixture( &localization );
    sw::FontCatalogDef                 catalog = FontSubsystemTestUtil::makeLatinHangulCatalog();
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Noto Sans KR", "test/fonts/notosanskr.ttf" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Noto Sans Arabic", "test/fonts/notosansarabic.ttf" );
    SW_EXPECT_LOG( "Text.FontFamilyMissing" ); // 테스트 카탈로그에 없는 문화권 대체 가족(Malgun Gothic · Noto Sans …)이 한 번씩 경고한다
    SW_REQUIRE_TRUE( fixture.initialize( catalog ) );

    const sw::FontFallbackChain koreanChain = fixture._fontService->getOrCreateFallbackChain( sw::FontDesc{} );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( koreanChain._faceCount ) ); // 기본(라틴)이 고른 가족이자 끝 — Noto Sans KR 이 사이에
    const sw::FontFaceID koreanFace = koreanChain._arrFace[1];

    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "ar" ) );
    fixture._fontService->invalidateFallbackChains();
    const sw::FontFallbackChain arabicChain = fixture._fontService->getOrCreateFallbackChain( sw::FontDesc{} );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( arabicChain._faceCount ) );
    SW_EXPECT_NOT_EQUAL( koreanFace, arabicChain._arrFace[1] );
    for ( uint32 index = 0; index < arabicChain._faceCount; ++index )
    {
        SW_EXPECT_NOT_EQUAL( koreanFace, arabicChain._arrFace[index] );
    }
}

/** @brief [FontSubsystemTest] 형식 문자(방향 · 폭 없는 이음 · 이체 선택자)는 글꼴에 글리프가 없어도 빠졌다고 알리지 않는다. 결합 부호는 보이는 글자라 알린다 */
SW_TEST_CASE( FontSubsystemTest, FormatControlsAreNotMissingGlyphs )
{
    SW_EXPECT_TRUE( sw::TextItemizer::isFormatControl( 0x202Eu ) );
    SW_EXPECT_TRUE( sw::TextItemizer::isFormatControl( 0x200Du ) );
    SW_EXPECT_TRUE( sw::TextItemizer::isFormatControl( 0xFE0Fu ) );
    SW_EXPECT_TRUE( sw::TextItemizer::isFormatControl( 0xFEFFu ) );
    SW_EXPECT_FALSE( sw::TextItemizer::isFormatControl( 0x0301u ) );
    SW_EXPECT_TRUE( sw::TextItemizer::isZeroWidth( 0x0301u ) );
    SW_EXPECT_FALSE( sw::TextItemizer::isZeroWidth( 0x0041u ) );

    sw::test::FakeFontSubsystemFixture fixture;
    FontSubsystemTestUtil::configureLatinHangul( *fixture._pRasterizer );
    SW_REQUIRE_TRUE( fixture.initialize( FontSubsystemTestUtil::makeLatinHangulCatalog() ) );
    sw::FontDesc desc{};
    desc._family                  = FontSubsystemTestUtil::makeLatinHangulCatalog()._defaultFamily;
    const sw::FontFallbackChain chain = fixture._fontService->getOrCreateFallbackChain( desc );
    sw::unordered_set<uint32> uniqueReported;
    uint32                    glyphIndex{ 0 };
    (void)fixture._fontService->findFaceForCodepoint( chain, 0x202Eu, glyphIndex, uniqueReported );
    SW_EXPECT_EQUAL( 0u, sw::FontSubsystemTestAccess::getWarnedOnceCount( *fixture._fontService ) );
}

SW_TEST_FILE_END()
