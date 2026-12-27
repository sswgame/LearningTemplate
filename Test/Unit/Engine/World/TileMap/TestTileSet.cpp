// TileSetTest — 타일셋(.tileset.xml): 규칙 타일의 이웃 해석 · 애니메이션 타일 · 맵의 타일 레이어 왕복 · 읽기 오류. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/TileMap/TileMapData.h"
#include "Engine/World/TileMap/TileSetAsset.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestTileSet )

namespace
{
    /**
     * @brief 4 × 4 아틀라스 타일셋 — 땅(규칙 타일: 외톨이 0, 위가 비면 1, 기본 5), 물(애니메이션 12..15, 4 fps), 풀(그냥 타일 3).
     * @details 규칙은 앞에서부터 맞는다 — 외톨이가 "위가 빔" 보다 먼저라야 위도 빈 외톨이 칸이 외톨이 모습을 받는다.
     */
    constexpr const utf8* kTileSetXML = "<TileSet atlas=\"dev/engine/textures/test/quadrants.dds\" columns=\"4\" rows=\"4\" tileSize=\"1\">"
                                        "  <RuleTile name=\"ground\" cell=\"5\" solid=\"true\">"
                                        "    <Rule pattern=\".x. x.x .x.\" cell=\"0\"/>"
                                        "    <Rule pattern=\".x. ... ...\" cell=\"1\"/>"
                                        "  </RuleTile>"
                                        "  <Tile name=\"water\" frames=\"12 13 14 15\" fps=\"4\" navCost=\"40\"/>"
                                        "  <Tile name=\"grass\" cell=\"3\" navCost=\"5\"/>"
                                        "</TileSet>";

    /** @brief 칸 하나의 모습이 보이는 아틀라스 칸입니다(빈 칸은 비어 있다). */
    sw::optional<int32> displayedCell( const sw::TileSetAsset& tileSet, const sw::vector<uint16>& listBrushIndex, int32 width, int32 height, int32 x, int32 y,
                                       float32 seconds )
    {
        const sw::TileVisual* pVisual = tileSet.resolveVisual( listBrushIndex, width, height, x, y );
        return ( pVisual != nullptr ) ? pVisual->computeCellAt( sw::Duration::fromSeconds( seconds ) ) : sw::nullopt;
    }
} // namespace

/**
 * @brief [TileSetTest] fps 는 상한(`TileVisual::kMaxFramesPerSecond`) 안만 읽고, 오래 돈 시각에서도 프레임 번호가 정확하다
 * @details 음성 대조: 상한이 `kMaxFloat` 면 큰 fps 를 받고 시각 × fps 가 inf 가 되어 정수 캐스트가 미정의다. 시각이 float32 누적이면 10 만 초 뒤 0.25 초 경계가 밀린다.
 */
SW_TEST_CASE( TileSetTest, AnimationFrameRateIsCappedAndLongPlayStaysOnFrame )
{
    sw::TileSetAsset tooFast;
    SW_EXPECT_LOG( "TileSet.Invalid" );
    SW_EXPECT_FALSE( tooFast.loadFromDetachedText( "<TileSet atlas=\"dev/engine/textures/test/quadrants.dds\" columns=\"4\" rows=\"4\" tileSize=\"1\">"
                                                   "  <Tile name=\"water\" frames=\"12 13\" fps=\"1e30\"/>"
                                                   "</TileSet>",
                                                   "<test>" ) );

    sw::TileVisual visual;
    visual._listFrameCell   = { 12, 13, 14, 15 };
    visual._framesPerSecond = 1.0e30f; // 코드로 채운 모습도 상한에서 자른다
    SW_EXPECT_TRUE( visual.computeCellAt( sw::Duration::fromSeconds( 100000 ) ).has_value() );

    visual._framesPerSecond = 4.0f;
    sw::Duration elapsed    = sw::Duration::fromSeconds( 100000 );
    elapsed += sw::Duration::fromMilliseconds( 250 );
    SW_EXPECT_EQUAL( 13, visual.computeCellAt( elapsed ) );
    SW_EXPECT_EQUAL( 12, visual.computeCellAt( elapsed - sw::Duration::fromNanoseconds( 1 ) ) );
}

/**
 * @brief [TileSetTest] 규칙 타일은 이웃에 따라 첫 번째로 맞는 규칙의 모습을 고르고, 이웃을 칠하면 모습이 따라 바뀐다
 * @details 유니티 RuleTile 의 This/NotThis · Godot terrain 과 같다. 맵(4 × 3):
 *          행 0 `. . . .` / 행 1 `G G G .` / 행 2 `G G G W`. (1, 1) 은 위가 비어 "위가 빔"(1), (1, 2) 는 위가 땅이라 기본(5). (1, 0) 에 땅을 칠하면
 *          (1, 1) 이 기본(5)이 되고 새 칸은 왼 · 오 · 위가 비고 아래만 땅이라 외톨이 규칙(위 · 왼 · 오 · 아래가 모두 비어야 함)이 안 맞아 "위가 빔"(1)이다.
 */
SW_TEST_CASE( TileSetTest, RuleTilesResolveByNeighborsAndFollowPainting )
{
    sw::TileSetAsset tileSet;
    SW_REQUIRE_TRUE( tileSet.loadFromDetachedText( kTileSetXML, "<test>" ) );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( tileSet.getBrushes().size() ) );
    const uint16 ground = static_cast<uint16>( tileSet.findBrush( sw::hashed_string( "ground" ) ).value() + 1u );
    const uint16 water  = static_cast<uint16>( tileSet.findBrush( sw::hashed_string( "water" ) ).value() + 1u );
    SW_REQUIRE_TRUE( ground > 0 && water > 0 );

    constexpr int32    kWidth  = 4;
    constexpr int32    kHeight = 3;
    sw::vector<uint16> listCell   = { 0, 0, 0, 0, ground, ground, ground, 0, ground, ground, ground, water };
    SW_EXPECT_FALSE( displayedCell( tileSet, listCell, kWidth, kHeight, 0, 0, 0.0f ).has_value() );
    SW_EXPECT_EQUAL( 1, displayedCell( tileSet, listCell, kWidth, kHeight, 1, 1, 0.0f ) );
    SW_EXPECT_EQUAL( 5, displayedCell( tileSet, listCell, kWidth, kHeight, 1, 2, 0.0f ) );

    listCell[1] = ground; // (1, 0)
    SW_EXPECT_EQUAL( 5, displayedCell( tileSet, listCell, kWidth, kHeight, 1, 1, 0.0f ) );
    SW_EXPECT_EQUAL( 1, displayedCell( tileSet, listCell, kWidth, kHeight, 1, 0, 0.0f ) );

    // 사방이 빈 땅 한 칸은 외톨이(0)다 — 앞 규칙이 먼저 맞는다.
    sw::vector<uint16> listLonely = { 0, 0, 0, 0, ground, 0, 0, 0, 0 };
    SW_EXPECT_EQUAL( 0, displayedCell( tileSet, listLonely, 3, 3, 1, 1, 0.0f ) );

    // 애니메이션 타일: 4 fps 로 12 → 13 → … 이고 한 바퀴(1 초) 뒤 다시 12.
    SW_EXPECT_EQUAL( 12, displayedCell( tileSet, listCell, kWidth, kHeight, 3, 2, 0.0f ) );
    SW_EXPECT_EQUAL( 13, displayedCell( tileSet, listCell, kWidth, kHeight, 3, 2, 0.26f ) );
    SW_EXPECT_EQUAL( 15, displayedCell( tileSet, listCell, kWidth, kHeight, 3, 2, 0.76f ) );
    SW_EXPECT_EQUAL( 12, displayedCell( tileSet, listCell, kWidth, kHeight, 3, 2, 1.01f ) );

    // UV 사각형은 4 × 4 아틀라스의 칸이다(행 우선).
    const sw::float4 uv = tileSet.computeCellUVRect( 6 );
    SW_EXPECT_NEAR( 0.5f, uv._x, 1e-6 );
    SW_EXPECT_NEAR( 0.25f, uv._y, 1e-6 );
    SW_EXPECT_NEAR( 0.25f, uv._z, 1e-6 );
}

/**
 * @brief [TileSetTest] 맵의 타일 레이어는 브러시 이름(팔레트)으로 왕복하고, 타일셋의 순서가 바뀌어도 같은 브러시를 가리키며, 타일 레이어가 없는 맵은 예전 바이트 그대로다
 */
SW_TEST_CASE( TileSetTest, TileLayerRoundTripsByBrushName )
{
    sw::TileMapData map;
    SW_REQUIRE_TRUE( map.resetTiles( 3, 2 ) );
    const sw::string withoutLayer = map.toXML();
    SW_EXPECT_TRUE( withoutLayer.find( "tileLayer" ) == sw::string::npos );

    map._tileSetPath = "engine/tilesets/test.tileset.xml";
    SW_EXPECT_TRUE( map.setTileBrush( 0, 1, "ground" ) );
    SW_EXPECT_TRUE( map.setTileBrush( 2, 1, "water" ) );
    SW_EXPECT_TRUE( map.setTileBrush( 1, 1, "ground" ) );
    SW_EXPECT_FALSE( map.setTileBrush( 3, 0, "ground" ) ); // 맵 밖
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( map._listPaletteName.size() ) );

    sw::TileMapData reread;
    SW_REQUIRE_TRUE( reread.loadFromDetachedText( map.toXML() ) );
    SW_EXPECT_EQUAL( sw::string( "engine/tilesets/test.tileset.xml" ), reread._tileSetPath );
    SW_EXPECT_TRUE( reread.getTileBrushName( 0, 1 ) == "ground" );
    SW_EXPECT_TRUE( reread.getTileBrushName( 2, 1 ) == "water" );
    SW_EXPECT_TRUE( reread.getTileBrushName( 0, 0 ).empty() );

    // 타일셋 브러시 번호로 옮긴다 — 맵의 팔레트 순서(ground, water)와 타일셋 순서(ground, water, grass)가 달라도 이름이 같으면 같다.
    sw::TileSetAsset tileSet;
    SW_REQUIRE_TRUE( tileSet.loadFromDetachedText( kTileSetXML, "<test>" ) );
    sw::vector<uint16> listBrushIndex;
    SW_EXPECT_TRUE( reread.mapTileCells( tileSet, listBrushIndex ) );
    SW_REQUIRE_EQUAL( 6u, static_cast<uint32>( listBrushIndex.size() ) );
    SW_EXPECT_EQUAL( static_cast<uint16>( tileSet.findBrush( sw::hashed_string( "water" ) ).value() + 1u ), listBrushIndex[5] );

    // 타일셋에 없는 이름은 데이터 오류다(그 칸은 빈다).
    SW_EXPECT_TRUE( reread.setTileBrush( 0, 0, "lava" ) );
    SW_EXPECT_FALSE( reread.mapTileCells( tileSet, listBrushIndex ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( listBrushIndex[0] ) );
}

namespace
{
    /** @brief 틀린 타일셋 한 줄과 그 읽기가 남길 로그 id 입니다. */
    struct BadTileSet
    {
        const utf8* _pXML;
        const utf8* _pExpectedID;
    };

    const BadTileSet kArrBadTileSet[] = {
        {                                                        "<TileSet columns=\"2\" rows=\"2\"><Tile name=\"a\" cell=\"4\"/></TileSet>",        "TileSet.Invalid"}, // 아틀라스 밖 칸
        {                           "<TileSet columns=\"2\" rows=\"2\"><Tile name=\"a\" cell=\"0\"/><Tile name=\"a\" cell=\"1\"/></TileSet>",        "TileSet.Invalid"}, // 같은 이름 둘
        {                                          "<TileSet columns=\"2\" rows=\"2\"><Tile name=\"a\" cell=\"0\" color=\"red\"/></TileSet>", "XMLFields.UnknownField"}, // 모르는 속성
        {                                                      "<TileSet columns=\"2\" rows=\"2\"><Sprite name=\"a\" cell=\"0\"/></TileSet>",     "Xml.UnknownElement"}, // 모르는 요소
        {         "<TileSet columns=\"2\" rows=\"2\"><RuleTile name=\"a\" cell=\"0\"><Rule pattern=\"oo\" cell=\"1\"/></RuleTile></TileSet>",        "TileSet.Invalid"}, // 아홉 글자가 아닌 패턴
        {"<TileSet columns=\"2\" rows=\"2\"><RuleTile name=\"a\" cell=\"0\"><Rule pattern=\"... .z. ...\" cell=\"1\"/></RuleTile></TileSet>",        "TileSet.Invalid"}, // 모르는 패턴 글자
        {                                                    "<TileSet columns=\"2\" rows=\"2\"><RuleTile name=\"a\" cell=\"0\"/></TileSet>",        "TileSet.Invalid"}, // 규칙 없는 규칙 타일
        {                                                    "<TileSet columns=\"2\" rows=\"2\"><Tile name=\"a\" frames=\"0 1\"/></TileSet>",        "TileSet.Invalid"}, // fps 없는 애니메이션
        {                                                                   "<TileSet columns=\"2\" rows=\"2\"><Tile name=\"a\"/></TileSet>",        "TileSet.Invalid"}, // 모습 없음
    };

    /** @brief 틀린 타일 레이어 한 줄과, 본문 칸 읽기가 덧붙여 남기는 로그 id 입니다(없으면 nullptr). */
    struct BadTileLayer
    {
        const utf8* _pXML;
        const utf8* _pValueLogID;
    };

    const BadTileLayer kArrBadTileLayer[] = {
        {  "<TileMap width=\"2\" height=\"1\"><tileLayer tileSet=\"game/test/t.tileset.xml\"><palette><b name=\"a\"/></palette><cells>1</cells></tileLayer></TileMap>",                     nullptr}, // 칸 수가 맞지 않다
        {"<TileMap width=\"2\" height=\"1\"><tileLayer tileSet=\"game/test/t.tileset.xml\"><palette><b name=\"a\"/></palette><cells>1 2</cells></tileLayer></TileMap>",                     nullptr}, // 팔레트 밖 번호
        {                        "<TileMap width=\"2\" height=\"1\"><tileLayer tileSet=\"game/test/t.tileset.xml\"><palette/><cells>0 a</cells></tileLayer></TileMap>", "XMLFields.ValueUnreadable"}, // 숫자가 아니다
    };
} // namespace

/**
 * @brief [TileSetTest] 틀린 타일셋은 읽기 오류다 — 모르는 요소 · 속성, 같은 이름 둘, 아틀라스 밖 칸, 아홉 글자가 아닌 패턴, 규칙 없는 규칙 타일, fps 없는 애니메이션
 */
SW_TEST_CASE_EACH( TileSetTest, MalformedTileSetIsALoadError, kArrBadTileSet )
{
    SW_EXPECT_LOG( param._pExpectedID );
    sw::TileSetAsset tileSet;
    SW_EXPECT_FALSE_MSG( tileSet.loadFromDetachedText( param._pXML, "<bad>" ), param._pXML );
}

/**
 * @brief [TileSetTest] 칸 수가 맞지 않는 타일 레이어 · 팔레트 밖 번호 · 숫자가 아닌 칸은 맵째 읽기 오류다
 */
SW_TEST_CASE_EACH( TileSetTest, MalformedTileLayerIsALoadError, kArrBadTileLayer )
{
    SW_EXPECT_LOG( "TileMap.InvalidTileLayer" );
    if ( param._pValueLogID != nullptr )
        SW_EXPECT_LOG( param._pValueLogID );
    sw::TileMapData map;
    SW_EXPECT_FALSE_MSG( map.loadFromDetachedText( param._pXML ), param._pXML );
}

/**
 * @brief [TileSetTest] 같은 경로는 공유 캐시의 같은 객체이고, 다시 읽으면 쥔 쪽은 옛 타일셋을 지키며 다시 받은 쪽은 새 타일셋을 받는지 검증
 * @details 맵이 칸마다 지은 브러시 번호가 제자리에서 바뀐 브러시 목록과 어긋나지 않게 떼어 낸다(공유 캐시는 늘 떼어 낸다) — 렌더러는 다시 읽은 횟수를 보고 새 객체로 다시 짓는다.
 */
SW_TEST_CASE( TileSetTest, SharedCacheGivesOneObjectAndReloadDetaches )
{
    const sw::test::ScopedScratchDomain domain;
    const sw::string                    id = sw::test::ScopedScratchDomain::makeID( "ground.tileset.xml" ).str();
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "ground.tileset.xml" ), kTileSetXML ).has_value() );

    const sw::shared_ptr<const sw::TileSetAsset> pHeld  = sw::SharedAssetCache<sw::TileSetAsset>::acquire( id ).snapshot();
    const sw::shared_ptr<const sw::TileSetAsset> pAgain = sw::SharedAssetCache<sw::TileSetAsset>::acquire( id ).snapshot();
    SW_REQUIRE_TRUE( pHeld != nullptr );
    SW_EXPECT_TRUE( pHeld.get() == pAgain.get() );
    SW_EXPECT_NEAR( 1.0f, pHeld->getTileSize(), 0.0001f );

    sw::string   changed = kTileSetXML;
    const size_t at      = changed.find( "tileSize=\"1\"" );
    SW_REQUIRE_TRUE( at != sw::string::npos );
    changed.replace( at, sw::string_view( "tileSize=\"1\"" ).size(), "tileSize=\"2\"" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "ground.tileset.xml" ), changed ).has_value() );
    SW_REQUIRE_TRUE( sw::SharedAssetCache<sw::TileSetAsset>::reloadShared( id ) );
    SW_EXPECT_NEAR( 1.0f, pHeld->getTileSize(), 0.0001f ); // 쥔 쪽은 옛 객체 그대로(Detach)

    const sw::shared_ptr<const sw::TileSetAsset> pFresh = sw::SharedAssetCache<sw::TileSetAsset>::acquire( id ).snapshot();
    SW_REQUIRE_TRUE( pFresh != nullptr );
    SW_EXPECT_TRUE( pFresh.get() != pHeld.get() );
    SW_EXPECT_NEAR( 2.0f, pFresh->getTileSize(), 0.0001f );
}

/**
 * @brief [TileSetTest] 내용을 글로 쓰고 다시 읽으면 같은 타일셋이다 — 에디터가 저장한 파일을 런타임이 같은 브러시 · 규칙 · 모습으로 읽는다
 * @details 쓰기(`TileSetContent::saveToString`)는 읽기의 짝이다. 기본값 칸(navCost 1 · solid 거짓 · outside empty)은 적지 않아도 같은 값으로 읽힌다.
 */
SW_TEST_CASE( TileSetTest, ContentRoundTripsThroughText )
{
    sw::TileSetAsset original;
    SW_REQUIRE_TRUE( original.loadFromDetachedText( kTileSetXML, "<test>" ) );
    const sw::string text = original.getContent().saveToString();
    sw::TileSetAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromDetachedText( text, "<saved>" ) );

    const sw::TileSetContent& before = original.getContent();
    const sw::TileSetContent& after  = reread.getContent();
    SW_EXPECT_TRUE( before._atlasPath == after._atlasPath );
    SW_EXPECT_EQUAL( before._columnCount, after._columnCount );
    SW_EXPECT_EQUAL( before._rowCount, after._rowCount );
    SW_REQUIRE_EQUAL( static_cast<uint32>( before._listBrush.size() ), static_cast<uint32>( after._listBrush.size() ) );
    for ( size_t brushIndex = 0; brushIndex < before._listBrush.size(); ++brushIndex )
    {
        const sw::TileBrush& a = before._listBrush[brushIndex];
        const sw::TileBrush& b = after._listBrush[brushIndex];
        SW_EXPECT_TRUE( a._name == b._name );
        SW_EXPECT_TRUE( a._defaultVisual._listFrameCell == b._defaultVisual._listFrameCell );
        SW_EXPECT_NEAR( a._defaultVisual._framesPerSecond, b._defaultVisual._framesPerSecond, 1e-6 );
        SW_EXPECT_EQUAL( a._navCost, b._navCost );
        SW_EXPECT_EQUAL( a._bSolid, b._bSolid );
        SW_EXPECT_EQUAL( a._bOutsideIsSame, b._bOutsideIsSame );
        SW_REQUIRE_EQUAL( static_cast<uint32>( a._listRule.size() ), static_cast<uint32>( b._listRule.size() ) );
        for ( size_t ruleIndex = 0; ruleIndex < a._listRule.size(); ++ruleIndex )
        {
            for ( uint32 neighbor = 0; neighbor < 8; ++neighbor )
            {
                SW_EXPECT_TRUE( a._listRule[ruleIndex]._arrNeighbor[neighbor] == b._listRule[ruleIndex]._arrNeighbor[neighbor] );
            }
            SW_EXPECT_TRUE( a._listRule[ruleIndex]._visual._listFrameCell == b._listRule[ruleIndex]._visual._listFrameCell );
        }
    }
}

/**
 * @brief [TileSetTest] 규칙 위반은 그 브러시 · 규칙 번호와 함께 모인다 — 에디터가 문제를 해당 브러시 옆에 보이고, 읽기는 같은 목록으로 거절한다
 */
SW_TEST_CASE( TileSetTest, IssuesPointAtTheBrushAndRule )
{
    sw::TileSetAsset tileSet;
    SW_REQUIRE_TRUE( tileSet.loadFromDetachedText( kTileSetXML, "<test>" ) );
    sw::TileSetContent    content = tileSet.getContent();
    sw::ValidationContext issues;
    content.validate( issues );
    SW_EXPECT_TRUE( issues.getIssues().empty() );

    content._listBrush[0]._listRule[1]._visual._listFrameCell[0] = 99; // ground 의 둘째 규칙 — 4 × 4 아틀라스 밖
    content._listBrush[2]._name                                  = content._listBrush[1]._name;
    content.validate( issues );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( issues.getIssues().size() ) );
    SW_EXPECT_EQUAL( sw::string_view( "_listBrush[0]._listRule[1]" ), issues.getIssues()[0]._propertyName.view() );
    SW_EXPECT_EQUAL( sw::string_view( "_listBrush[2]" ), issues.getIssues()[1]._propertyName.view() );

    SW_EXPECT_LOG( "TileSet.Invalid" );
    sw::TileSetAsset rejected;
    SW_EXPECT_FALSE( rejected.loadFromDetachedText( content.saveToString(), "<bad>" ) );
}

SW_TEST_FILE_END()
