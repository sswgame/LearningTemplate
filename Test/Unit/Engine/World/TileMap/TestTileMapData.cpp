// TileMapXMLTest — 타일맵 XML 스키마의 왕복 · 기본값 · 방어. 파일을 만들지 않는다(문자열만 오간다, nogpu).
// 이 스키마는 엔진이 소유하고 에디터(TileMapPanel · EditorToolAssetCommands)와 GameFramework 의
// Overworld 킷이 같이 읽고 쓴다. 한쪽이 쓴 것을 다른 쪽이 못 읽으면 증상은 "맵이 8×8 빈 칸으로
// 열린다" 라 데이터가 아니라 도구를 의심하게 된다.
#include "pch.h"

#include "Core/Container/string.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/World/TileMap/TileMapData.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestTileMapData )

namespace
{
    /** @brief 칸마다 값이 다른 3×2 맵을 만든다 — 왕복에서 자리가 밀리면 값이 어긋난다. */
    sw::TileMapData makeSampleMap()
    {
        sw::TileMapData data;
        data._name      = "SampleTown";
        data._scenePath = "game/maps/hub/sample.scene.xml";
        data._width     = 3;
        data._height    = 2;
        data._spawnX    = 2;
        data._spawnY    = 1;

        const size_t count = 6;
        data.getFlagLayer( sw::TileFlagLayer::Walkable ).assign( count, 1 );
        data.getFlagLayer( sw::TileFlagLayer::Encounter ).assign( count, 0 );
        data.getFlagLayer( sw::TileFlagLayer::PassThrough ).assign( count, 0 );
        data._listVisual.assign( count, sw::TileMapData::Visual{} );

        for ( size_t tileIndex = 0; tileIndex < count; ++tileIndex )
        {
            data.getFlagLayer( sw::TileFlagLayer::Walkable )[tileIndex]    = ( tileIndex % 2 == 0 ) ? 1 : 0;
            data.getFlagLayer( sw::TileFlagLayer::Encounter )[tileIndex]   = ( tileIndex % 3 == 0 ) ? 1 : 0;
            data.getFlagLayer( sw::TileFlagLayer::PassThrough )[tileIndex] = ( tileIndex == 4 ) ? 1 : 0;

            sw::TileMapData::Visual tileVisual;
            tileVisual._height          = static_cast<uint8>( tileIndex );
            tileVisual._tintR           = static_cast<uint8>( 10 + tileIndex );
            tileVisual._tintG           = static_cast<uint8>( 20 + tileIndex );
            tileVisual._tintB           = static_cast<uint8>( 30 + tileIndex );
            tileVisual._atlasID         = static_cast<uint8>( tileIndex % 4 );
            data._listVisual[tileIndex] = tileVisual;
        }

        sw::TileMapData::Warp warp;
        warp._tileX       = 2;
        warp._tileY       = 0;
        warp._targetMap   = "game/maps/hub/cave.tilemap.xml";
        warp._targetTileX = 5;
        warp._targetTileY = 7;
        warp._pairID      = "cave-entrance";
        data._listWarp.push_back( warp );

        return data;
    }

    /** @brief 두 맵의 필드가 모두 같은가 (직렬화되지 않는 _sourcePath 는 제외). */
    void expectSameMap( const sw::TileMapData& expected, const sw::TileMapData& actual )
    {
        SW_EXPECT_TRUE( expected._name == actual._name );
        SW_EXPECT_TRUE( expected._scenePath == actual._scenePath );
        SW_EXPECT_EQUAL( expected._width, actual._width );
        SW_EXPECT_EQUAL( expected._height, actual._height );
        SW_EXPECT_EQUAL( expected._spawnX, actual._spawnX );
        SW_EXPECT_EQUAL( expected._spawnY, actual._spawnY );

        for ( const sw::TileFlagLayer layer : sw::EnumRange<sw::TileFlagLayer>{} )
        {
            const sw::vector<uint8>& listExpected = expected.getFlagLayer( layer );
            const sw::vector<uint8>& listActual   = actual.getFlagLayer( layer );
            SW_REQUIRE_EQUAL( listExpected.size(), listActual.size() );
            for ( size_t tileIndex = 0; tileIndex < listExpected.size(); ++tileIndex )
            {
                SW_EXPECT_EQUAL( uint32( listExpected[tileIndex] ), uint32( listActual[tileIndex] ) );
            }
        }

        SW_REQUIRE_EQUAL( expected._listVisual.size(), actual._listVisual.size() );
        for ( size_t tileIndex = 0; tileIndex < expected._listVisual.size(); ++tileIndex )
        {
            SW_EXPECT_EQUAL( uint32( expected._listVisual[tileIndex]._height ), uint32( actual._listVisual[tileIndex]._height ) );
            SW_EXPECT_EQUAL( uint32( expected._listVisual[tileIndex]._tintR ), uint32( actual._listVisual[tileIndex]._tintR ) );
            SW_EXPECT_EQUAL( uint32( expected._listVisual[tileIndex]._tintG ), uint32( actual._listVisual[tileIndex]._tintG ) );
            SW_EXPECT_EQUAL( uint32( expected._listVisual[tileIndex]._tintB ), uint32( actual._listVisual[tileIndex]._tintB ) );
            SW_EXPECT_EQUAL( uint32( expected._listVisual[tileIndex]._atlasID ), uint32( actual._listVisual[tileIndex]._atlasID ) );
        }

        SW_REQUIRE_EQUAL( expected._listWarp.size(), actual._listWarp.size() );
        for ( size_t warpIndex = 0; warpIndex < expected._listWarp.size(); ++warpIndex )
        {
            SW_EXPECT_EQUAL( expected._listWarp[warpIndex]._tileX, actual._listWarp[warpIndex]._tileX );
            SW_EXPECT_EQUAL( expected._listWarp[warpIndex]._tileY, actual._listWarp[warpIndex]._tileY );
            SW_EXPECT_TRUE( expected._listWarp[warpIndex]._targetMap == actual._listWarp[warpIndex]._targetMap );
            SW_EXPECT_EQUAL( expected._listWarp[warpIndex]._targetTileX, actual._listWarp[warpIndex]._targetTileX );
            SW_EXPECT_EQUAL( expected._listWarp[warpIndex]._targetTileY, actual._listWarp[warpIndex]._targetTileY );
            SW_EXPECT_TRUE( expected._listWarp[warpIndex]._pairID == actual._listWarp[warpIndex]._pairID );
        }
    }
} // namespace

/**
 * @brief [TileMapXMLTest] 쓴 것을 그대로 읽는다 — 칸마다 다른 값으로
 * @details 칸 값이 전부 같으면 자리가 한 칸 밀려도 통과한다. 그래서 칸마다 다른 값을 넣는다.
 */
SW_TEST_CASE( TileMapXMLTest, RoundTripKeepsEveryField )
{
    const sw::TileMapData source = makeSampleMap();
    const sw::string         xml    = source.toXML();
    SW_REQUIRE_TRUE( xml.empty() == false );

    sw::TileMapData loaded;
    SW_REQUIRE_TRUE( loaded.loadFromDetachedText( xml ) );
    expectSameMap( source, loaded );
}

/**
 * @brief [TileMapXMLTest] 워프 도착 맵은 GUID 참조로 적고 경로로 읽는다. 비거나 없으면 같은 맵이고, 색인에 없는 GUID 와 타일맵이 아닌 경로는 읽기 오류다
 */
SW_TEST_CASE( TileMapXMLTest, WarpMapIsWrittenAsAGUIDAndReadAsAPath )
{
    const sw::test::ScopedAssetIndex scope{ sw::AssetIndex{} };
    sw::AssetIndex::record( *sw::AssetGUID::tryParse( "0000000000000000000000000000ca7e" ), "game/maps/test/cave.tilemap.xml" );

    sw::TileMapData source         = makeSampleMap();
    source._listWarp[0]._targetMap = "game/maps/test/cave.tilemap.xml";
    source._listWarp.push_back( source._listWarp[0] );
    source._listWarp[1]._tileX = 0;
    source._listWarp[1]._targetMap.clear();
    const sw::string xml = source.toXML();
    SW_EXPECT_TRUE( xml.find( "guid:0000000000000000000000000000ca7e" ) != sw::string::npos );

    sw::TileMapData loaded;
    SW_REQUIRE_TRUE( loaded.loadFromDetachedText( xml ) );
    expectSameMap( source, loaded );

    // 손으로 적은 빈 글도 같은 맵이다.
    SW_REQUIRE_TRUE( loaded.loadFromDetachedText( "<TileMap width=\"1\" height=\"1\"><warps><warp x=\"0\" y=\"0\" map=\"\" tx=\"0\" ty=\"0\"/></warps></TileMap>" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), loaded._listWarp.size() );
    SW_EXPECT_TRUE( loaded._listWarp[0]._targetMap.empty() );

    SW_EXPECT_LOG( "AssetRef.UnknownGUID" );
    SW_EXPECT_LOG( "AssetRef.WrongType" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "TileMap.InvalidAttributes" );
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( "<TileMap width=\"1\" height=\"1\"><warps>"
                                                  "<warp x=\"0\" y=\"0\" map=\"guid:0000000000000000000000000000dead\" tx=\"0\" ty=\"0\"/></warps></TileMap>" ) );
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( "<TileMap width=\"1\" height=\"1\"><warps>"
                                                  "<warp x=\"0\" y=\"0\" map=\"game/maps/test/cave.scene.xml\" tx=\"0\" ty=\"0\"/></warps></TileMap>" ) );
}

/**
 * @brief [TileMapXMLTest] 같은 맵을 두 번 쓰면 같은 바이트가 나오고, 다시 읽어도 같다
 * @details 저장할 때마다 바이트가 달라지면 버전 관리가 매번 diff 를 만들고, 그 diff 를 보고
 *          "누가 맵을 건드렸다" 고 읽게 된다.
 */
SW_TEST_CASE( TileMapXMLTest, SavingTwiceProducesTheSameBytes )
{
    const sw::TileMapData source = makeSampleMap();
    const sw::string         first  = source.toXML();
    const sw::string         second = source.toXML();
    SW_EXPECT_TRUE_MSG( first == second, "같은 맵을 두 번 썼는데 바이트가 달라졌다" );

    sw::TileMapData loaded;
    SW_REQUIRE_TRUE( loaded.loadFromDetachedText( first ) );
    const sw::string reSaved = loaded.toXML();
    SW_EXPECT_TRUE_MSG( first == reSaved, "읽고 다시 쓰면 바이트가 달라졌다 — 왕복이 고정점이 아니다" );
}

/**
 * @brief [TileMapXMLTest] 크기만 있고 칸 배열이 모자란 맵을 써도 배열 밖을 읽지 않는다
 * @details 이 구조체는 필드가 전부 공개라 `_width`·`_height` 만 바꾸고 네 배열을 안 늘린 채
 *          저장할 수 있다. 그때 `toXML` 이 `_width × _height` 만 믿으면 남의 메모리를 읽어
 *          파일에 적는다(Debug 에서는 vector 단언이 먼저 터진다).
 */
SW_TEST_CASE( TileMapXMLTest, SavingWithShortTileArraysStaysInsideTheArrays )
{
    sw::TileMapData data;
    data._name   = "Resized";
    data._width  = 4;
    data._height = 4;
    // 배열은 비어 있다 — 크기만 바꾸고 칸을 채우지 않은 상태.

    SW_EXPECT_LOG( "TileMap.ShortTileArray" ); // 모자란 칸을 알리는 Warning 이 이 테스트가 보려는 것이다
    const sw::string xml = data.toXML();
    SW_REQUIRE_TRUE( xml.empty() == false );

    sw::TileMapData loaded;
    SW_REQUIRE_TRUE( loaded.loadFromDetachedText( xml ) );
    SW_EXPECT_EQUAL( 4, loaded._width );
    SW_EXPECT_EQUAL( 4, loaded._height );
    SW_REQUIRE_EQUAL( size_t( 16 ), loaded.getFlagLayer( sw::TileFlagLayer::Walkable ).size() );
    SW_REQUIRE_EQUAL( size_t( 16 ), loaded._listVisual.size() );

    // 모자란 칸은 읽기 쪽 기본값(통행 가능 · 기본 틴트)과 같아야 왕복이 어긋나지 않는다.
    const sw::TileMapData::Visual defaultVisual{};
    for ( size_t tileIndex = 0; tileIndex < loaded.getFlagLayer( sw::TileFlagLayer::Walkable ).size(); ++tileIndex )
    {
        SW_EXPECT_EQUAL( uint32( 1 ), uint32( loaded.getFlagLayer( sw::TileFlagLayer::Walkable )[tileIndex] ) );
        SW_EXPECT_EQUAL( uint32( 0 ), uint32( loaded.getFlagLayer( sw::TileFlagLayer::Encounter )[tileIndex] ) );
        SW_EXPECT_EQUAL( uint32( 0 ), uint32( loaded.getFlagLayer( sw::TileFlagLayer::PassThrough )[tileIndex] ) );
        SW_EXPECT_EQUAL( uint32( defaultVisual._tintR ), uint32( loaded._listVisual[tileIndex]._tintR ) );
        SW_EXPECT_EQUAL( uint32( defaultVisual._tintG ), uint32( loaded._listVisual[tileIndex]._tintG ) );
        SW_EXPECT_EQUAL( uint32( defaultVisual._tintB ), uint32( loaded._listVisual[tileIndex]._tintB ) );
    }
}

/**
 * @brief [TileMapXMLTest] 크기가 없거나 0 이하면 읽기 실패이고 빈 맵이 남는다 — 다른 크기(옛 8×8)로 바꿔 읽지 않는다
 * @details 크기를 지어내면 데이터의 실수가 8×8 맵으로 조용히 돈다. 필수 값은 없으면 멈춘다(데이터 주도 계획 7.3).
 */
SW_TEST_CASE( TileMapXMLTest, MissingOrNegativeSizeIsALoadError )
{
    sw::TileMapData loaded;
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "TileMap.InvalidSize" );
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( "<TileMap name=\"NoSize\" />" ) );
    SW_EXPECT_EQUAL( 0, loaded._width );
    SW_EXPECT_TRUE( loaded.getFlagLayer( sw::TileFlagLayer::Walkable ).empty() );

    SW_EXPECT_FALSE( loaded.loadFromDetachedText( "<TileMap width=\"-3\" height=\"0\" />" ) );
    SW_EXPECT_EQUAL( 0, loaded._width );
    SW_EXPECT_TRUE( loaded.getFlagLayer( sw::TileFlagLayer::PassThrough ).empty() );
}

/**
 * @brief [TileMapXMLTest] 선언한 칸 수보다 많은 `<t>` 는 읽기 오류다 — 배열 밖에 쓰지도, 넘친 줄을 조용히 버리지도 않는다
 * @details 손으로 고친 맵이나 크기를 줄이고 저장하다 만 파일이 이 모양이 된다. 한 줄이라도 넘치면 앞의 칸들도 밀려 있기 쉽다.
 */
SW_TEST_CASE( TileMapXMLTest, ExtraTilesBeyondTheDeclaredCountAreALoadError )
{
    sw::string xml = "<TileMap width=\"2\" height=\"1\"><tiles>";
    for ( uint32 tileIndex = 0; tileIndex < 10; ++tileIndex )
    {
        xml += "<t h=\"3\">0</t>";
    }
    xml += "</tiles></TileMap>";

    SW_EXPECT_LOG( "TileMap.TooManyTiles" );
    SW_EXPECT_LOG( "TileMap.InvalidAttributes" );
    sw::TileMapData loaded;
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( xml ) );
    SW_EXPECT_TRUE( loaded._listVisual.empty() );
}

/** @brief [TileMapXMLTest] 하나만 집어 읽는 자식(`<cells>`)을 두 번 적으면 읽기 오류다. 결함: 둘째 원소를 말없이 버렸다 */
SW_TEST_CASE( TileMapXMLTest, RepeatedCellsAreALoadError )
{
    SW_EXPECT_LOG( "Xml.RepeatedElement" );
    sw::TileMapData loaded;
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( R"(<TileMap width="1" height="1"><tileLayer><cells>0</cells><cells>0</cells></tileLayer></TileMap>)" ) );
}

/**
 * @brief [TileMapXMLTest] 깨진 문서는 실패로 끝나고, 반쯤 채운 상태 없이 앞 맵이 그대로 남는다
 * @details 로드는 새 맵에 읽고 다 읽었을 때만 옮긴다(`StagedRead`). 진 다시 읽기(에디터 되돌리기 · 핫 리로드)가 쓰던 맵을 지우지 않는다.
 */
SW_TEST_CASE( TileMapXMLTest, MalformedDocumentFailsAndKeepsThePreviousMap )
{
    sw::TileMapData loaded = makeSampleMap();
    SW_REQUIRE_EQUAL( size_t( 6 ), loaded.getFlagLayer( sw::TileFlagLayer::Walkable ).size() );
    const sw::string name  = loaded._name;
    const int32      width = loaded._width;

    SW_EXPECT_LOG( "Xml.ParseError" ); // 아래 자료는 모두 일부러 깨져 있다
    SW_EXPECT_LOG( "TileMap.MissingRoot" );
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( "<TileMap><width>2</width>" ) );
    SW_EXPECT_EQUAL( size_t( 6 ), loaded.getFlagLayer( sw::TileFlagLayer::Walkable ).size() );
    SW_EXPECT_TRUE( loaded._name == name );
    SW_EXPECT_EQUAL( width, loaded._width );

    // 루트 이름이 다르면 파싱은 되지만 타일맵이 아니다.
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( "<Level><width>2</width><height>2</height></Level>" ) );
    SW_EXPECT_EQUAL( size_t( 6 ), loaded.getFlagLayer( sw::TileFlagLayer::Walkable ).size() );

    // 빈 경로는 파일을 뒤지지 않고 거절한다.
    SW_EXPECT_FALSE( loaded.load( sw::AssetID{} ) );
}

/**
 * @brief [TileMapXMLTest] 감당할 수 없는 크기는 거절한다 — 그만큼을 잡으려다 죽지 않는다
 * @details `width` 와 `height` 속성은 파일이 주는 int32 이고, 바로 그 곱만큼의 칸을 배열 넷에
 *          잡는다. 상한이 없으면 `100000 x 100000` 한 줄이 10^10 칸 요청이 되어 그 자리에서
 *          죽는다. 에디터의 Width/Height 칸도 같은 경로라 `TileMapPanel::resize` 가 같은
 *          `isSizeSupported` 를 본다.
 */
SW_TEST_CASE( TileMapXMLTest, SizeBeyondTheTileLimitIsRejected )
{
    SW_EXPECT_TRUE( sw::TileMapData::isSizeSupported( 2048, 2048 ) );
    SW_EXPECT_FALSE( sw::TileMapData::isSizeSupported( 2048, 2049 ) );
    // 곱을 int32 로 내면 접혀서 "작다" 로 읽히는 조합이다 (65536 x 65536 == 2^32).
    SW_EXPECT_FALSE( sw::TileMapData::isSizeSupported( 65536, 65536 ) );
    SW_EXPECT_FALSE( sw::TileMapData::isSizeSupported( 2147483647, 2147483647 ) );

    sw::TileMapData loaded;
    SW_EXPECT_LOG( "TileMap.InvalidSize" );
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( "<TileMap width=\"100000\" height=\"100000\" />" ) );
    SW_EXPECT_TRUE( loaded.getFlagLayer( sw::TileFlagLayer::Walkable ).empty() );
    SW_EXPECT_EQUAL( 0, loaded._width );

    // 상한 안쪽은 그대로 열린다.
    SW_REQUIRE_TRUE( loaded.loadFromDetachedText( "<TileMap width=\"64\" height=\"64\" />" ) );
    SW_EXPECT_EQUAL( size_t( 4096 ), loaded.getFlagLayer( sw::TileFlagLayer::Walkable ).size() );
}

/**
 * @brief [TileMapXMLTest] 0~255 칸(높이 · 색)이 범위를 넘으면 읽기 실패다 — 잘라 넣지도 묶지도 않는다
 * @details `int32` 로 읽어 그대로 잘라 넣으면 색 "300" 이 44 · "-1" 이 255 가 된다. 묶어도 데이터의 실수가 조용히 다른 값으로 돈다.
 *          범위 밖 값은 원소 · 속성 이름과 함께 오류로 멈춘다(데이터 주도 계획 7.3, `TileCellParams` 의 `PROPERTY( Min, Max )`).
 */
SW_TEST_CASE( TileMapXMLTest, OutOfRangeByteAttributesAreALoadError )
{
    sw::TileMapData loaded;
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" ); // 범위 밖 값은 형식마다 같은 id 로도 남는다
    SW_EXPECT_LOG( "TileMap.InvalidAttributes" );
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( "<TileMap width=\"1\" height=\"1\"><tiles>"
                                                  "<t h=\"999\" tr=\"300\" tg=\"-1\" tb=\"128\">1</t></tiles></TileMap>" ) );
    SW_REQUIRE_TRUE( loaded.loadFromDetachedText( "<TileMap width=\"1\" height=\"1\"><tiles>"
                                                  "<t h=\"255\" tr=\"255\" tg=\"0\" tb=\"128\">1</t></tiles></TileMap>" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), loaded._listVisual.size() );
    const sw::TileMapData::Visual& visual = loaded._listVisual[0];
    SW_EXPECT_EQUAL( 255, static_cast<int32>( visual._height ) );
    SW_EXPECT_EQUAL( 255, static_cast<int32>( visual._tintR ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( visual._tintG ) );
    SW_EXPECT_EQUAL( 128, static_cast<int32>( visual._tintB ) );
}

// ------------------------------------------------------------------------------
// 플래그 레이어 표 — 레이어마다 쓰고 읽기, 기존 파일 바이트 유지
// ------------------------------------------------------------------------------

/**
 * @brief [TileMapXMLTest] 본문으로 저장하는 레이어가 하나뿐이고, XML 속성 이름이 기존 파일 형식 그대로인지
 * @details 속성 이름은 파일 형식이다 — 바뀌면 기존 맵의 그 레이어가 조용히 기본값으로 읽힌다.
 */
SW_TEST_CASE( TileMapXMLTest, FlagLayerTableKeepsTheFileFormat )
{
    size_t textLayerCount{ 0 };
    for ( const sw::TileFlagLayer layer : sw::EnumRange<sw::TileFlagLayer>{} )
    {
        if ( sw::EnumNameCache::getEnumData<sw::TileFlagLayerInfo>( layer )._pXMLAttribute == nullptr )
            ++textLayerCount;
    }
    SW_EXPECT_EQUAL( size_t( 1 ), textLayerCount );

    const sw::TileFlagLayerInfo& walkable = sw::EnumNameCache::getEnumData<sw::TileFlagLayerInfo>( sw::TileFlagLayer::Walkable );
    SW_EXPECT_NULL( walkable._pXMLAttribute );
    SW_EXPECT_EQUAL( uint32( 1 ), uint32( walkable._defaultValue ) );
    SW_EXPECT_EQUAL( sw::string_view( "enc" ), sw::string_view( sw::EnumNameCache::getEnumData<sw::TileFlagLayerInfo>( sw::TileFlagLayer::Encounter )._pXMLAttribute ) );
    SW_EXPECT_EQUAL( sw::string_view( "pt" ), sw::string_view( sw::EnumNameCache::getEnumData<sw::TileFlagLayerInfo>( sw::TileFlagLayer::PassThrough )._pXMLAttribute ) );
}

/**
 * @brief [TileMapXMLTest] 레이어마다 한 칸만 바꿔 쓰고 읽으면 그 레이어의 그 칸만 바뀐다
 * @details 레이어 둘이 같은 속성 · 같은 배열을 보면(표 줄을 복사하다 이름만 고친 경우) 다른 레이어가 같이 바뀐다.
 */
SW_TEST_CASE( TileMapXMLTest, EveryFlagLayerRoundTripsAlone )
{
    for ( const sw::TileFlagLayer layer : sw::EnumRange<sw::TileFlagLayer>{} )
    {
        sw::TileMapData source;
        SW_REQUIRE_TRUE( source.resetTiles( 3, 2 ) );
        const uint8 flipped             = sw::EnumNameCache::getEnumData<sw::TileFlagLayerInfo>( layer )._defaultValue != 0 ? 0 : 1;
        source.getFlagLayer( layer )[4] = flipped;

        sw::TileMapData loaded;
        SW_REQUIRE_TRUE( loaded.loadFromDetachedText( source.toXML() ) );
        for ( const sw::TileFlagLayer other : sw::EnumRange<sw::TileFlagLayer>{} )
        {
            const sw::vector<uint8>& listFlag = loaded.getFlagLayer( other );
            SW_REQUIRE_EQUAL( size_t( 6 ), listFlag.size() );
            for ( size_t tileIndex = 0; tileIndex < listFlag.size(); ++tileIndex )
            {
                const bool  bFlippedTile = other == layer && tileIndex == 4;
                const uint8 expected     = bFlippedTile ? flipped : sw::EnumNameCache::getEnumData<sw::TileFlagLayerInfo>( other )._defaultValue;
                SW_EXPECT_EQUAL( uint32( expected ), uint32( listFlag[tileIndex] ) );
            }
        }
    }
}

/**
 * @brief [TileMapXMLTest] 레이어 표로 하는 쓰기가 기준 형식과 같은 바이트를 낸다
 * @details 아래 두 문서는 기준 출력이다(저장소에 타일맵 파일이 없어 테스트 안에 둔다). 하나는 칸마다 다른 맵,
 *          하나는 높이 · 틴트 없이 `enc` · `pt` 만 적힌 손글 맵을 읽어 다시 쓴 것이다.
 */
SW_TEST_CASE( TileMapXMLTest, SavedBytesMatchTheExistingFormat )
{
    const sw::string_view kSampleXML = R"(<TileMap name="SampleTown" width="3" height="2" scene="game/maps/hub/sample.scene.xml">
	<spawn x="2" y="1" />
	<tiles>
		<t h="0" enc="1" tr="10" tg="20" tb="30">1</t>
		<t h="1" atlas="1" tr="11" tg="21" tb="31">0</t>
		<t h="2" atlas="2" tr="12" tg="22" tb="32">1</t>
		<t h="3" enc="1" atlas="3" tr="13" tg="23" tb="33">0</t>
		<t h="4" pt="1" tr="14" tg="24" tb="34">1</t>
		<t h="5" atlas="1" tr="15" tg="25" tb="35">0</t>
	</tiles>
	<warps>
		<warp x="2" y="0" map="game/maps/hub/cave.tilemap.xml" tx="5" ty="7" pair="cave-entrance" />
	</warps>
</TileMap>
)";
    SW_EXPECT_TRUE_MSG( makeSampleMap().toXML() == kSampleXML, "레이어 표로 쓴 바이트가 기존 형식과 다르다" );

    sw::TileMapData sample;
    SW_REQUIRE_TRUE( sample.loadFromDetachedText( kSampleXML ) );
    SW_EXPECT_TRUE_MSG( sample.toXML() == kSampleXML, "기존 형식 파일을 읽고 다시 쓰면 바이트가 달라진다" );

    const sw::string_view kLegacyInput = "<TileMap name=\"Legacy\" width=\"3\" height=\"2\"><spawn x=\"1\" y=\"0\"/><tiles>"
                                         "<t>1</t><t enc=\"1\">1</t><t>0</t><t pt=\"1\">1</t><t enc=\"1\" pt=\"1\">0</t><t atlas=\"3\">1</t>"
                                         "</tiles></TileMap>";
    const sw::string_view kLegacyXML   = R"(<TileMap name="Legacy" width="3" height="2">
	<spawn x="1" y="0" />
	<tiles>
		<t h="1" tr="180" tg="200" tb="160">1</t>
		<t h="2" enc="1" tr="120" tg="190" tb="90">1</t>
		<t h="0" tr="80" tg="80" tb="90">0</t>
		<t h="1" pt="1" tr="160" tg="170" tb="200">1</t>
		<t h="2" enc="1" pt="1" tr="120" tg="190" tb="90">0</t>
		<t h="1" atlas="3" tr="180" tg="200" tb="160">1</t>
	</tiles>
	<warps />
</TileMap>
)";
    sw::TileMapData    legacy;
    SW_REQUIRE_TRUE( legacy.loadFromDetachedText( kLegacyInput ) );
    SW_EXPECT_TRUE_MSG( legacy.toXML() == kLegacyXML, "옛 손글 맵을 읽어 쓴 바이트가 기존 형식과 다르다" );
}

/**
 * @brief [TileMapXMLTest] 이름 붙은 정수 데이터 레이어가 칸마다 값(음수 포함)을 왕복하고, 크기를 바꾸면 그 레이어의 기본값으로 찬다
 * @details 이름 없는 · 겹치는 · 기본값 없는 · 값 수가 셀 수와 다른 레이어는 맵째 읽기 오류다(모자란 칸을 기본값으로 메우지 않는다).
 */
SW_TEST_CASE( TileMapXMLTest, DataLayersRoundTripAndRejectBrokenLayers )
{
    sw::TileMapData data = makeSampleMap();
    SW_REQUIRE_TRUE( data.addDataLayer( "cost", 1 ) );
    SW_REQUIRE_TRUE( data.addDataLayer( "footstep", 0 ) );
    SW_EXPECT_FALSE( data.addDataLayer( "cost", 5 ) ); // 겹치는 이름
    SW_EXPECT_FALSE( data.addDataLayer( "", 5 ) );
    SW_REQUIRE_TRUE( data.findDataLayer( "cost" ) == 0u );
    SW_REQUIRE_TRUE( data.findDataLayer( "footstep" ) == 1u );
    const int32 costLayer     = 0;
    const int32 footstepLayer = 1;
    SW_EXPECT_TRUE( data.setCellData( costLayer, 2, 1, -3 ) );
    SW_EXPECT_TRUE( data.setCellData( footstepLayer, 0, 0, 7 ) );
    SW_EXPECT_FALSE( data.setCellData( costLayer, 3, 0, 9 ) ); // 맵 밖
    SW_EXPECT_FALSE( data.setCellData( 5, 0, 0, 9 ) );         // 없는 레이어

    sw::TileMapData restored;
    SW_REQUIRE_TRUE( restored.loadFromDetachedText( data.toXML() ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), restored._listDataLayer.size() );
    int32 value = 0;
    SW_EXPECT_TRUE( restored.findDataLayer( "cost" ) == 0u );
    SW_EXPECT_TRUE( restored.findDataLayer( "footstep" ) == 1u );
    SW_EXPECT_TRUE( restored.tryGetCellData( costLayer, 2, 1, value ) && value == -3 );
    SW_EXPECT_TRUE( restored.tryGetCellData( costLayer, 0, 0, value ) && value == 1 );
    SW_EXPECT_TRUE( restored.tryGetCellData( footstepLayer, 0, 0, value ) && value == 7 );
    SW_EXPECT_TRUE( restored.toXML() == data.toXML() );

    SW_REQUIRE_TRUE( restored.resetTiles( 4, 4 ) );
    SW_EXPECT_TRUE( restored.tryGetCellData( costLayer, 3, 3, value ) && value == 1 );

    const sw::string_view kHead       = "<TileMap name=\"Bad\" width=\"2\" height=\"1\"><tiles><t>1</t><t>1</t></tiles><dataLayers>";
    const sw::string_view arrBroken[] = {
        "<layer default=\"0\">1 2</layer>",                                                             // 이름 없음
        "<layer name=\"cost\">1 2</layer>",                                                             // 기본값 없음
        "<layer name=\"cost\" default=\"0\">1</layer>",                                                 // 값이 셀보다 적다
        "<layer name=\"cost\" default=\"0\">1 x</layer>",                                               // 숫자가 아니다
        "<layer name=\"cost\" default=\"0\">1 2</layer><layer name=\"cost\" default=\"0\">1 2</layer>", // 겹치는 이름
    };
    SW_EXPECT_LOG( "TileMap.InvalidDataLayer" );       // 아래 자료는 모두 일부러 깨져 있다
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" ); // 이름 · 기본값 없는 레이어(TileDataLayerParams 의 Required)
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );      // 숫자가 아닌 값(본문 칸)
    for ( const sw::string_view broken : arrBroken )
    {
        sw::TileMapData                               map;
        sw::StringBuilder<sw::constant::buffer::kMax512> xml;
        xml.appendFormat( "%#%#</dataLayers></TileMap>", kHead, broken );
        SW_EXPECT_FALSE( map.loadFromDetachedText( xml.view() ) );
        SW_EXPECT_TRUE( map._listDataLayer.empty() && map._width == 0 );
    }
}

SW_TEST_FILE_END()
