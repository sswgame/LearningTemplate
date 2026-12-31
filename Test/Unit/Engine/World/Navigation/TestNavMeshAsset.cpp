#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Cook/DerivedDataCacheTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Navigation/NavTestSettings.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestNavMeshAsset )

using namespace sw;

namespace
{
    /** @struct NavMeshAssetTestAccess @brief `NavMeshAsset` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NavMeshAssetTestAccess
    {
        static constexpr const utf8* kWriteBytes = "writeBytes";
        static constexpr const utf8* kReadBytes = "readBytes";

        static bool writeBytes( const NavMeshAsset& self, vector<uint8>& outBytes ) { return test::ReflectedMethod<bool( vector<uint8>& )>::call( self, kWriteBytes, outBytes ); }
        static bool readBytes( NavMeshAsset& self, const uint8* pData, size_t size, string_view sourceLabel ) { return test::ReflectedMethod<bool( const uint8*, size_t, string_view )>::call( self, kReadBytes, pData, size, sourceLabel ); }
    };

    struct NavMeshAssetTestUtil
    {
        static NavTileData makeTile( int32 tileX, int32 tileZ, const vector<uint8>& listByte )
        {
            NavTileData tile;
            tile._tileX = tileX;
            tile._tileZ = tileZ;
            tile._bytes = listByte;
            return tile;
        }

        static NavMeshAssetEntry makeEntry( const hashed_string& agentType, uint64 hash )
        {
            NavMeshAssetEntry entry;
            entry._agentType    = agentType;
            entry._settingsHash = hash;
            entry._inputHash    = hash + 1;
            entry._bounds       = AABB{
                float3{-1.0f, -2.0f, -3.0f},
                float3{ 1.0f,  2.0f,  3.0f}
            };
            entry._listTile.push_back( makeTile( 1, -2, { 10, 20, 30 } ) );
            entry._listTile.push_back( makeTile( -3, 4, vector<uint8>{} ) ); // 바이트가 빈 타일은 "걸을 곳 없음" 이다
            return entry;
        }

        /** @brief 항목 둘의 쿠킹본 바이트입니다. 첫 항목의 종류 이름은 `Walker` 입니다. */
        static vector<uint8> makeBytes()
        {
            NavMeshAsset asset;
            asset.setEntry( makeEntry( hashed_string{ "Walker" }, 100 ) );
            asset.setEntry( makeEntry( hashed_string{ "Crawler" }, 200 ) );
            vector<uint8> listByte;
            SW_EXPECT_TRUE( NavMeshAssetTestAccess::writeBytes( asset, listByte ) );
            return listByte;
        }

        /** @brief 두 타일 목록의 차례 · 자리 · 바이트가 같은지 봅니다. */
        static void expectSameTiles( const vector<NavTileData>& listExpected, const vector<NavTileData>& listActual )
        {
            SW_REQUIRE_EQUAL( listExpected.size(), listActual.size() );
            for ( size_t tileIndex = 0; tileIndex < listExpected.size(); ++tileIndex )
            {
                SW_EXPECT_EQUAL( listExpected[tileIndex]._tileX, listActual[tileIndex]._tileX );
                SW_EXPECT_EQUAL( listExpected[tileIndex]._tileZ, listActual[tileIndex]._tileZ );
                SW_EXPECT_TRUE( listExpected[tileIndex]._bytes == listActual[tileIndex]._bytes );
            }
        }

        static void patchUint32( vector<uint8>& inoutBytes, size_t offset, uint32 value ) { Memory::copy( inoutBytes.data() + offset, &value, sizeof( value ) ); }

        // 바이트 자리: 매직(0) · 형식 버전(4) · 머리 길이(8) · 백엔드 이름 길이(16) · 이름 · 백엔드 버전 · 항목 수 · 첫 항목 … 머리 뒤에 타일 바이트.
        static constexpr size_t kVersionOffset     = 4;
        static constexpr size_t kBackendNameOffset = 20;

        static size_t getBackendNameSize() { return string_view( NavMeshBackend::getBackendName() ).size(); }
        static size_t getBackendVersionOffset() { return kBackendNameOffset + getBackendNameSize(); }
        static size_t getEntryCountOffset() { return getBackendVersionOffset() + sizeof( uint32 ); }
        static size_t getFirstEntryOffset() { return getEntryCountOffset() + sizeof( uint32 ); }
        /** @brief 첫 항목의 타일 수 자리입니다(종류 이름 길이 · `Walker` · 두 해시 · 경계 뒤). */
        static size_t getFirstTileCountOffset() { return getFirstEntryOffset() + sizeof( uint32 ) + 6u + sizeof( uint64 ) * 2u + sizeof( AABB ); }
    };
    using Util = NavMeshAssetTestUtil;
} // namespace

/** @brief [NavMeshAssetTest] 쓴 바이트를 그대로 읽는다 — 해시 · 경계 · 음수 타일 좌표 · 빈 타일 바이트 포함 */
SW_TEST_CASE( NavMeshAssetTest, BytesRoundTrip )
{
    const vector<uint8> listByte = Util::makeBytes();
    NavMeshAsset        asset;
    SW_REQUIRE_TRUE( NavMeshAssetTestAccess::readBytes( asset, listByte.data(), listByte.size(), "test" ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( asset.getEntries().size() ) );

    const NavMeshAssetEntry* pEntry = asset.findEntry( hashed_string{ "Crawler" } );
    SW_REQUIRE_NOT_NULL( pEntry );
    SW_EXPECT_EQUAL( 200ull, pEntry->_settingsHash );
    SW_EXPECT_EQUAL( 201ull, pEntry->_inputHash );
    SW_EXPECT_NEAR( -2.0f, pEntry->_bounds._min._y, 0.0f );
    SW_EXPECT_NEAR( 3.0f, pEntry->_bounds._max._z, 0.0f );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( pEntry->_listTile.size() ) );
    SW_EXPECT_EQUAL( 1, pEntry->_listTile[0]._tileX );
    SW_EXPECT_EQUAL( -2, pEntry->_listTile[0]._tileZ );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( pEntry->_listTile[0]._bytes.size() ) );
    SW_EXPECT_EQUAL( 30u, static_cast<uint32>( pEntry->_listTile[0]._bytes[2] ) );
    SW_EXPECT_EQUAL( -3, pEntry->_listTile[1]._tileX );
    SW_EXPECT_TRUE( pEntry->_listTile[1]._bytes.empty() );
}

/** @brief [NavMeshAssetTest] 항목이 없는 쿠킹본도 올바른 파일이다 */
SW_TEST_CASE( NavMeshAssetTest, EmptyAssetRoundTrips )
{
    const NavMeshAsset empty;
    vector<uint8>      listByte;
    SW_REQUIRE_TRUE( NavMeshAssetTestAccess::writeBytes( empty, listByte ) );
    NavMeshAsset asset;
    SW_EXPECT_TRUE( NavMeshAssetTestAccess::readBytes( asset, listByte.data(), listByte.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );
    SW_EXPECT_NULL( asset.findEntry( hashed_string{ "Walker" } ) );
}

/** @brief [NavMeshAssetTest] 파일 형식은 신뢰 경계다 — 어느 길이로 잘려도 false 이고 푼 앞부분을 남기지 않는다 */
SW_TEST_CASE( NavMeshAssetTest, EveryTruncatedLengthIsRejected )
{
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_LOG( "NavMeshAsset.Truncated" );
    const vector<uint8> listByte = Util::makeBytes();
    NavMeshAsset        asset;
    for ( size_t length = 0; length < listByte.size(); ++length )
    {
        SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listByte.data(), length, "test" ) );
        SW_EXPECT_TRUE( asset.getEntries().empty() );
    }
    SW_EXPECT_TRUE( NavMeshAssetTestAccess::readBytes( asset, listByte.data(), listByte.size(), "test" ) );
}

/** @brief [NavMeshAssetTest] 바이트가 없어도(nullptr) 오류일 뿐이다 */
SW_TEST_CASE( NavMeshAssetTest, NullBytesAreRejected )
{
    SW_EXPECT_LOG( "Format.HeadRefused" );
    NavMeshAsset asset;
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, nullptr, 16, "test" ) );
}

/** @brief [NavMeshAssetTest] 매직과 형식 버전이 다르면 읽지 않는다 — 앞서 읽은 내용도 비운다 */
SW_TEST_CASE( NavMeshAssetTest, WrongMagicOrVersionClearsTheAsset )
{
    SW_EXPECT_LOG( "Format.HeadRefused" );
    const vector<uint8> listByte = Util::makeBytes();
    NavMeshAsset        asset;
    SW_REQUIRE_TRUE( NavMeshAssetTestAccess::readBytes( asset, listByte.data(), listByte.size(), "test" ) );

    vector<uint8> listMagic = listByte;
    listMagic[0]            = 'X';
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listMagic.data(), listMagic.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );

    SW_REQUIRE_TRUE( NavMeshAssetTestAccess::readBytes( asset, listByte.data(), listByte.size(), "test" ) );
    vector<uint8> listVersion = listByte;
    Util::patchUint32( listVersion, Util::kVersionOffset, NavMeshAsset::kFormat._version + 1u );
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listVersion.data(), listVersion.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );
}

/** @brief [NavMeshAssetTest] 다른 백엔드(이름 · 버전)의 쿠킹본은 읽지 않는다 — 낡은 타일 바이트를 라이브러리에 넣지 않는다 */
SW_TEST_CASE( NavMeshAssetTest, OtherBackendIsRejected )
{
    SW_EXPECT_LOG( "NavMeshAsset.CookedNavmeshBackendV" );
    SW_REQUIRE_TRUE( Util::getBackendNameSize() > 0u );
    const vector<uint8> listByte = Util::makeBytes();
    NavMeshAsset        asset;

    vector<uint8> listName             = listByte;
    listName[Util::kBackendNameOffset] = static_cast<uint8>( listName[Util::kBackendNameOffset] ^ 0x20u );
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listName.data(), listName.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );

    vector<uint8> listVersion = listByte;
    Util::patchUint32( listVersion, Util::getBackendVersionOffset(), NavMeshBackend::getBackendFormatVersion() + 1u );
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listVersion.data(), listVersion.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );
}

/** @brief [NavMeshAssetTest] 깨진 항목 수 · 타일 수 · 길이는 잘림으로 끝난다 — 머리말의 수만 믿고 크게 잡지 않는다(잡으면 이 테스트가 메모리에서 멈춘다) */
SW_TEST_CASE( NavMeshAssetTest, HugeCountsAreRejectedBeforeAllocating )
{
    SW_EXPECT_LOG( "NavMeshAsset.Truncated" );
    const vector<uint8> listByte = Util::makeBytes();
    NavMeshAsset        asset;

    vector<uint8> listEntryCount = listByte;
    Util::patchUint32( listEntryCount, Util::getEntryCountOffset(), 0xFFFFFFFFu );
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listEntryCount.data(), listEntryCount.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );

    vector<uint8> listTileCount = listByte;
    Util::patchUint32( listTileCount, Util::getFirstTileCountOffset(), 0xFFFFFFFFu );
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listTileCount.data(), listTileCount.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );

    // 첫 타일의 내용 구간 시작 자리: 타일 수 뒤의 x · z 다음이다(구간이 빈틈없이 잇지 않으면 깨진 파일이다).
    vector<uint8> listTileLength = listByte;
    Util::patchUint32( listTileLength, Util::getFirstTileCountOffset() + sizeof( uint32 ) * 3u, 0xFFFFFFFFu );
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listTileLength.data(), listTileLength.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );

    // 종류 이름 길이도 같다.
    vector<uint8> listNameLength = listByte;
    Util::patchUint32( listNameLength, Util::getFirstEntryOffset(), 0xFFFFFFFFu );
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listNameLength.data(), listNameLength.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );
}

/** @brief [NavMeshAssetTest] 항목 뒤에 남는 바이트와 NaN 경계는 읽지 않는다 */
SW_TEST_CASE( NavMeshAssetTest, TrailingBytesAndNonFiniteBoundsAreRejected )
{
    SW_EXPECT_LOG( "NavMeshAsset.Truncated" );
    const vector<uint8> listByte = Util::makeBytes();
    NavMeshAsset        asset;

    vector<uint8> listLonger = listByte;
    listLonger.push_back( 0 );
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listLonger.data(), listLonger.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );

    vector<uint8> listBounds = listByte;
    Util::patchUint32( listBounds, Util::getFirstTileCountOffset() - sizeof( AABB ), 0x7FC00000u );
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::readBytes( asset, listBounds.data(), listBounds.size(), "test" ) );
    SW_EXPECT_TRUE( asset.getEntries().empty() );
}

/** @brief [NavMeshAssetTest] 남은 바이트로 꼭 맞는 타일 수는 받는다 — 빈 타일의 머리 한 줄(32 바이트)들이 거름의 경계다 */
SW_TEST_CASE( NavMeshAssetTest, TileCountExactlyFittingTheRestIsAccepted )
{
    NavMeshAssetEntry entry = Util::makeEntry( hashed_string{ "Walker" }, 1 );
    entry._listTile.clear();
    for ( int32 tileIndex = 0; tileIndex < 4; ++tileIndex )
    {
        entry._listTile.push_back( Util::makeTile( tileIndex, 0, vector<uint8>{} ) );
    }
    NavMeshAsset source;
    source.setEntry( entry );
    vector<uint8> listByte;
    SW_REQUIRE_TRUE( NavMeshAssetTestAccess::writeBytes( source, listByte ) );

    NavMeshAsset asset;
    SW_REQUIRE_TRUE( NavMeshAssetTestAccess::readBytes( asset, listByte.data(), listByte.size(), "test" ) );
    SW_EXPECT_EQUAL( 4u, static_cast<uint32>( asset.getEntries()[0]._listTile.size() ) );
}

/** @brief [NavMeshAssetTest] 같은 종류의 항목은 바꾸고, 다른 종류는 더한다 */
SW_TEST_CASE( NavMeshAssetTest, SetEntryReplacesTheSameAgentType )
{
    NavMeshAsset asset;
    asset.setEntry( Util::makeEntry( hashed_string{ "Walker" }, 1 ) );
    asset.setEntry( Util::makeEntry( hashed_string{ "Crawler" }, 2 ) );
    asset.setEntry( Util::makeEntry( hashed_string{ "Walker" }, 3 ) );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( asset.getEntries().size() ) );
    const NavMeshAssetEntry* pEntry = asset.findEntry( hashed_string{ "Walker" } );
    SW_REQUIRE_NOT_NULL( pEntry );
    SW_EXPECT_EQUAL( 3ull, pEntry->_settingsHash );
    SW_EXPECT_NULL( asset.findEntry( hashed_string{ "Flyer" } ) );
}

/** @brief [NavMeshAssetTest] 쿠킹본 경로는 씬 저작본 · 쿠킹본 접미사만 받고(대소문자 무시) 소문자다. 씬이 아니면 빈 글이다 */
SW_TEST_CASE( NavMeshAssetTest, CookedPathComesFromTheSceneSuffix )
{
    SW_EXPECT_TRUE( NavMeshAsset::makeCookedPath( "Game/Scenes/Level.scene.xml" ) == "game/scenes/level.navmesh" );
    SW_EXPECT_TRUE( NavMeshAsset::makeCookedPath( "Game/Level.SCENE.BIN" ) == "game/level.navmesh" );
    SW_EXPECT_TRUE( NavMeshAsset::makeCookedPath( "level.scene" ).empty() );
    SW_EXPECT_TRUE( NavMeshAsset::makeCookedPath( "level.xml" ).empty() );
    SW_EXPECT_TRUE( NavMeshAsset::makeCookedPath( "" ).empty() );
}

/** @brief [NavMeshAssetTest] 저장은 없는 폴더를 만들고 같은 바이트를 쓴다 */
SW_TEST_CASE( NavMeshAssetTest, SaveToFileCreatesTheFolder )
{
    NavMeshAsset asset;
    asset.setEntry( Util::makeEntry( hashed_string{ "Walker" }, 1 ) );

    const AbsolutePath absPath = test::TestRunner::makeScratchPath( "nested/folder/level.navmesh" );
    SW_REQUIRE_TRUE( asset.saveToFile( absPath ) );

    vector<uint8> listRead;
    SW_REQUIRE_TRUE( FileUtil::readFile( absPath, listRead ).has_value() );
    vector<uint8> listExpected;
    SW_REQUIRE_TRUE( NavMeshAssetTestAccess::writeBytes( asset, listExpected ) );
    SW_EXPECT_TRUE( listRead == listExpected );
}

/** @brief [NavMeshAssetTest] 베이크 경계는 입력 경계이고, 입력이 비면 원점의 작은 상자다 */
SW_TEST_CASE( NavMeshAssetTest, BakeBoundsFollowTheGeometry )
{
    NavMeshGeometry geometry;
    const AABB      emptyBounds = NavMeshAsset::computeBakeBounds( geometry );
    SW_EXPECT_NEAR( -1.0f, emptyBounds._min._x, 0.0f );
    SW_EXPECT_NEAR( 1.0f, emptyBounds._max._z, 0.0f );

    SW_REQUIRE_TRUE( geometry.addBox( float3{ 2.0f, 3.0f, 4.0f }, float4x4{}, 0 ) );
    const AABB bounds = NavMeshAsset::computeBakeBounds( geometry );
    SW_EXPECT_NEAR( -2.0f, bounds._min._x, 0.0001f );
    SW_EXPECT_NEAR( 3.0f, bounds._max._y, 0.0001f );
    SW_EXPECT_NEAR( 4.0f, bounds._max._z, 0.0001f );
}

/** @brief [NavMeshAssetTest] 실제 백엔드로 베이크 → 쿠킹본 → 읽기 → 끼우기: 끼운 쪽의 타일 · 폴리곤 수가 베이크한 쪽과 같다(쿠킹과 런타임 베이크가 같은 내비메시를 낸다) */
SW_TEST_CASE( NavMeshAssetTest, BakedTilesSurviveTheCookedFile )
{
    const NavMeshSettings  settings  = test::NavTestSettings::makeSingleAgent();
    const NavAgentTypeDef& agentType = settings._listAgentType[0];

    NavMeshGeometry geometry;
    SW_REQUIRE_TRUE( geometry.addBox( float3{ 8.0f, 0.5f, 8.0f }, float4x4{}, 0 ) );
    const AABB bounds = NavMeshAsset::computeBakeBounds( geometry );

    unique_ptr<INavMesh> pBaked = NavMeshBackend::createNavMesh();
    SW_REQUIRE_NOT_NULL( pBaked );
    SW_REQUIRE_TRUE( pBaked->initialize( agentType, settings, bounds ) );
    NavMeshBakeStats stats;
    SW_REQUIRE_TRUE( NavMeshAsset::bakeAllTiles( *pBaked, geometry, nullptr, &stats ) );
    SW_EXPECT_EQUAL( 0u, stats._failedTileCount );
    SW_REQUIRE_TRUE( stats._filledTileCount > 0u );
    SW_REQUIRE_TRUE( pBaked->getPolygonCount() > 0u );
    SW_EXPECT_EQUAL( stats._polygonCount, pBaked->getPolygonCount() );

    NavMeshAssetEntry entry;
    entry._agentType = agentType._name;
    entry._bounds    = bounds;
    pBaked->collectTiles( entry._listTile );
    SW_EXPECT_EQUAL( stats._filledTileCount, static_cast<uint32>( entry._listTile.size() ) );
    NavMeshAsset cooked;
    cooked.setEntry( entry );
    vector<uint8> listByte;
    SW_REQUIRE_TRUE( NavMeshAssetTestAccess::writeBytes( cooked, listByte ) );

    NavMeshAsset loaded;
    SW_REQUIRE_TRUE( NavMeshAssetTestAccess::readBytes( loaded, listByte.data(), listByte.size(), "test" ) );
    const NavMeshAssetEntry* pEntry = loaded.findEntry( agentType._name );
    SW_REQUIRE_NOT_NULL( pEntry );

    unique_ptr<INavMesh> pInstalled = NavMeshBackend::createNavMesh();
    SW_REQUIRE_NOT_NULL( pInstalled );
    SW_REQUIRE_TRUE( pInstalled->initialize( agentType, settings, pEntry->_bounds ) );
    SW_EXPECT_TRUE( NavMeshAsset::installTiles( *pInstalled, pEntry->_listTile ) );
    SW_EXPECT_EQUAL( pBaked->getLoadedTileCount(), pInstalled->getLoadedTileCount() );
    SW_EXPECT_EQUAL( pBaked->getPolygonCount(), pInstalled->getPolygonCount() );
}

/** @brief [NavMeshAssetTest] 구운 타일 → DDC → 읽기: 읽은 타일 바이트가 따로 다시 구운 것과 같고, 끼운 내비메시의 타일 바이트도 구운 쪽과 같다. 입력 해시나 종류가 다른 것 · 깨진 항목은 찾지 못한다 */
SW_TEST_CASE( NavMeshAssetTest, BakedTilesFromTheCacheMatchAFreshBake )
{
    SW_EXPECT_LOG( "DDC.PayloadCorrupt" );
    const NavMeshSettings  settings  = test::NavTestSettings::makeSingleAgent();
    const NavAgentTypeDef& agentType = settings._listAgentType[0];
    NavMeshGeometry        geometry;
    SW_REQUIRE_TRUE( geometry.addBox( float3{ 24.0f, 0.5f, 24.0f }, float4x4{}, 0 ) ); // 타일 여러 개
    const AABB bounds = NavMeshAsset::computeBakeBounds( geometry );

    // 같은 입력을 따로 두 번 굽는다 — 하나는 남기고 하나는 견준다.
    unique_ptr<INavMesh> arrNavMesh[2];
    vector<NavTileData>  arrListTile[2];
    for ( uint32 bakeIndex = 0; bakeIndex < 2; ++bakeIndex )
    {
        arrNavMesh[bakeIndex] = NavMeshBackend::createNavMesh();
        SW_REQUIRE_NOT_NULL( arrNavMesh[bakeIndex] );
        SW_REQUIRE_TRUE( arrNavMesh[bakeIndex]->initialize( agentType, settings, bounds ) );
        SW_REQUIRE_TRUE( NavMeshAsset::bakeAllTiles( *arrNavMesh[bakeIndex], geometry, nullptr, nullptr, &arrListTile[bakeIndex] ) );
    }
    SW_REQUIRE_TRUE( arrListTile[0].size() > 1 );

    const DerivedDataCache cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "NavDDC" ), DerivedDataAccess::ReadWrite }
    } );
    NavMeshAssetEntry      stored;
    stored._agentType = agentType._name;
    stored._inputHash = geometry.computeHash();
    stored._bounds    = bounds;
    stored._listTile  = arrListTile[0];
    SW_REQUIRE_TRUE( NavMeshAsset::storeBakedTiles( cache, stored ) );

    NavMeshAssetEntry loaded;
    loaded._agentType = agentType._name;
    loaded._inputHash = stored._inputHash;
    SW_REQUIRE_TRUE( NavMeshAsset::tryLoadBakedTiles( cache, loaded ) );
    Util::expectSameTiles( arrListTile[1], loaded._listTile );

    const unique_ptr<INavMesh> pInstalled = NavMeshBackend::createNavMesh();
    SW_REQUIRE_NOT_NULL( pInstalled );
    SW_REQUIRE_TRUE( pInstalled->initialize( agentType, settings, bounds ) );
    SW_REQUIRE_TRUE( NavMeshAsset::installTiles( *pInstalled, loaded._listTile ) );
    SW_EXPECT_EQUAL( arrNavMesh[1]->getPolygonCount(), pInstalled->getPolygonCount() );
    vector<NavTileData> listFreshTile;
    vector<NavTileData> listInstalledTile;
    arrNavMesh[1]->collectTiles( listFreshTile );
    pInstalled->collectTiles( listInstalledTile );
    Util::expectSameTiles( listFreshTile, listInstalledTile );

    // 낡은 것: 기하가 바뀌면 입력 해시가 달라 찾지 못하고 항목은 그대로다.
    SW_REQUIRE_TRUE( geometry.addBox( float3{ 1.0f, 2.0f, 1.0f }, float4x4{}, 0 ) );
    NavMeshAssetEntry changed;
    changed._agentType = agentType._name;
    changed._inputHash = geometry.computeHash();
    SW_EXPECT_FALSE( NavMeshAsset::tryLoadBakedTiles( cache, changed ) );
    SW_EXPECT_TRUE( changed._listTile.empty() );
    NavMeshAssetEntry otherType;
    otherType._agentType = hashed_string{ "OtherAgent" };
    otherType._inputHash = stored._inputHash;
    SW_EXPECT_FALSE( NavMeshAsset::tryLoadBakedTiles( cache, otherType ) );

    // 깨진 항목: 본문의 바이트 하나가 바뀌면 본문 해시가 맞지 않는다.
    vector<AbsolutePath> listEntryPath;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( test::TestRunner::makeScratchPath( "NavDDC" ), "", listEntryPath, ScanDepth::Recursive ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEntryPath.size() );
    vector<uint8> listByte;
    SW_REQUIRE_TRUE( FileUtil::readFile( listEntryPath[0], listByte ).has_value() );
    listByte.back() = static_cast<uint8>( listByte.back() ^ 0xFFu );
    SW_REQUIRE_TRUE( FileUtil::writeFile( listEntryPath[0], listByte ).has_value() );
    SW_EXPECT_FALSE( NavMeshAsset::tryLoadBakedTiles( cache, loaded ) );
}

/** @brief [NavMeshAssetTest] 머리만 읽은 쿠킹본은 쓰지 않는다 - 바이트도 파일도 만들지 않고 false 다(0 바이트 `.navmesh` 가 성공으로 남던 결함) */
SW_TEST_CASE( NavMeshAssetTest, HeadOnlyAssetIsNotWritten )
{
    SW_EXPECT_LOG( "NavMeshAsset.HeadOnlyNotWritten" );
    const test::ScopedScratchDomain domain;
    NavMeshAsset                    source;
    source.setEntry( Util::makeEntry( hashed_string{ "Walker" }, 1 ) );
    SW_REQUIRE_TRUE( source.saveToFile( domain.makeDiskPath( "level.navmesh" ) ) );

    NavMeshAsset head;
    SW_REQUIRE_TRUE( head.loadHeadFromAsset( test::ScopedScratchDomain::makeID( "level.navmesh" ) ) );
    SW_REQUIRE_FALSE( head.hasTileBytes() );
    vector<uint8> listByte{ 1, 2, 3 };
    SW_EXPECT_FALSE( NavMeshAssetTestAccess::writeBytes( head, listByte ) );
    SW_EXPECT_TRUE( listByte.empty() );
    const AbsolutePath copyPath = domain.makeDiskPath( "copy.navmesh" );
    SW_EXPECT_FALSE( head.saveToFile( copyPath ) );
    SW_EXPECT_FALSE( FileUtil::exists( copyPath ) );
}

/** @brief [NavMeshAssetTest] 타일 격자가 종류의 `_maxTileCount` 를 넘거나 경계가 유한하지 않으면 정수로 바꾸기 전에 거절한다 */
SW_TEST_CASE( NavMeshAssetTest, OversizedOrNonFiniteBoundsFailToInitialize )
{
    SW_EXPECT_LOG( "RecastNavMesh.NavmeshTooManyTiles" );
    SW_EXPECT_LOG( "RecastNavMesh.NavmeshNeedsValidBounds" );
    NavAgentTypeDef agentType;
    agentType._name         = hashed_string{ "Walker" };
    agentType._maxTileCount = 4;
    NavMeshSettings settings;
    settings._listAgentType.push_back( agentType );

    unique_ptr<INavMesh> pNavMesh = NavMeshBackend::createNavMesh();
    SW_REQUIRE_NOT_NULL( pNavMesh );
    const float32 tileWorldSize = static_cast<float32>( agentType._tileSize ) * agentType._cellSize;
    const AABB    twoByTwo{
        float3{                 0.0f, 0.0f,                  0.0f},
        float3{tileWorldSize * 2.0f, 1.0f, tileWorldSize * 2.0f}
    };
    SW_EXPECT_TRUE( pNavMesh->initialize( agentType, settings, twoByTwo ) );
    const AABB threeByTwo{
        float3{                 0.0f, 0.0f,                  0.0f},
        float3{tileWorldSize * 3.0f, 1.0f, tileWorldSize * 2.0f}
    };
    SW_EXPECT_FALSE( pNavMesh->initialize( agentType, settings, threeByTwo ) );
    // int32 를 넘는 칸 수: 캐스트를 먼저 하면 UB 였다.
    const AABB huge{
        float3{-3.0e38f, 0.0f, -3.0e38f},
        float3{ 3.0e38f, 1.0f,  3.0e38f}
    };
    SW_EXPECT_FALSE( pNavMesh->initialize( agentType, settings, huge ) );
    const AABB infinite{
        float3{-std::numeric_limits<float32>::infinity(), 0.0f, 0.0f},
        float3{                                     1.0f, 1.0f, 1.0f}
    };
    SW_EXPECT_FALSE( pNavMesh->initialize( agentType, settings, infinite ) );
    SW_EXPECT_EQUAL( 0, pNavMesh->getTileGrid().getTileCount() );
}

/** @brief [NavMeshAssetTest] 비유한 점 · 범위 밖 번호를 가진 입력은 통째로 빠지고 경계 · 정점이 그대로다(색인 짓기의 정수 변환이 UB 이던 결함) */
SW_TEST_CASE( NavMeshAssetTest, NonFiniteOrBadIndexInputIsLeftOut )
{
    SW_EXPECT_LOG( "NavMeshGeometry.NonFiniteInput" );
    SW_EXPECT_LOG( "NavMeshGeometry.IndexOutOfRange" );
    NavMeshGeometry geometry;
    SW_REQUIRE_TRUE( geometry.addBox( float3{ 1.0f, 1.0f, 1.0f }, float4x4{}, 0 ) );
    const AABB   before        = geometry.getBounds();
    const size_t vertexCount   = geometry.getVertices().size();
    const uint32 triangleCount = geometry.getTriangleCount();

    const float32            nan = std::numeric_limits<float32>::quiet_NaN();
    const vector<MeshVertex> listNonFinite{
        MeshVertex::make( float3{ 0.0f, 0.0f, 0.0f }, float3{}, float2{} ),
        MeshVertex::make( float3{ nan, 0.0f, 0.0f }, float3{}, float2{} ),
        MeshVertex::make( float3{ 0.0f, 0.0f, 1.0f }, float3{}, float2{} )
    };
    const uint32 arrIndex[3] = { 0, 1, 2 };
    SW_EXPECT_FALSE( geometry.addTriangles( listNonFinite, arrIndex, 3, float4x4{}, 0 ) );
    const vector<MeshVertex> listFar{
        MeshVertex::make( float3{ 0.0f, 0.0f, 0.0f }, float3{}, float2{} ),
        MeshVertex::make( float3{ 1.0e6f, 0.0f, 0.0f }, float3{}, float2{} ),
        MeshVertex::make( float3{ 0.0f, 0.0f, 1.0f }, float3{}, float2{} )
    };
    const uint32 arrBadIndex[3] = { 0, 1, 3 };
    SW_EXPECT_FALSE( geometry.addTriangles( listFar, arrBadIndex, 3, float4x4{}, 0 ) );
    const float32 arrHeight[4] = { 0.0f, std::numeric_limits<float32>::infinity(), 0.0f, 0.0f };
    SW_EXPECT_FALSE( geometry.addHeightfield( arrHeight, 2, float3{}, float2{ 1.0f, 1.0f }, nullptr, 0 ) );

    SW_EXPECT_EQUAL( vertexCount, geometry.getVertices().size() );
    SW_EXPECT_EQUAL( triangleCount, geometry.getTriangleCount() );
    SW_EXPECT_NEAR( before._max._x, geometry.getBounds()._max._x, 0.0f );
    SW_EXPECT_NEAR( before._max._y, geometry.getBounds()._max._y, 0.0f );
    geometry.rebuildSpatialIndex( 0.25f );
    vector<uint32> listTriangle;
    geometry.collectTriangles( float2{ -1.0f, -1.0f }, float2{ 1.0f, 1.0f }, listTriangle );
    SW_EXPECT_EQUAL( triangleCount, static_cast<uint32>( listTriangle.size() ) );
}

/** @brief [NavMeshAssetTest] 구멍 있는 높이판을 다른 입력 뒤에 더해도 정점 · 번호 · 영역의 차례가 셀마다 삼각형 둘씩 넣은 것과 같다(쿠킹본의 입력 해시가 이 차례를 본다) */
SW_TEST_CASE( NavMeshAssetTest, HeightfieldWithHolesKeepsTheCellOrder )
{
    constexpr uint32 kResolution = 4;
    constexpr uint32 kCellPerRow = kResolution - 1;
    constexpr uint8  kArea       = 2;
    float32          arrHeight[kResolution * kResolution]{};
    for ( uint32 sampleIndex = 0; sampleIndex < kResolution * kResolution; ++sampleIndex )
    {
        arrHeight[sampleIndex] = static_cast<float32>( sampleIndex ) * 0.25f;
    }
    uint8 arrHole[kCellPerRow * kCellPerRow]{};
    arrHole[0] = 1;
    arrHole[5] = 1;
    NavMeshGeometry geometry;
    SW_REQUIRE_TRUE( geometry.addBox( float3{ 1.0f, 1.0f, 1.0f }, float4x4{}, 0 ) );
    const size_t   vertexBase = geometry.getVertices().size();
    vector<uint32> listIndex  = geometry.getIndices();
    vector<uint8>  listArea   = geometry.getTriangleAreas();
    SW_REQUIRE_TRUE( geometry.addHeightfield( arrHeight, kResolution, float3{ 10.0f, 0.0f, -4.0f }, float2{ 2.0f, 3.0f }, arrHole, kArea ) );

    SW_REQUIRE_EQUAL( vertexBase + kResolution * kResolution, geometry.getVertices().size() );
    for ( uint32 sampleIndex = 0; sampleIndex < kResolution * kResolution; ++sampleIndex )
    {
        const float3& vertex = geometry.getVertices()[vertexBase + sampleIndex];
        SW_EXPECT_NEAR( 10.0f + static_cast<float32>( sampleIndex % kResolution ) * 2.0f, vertex._x, 0.0f );
        SW_EXPECT_NEAR( arrHeight[sampleIndex], vertex._y, 0.0f );
        SW_EXPECT_NEAR( -4.0f + static_cast<float32>( sampleIndex / kResolution ) * 3.0f, vertex._z, 0.0f );
    }
    for ( uint32 cellIndex = 0; cellIndex < kCellPerRow * kCellPerRow; ++cellIndex )
    {
        if ( arrHole[cellIndex] != 0 )
            continue;
        const uint32 corner00 = static_cast<uint32>( vertexBase ) + cellIndex / kCellPerRow * kResolution + cellIndex % kCellPerRow;
        const uint32 corner01 = corner00 + kResolution;
        for ( const uint32 corner : { corner00, corner01, corner01 + 1, corner00, corner01 + 1, corner00 + 1 } )
        {
            listIndex.push_back( corner );
        }
        listArea.push_back( kArea );
        listArea.push_back( kArea );
    }
    SW_EXPECT_TRUE( listIndex == geometry.getIndices() );
    SW_EXPECT_TRUE( listArea == geometry.getTriangleAreas() );
}

/** @brief [NavMeshAssetTest] 메시 정점(위치 뒤에 노멀 · UV · 색이 붙은 구조체)은 건너 읽어 위치만 읽고, 입력을 여럿 이어 더해도 경계가 모든 점을 덮는다 */
SW_TEST_CASE( NavMeshAssetTest, StridedPointsReadPositionOnly )
{
    const float3             other{ 9.0f, 9.0f, 9.0f }; // 위치로 잘못 읽으면 경계가 9 로 넓어진다
    const vector<MeshVertex> listVertex{
        MeshVertex::make( float3{ 0.0f, 0.0f, 0.0f }, other, float2{ 9.0f, 9.0f } ),
        MeshVertex::make( float3{ 2.0f, 0.0f, 0.0f }, other, float2{ 9.0f, 9.0f } ),
        MeshVertex::make( float3{ 0.0f, 1.0f, 3.0f }, other, float2{ 9.0f, 9.0f } )
    };
    const uint32    arrIndex[3] = { 0, 1, 2 };
    NavMeshGeometry geometry;
    SW_REQUIRE_TRUE( geometry.addTriangles( listVertex, arrIndex, 3, float4x4{}, 0 ) );
    SW_REQUIRE_TRUE( geometry.addTriangles( listVertex, arrIndex, 3, float4x4::makeTranslation( float3{ -4.0f, 0.0f, 0.0f } ), 0 ) );
    SW_REQUIRE_EQUAL( size_t{ 6 }, geometry.getVertices().size() );
    SW_EXPECT_NEAR( 2.0f, geometry.getVertices()[1]._x, 0.0f );
    SW_EXPECT_NEAR( 3.0f, geometry.getVertices()[2]._z, 0.0f );
    SW_EXPECT_NEAR( -4.0f, geometry.getVertices()[3]._x, 0.0f );
    SW_EXPECT_NEAR( -4.0f, geometry.getBounds()._min._x, 0.0f );
    SW_EXPECT_NEAR( 2.0f, geometry.getBounds()._max._x, 0.0f );
    SW_EXPECT_NEAR( 1.0f, geometry.getBounds()._max._y, 0.0f );
    SW_EXPECT_EQUAL( 2u, geometry.getTriangleCount() );
}

/** @brief [NavMeshAssetTest] 메시 정점 목록 입구는 위치만 읽고, 빈 목록 · 셋 미만 목록은 첫 위치를 짚지 않은 채 빈 입력(false)이다 */
SW_TEST_CASE( NavMeshAssetTest, MeshVertexRangeReadsPositionsAndRejectsShortInput )
{
    const vector<MeshVertex> listEmpty;
    const uint32             arrIndex[3] = { 0, 1, 2 };
    NavMeshGeometry          geometry;
    SW_EXPECT_FALSE( geometry.addTriangles( listEmpty, arrIndex, 3, float4x4{}, 0 ) );
    SW_EXPECT_FALSE( geometry.addTriangleList( listEmpty, float4x4{}, 0 ) );

    vector<MeshVertex> listVertex;
    listVertex.push_back( MeshVertex::make( float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f }, float2{} ) );
    listVertex.push_back( MeshVertex::make( float3{ 2.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f }, float2{} ) );
    SW_EXPECT_FALSE( geometry.addTriangleList( listVertex, float4x4{}, 0 ) );
    SW_EXPECT_TRUE( geometry.isEmpty() );

    listVertex.push_back( MeshVertex::make( float3{ 0.0f, 1.0f, 3.0f }, float3{ 0.0f, 1.0f, 0.0f }, float2{} ) );
    SW_REQUIRE_TRUE( geometry.addTriangleList( listVertex, float4x4{}, 0 ) );
    SW_REQUIRE_TRUE( geometry.addTriangles( listVertex, arrIndex, 3, float4x4::makeTranslation( float3{ -4.0f, 0.0f, 0.0f } ), 0 ) );
    SW_REQUIRE_EQUAL( size_t{ 6 }, geometry.getVertices().size() );
    SW_EXPECT_NEAR( 3.0f, geometry.getVertices()[2]._z, 0.0f );
    SW_EXPECT_NEAR( -2.0f, geometry.getVertices()[4]._x, 0.0f );
    SW_EXPECT_EQUAL( 2u, geometry.getTriangleCount() );
}

/**
 * @brief [NavMeshAssetTest] 줄에 세워 병렬로 푼 메시들(`queueMesh` · `resolveQueuedInputs`)은 같은 차례로 하나씩 더한 것과 입력 해시 · 경계까지 같고, 깨진 메시는 그것만 빠진다
 * @details 앞 회는 모두 멀쩡하고, 뒤 회는 가운데 메시의 월드 자리가 NaN 이다. 변이: 거절된 메시를 되돌리지 않으면 뒤 회의 정점 수 · 해시가 다르다.
 */
SW_TEST_CASE( NavMeshAssetTest, QueuedMeshesResolveToTheSameInputAsDirectAdds )
{
    SW_EXPECT_LOG( "NavMeshGeometry.NonFiniteInput" );
    SW_EXPECT_LOG( "NavMeshGeometry.InputLeftOut" );
    constexpr uint32 kMeshCount   = 9;
    constexpr uint32 kBrokenIndex = 4;
    for ( const bool bBroken : { false, true } )
    {
        NavMeshGeometry direct;
        NavMeshGeometry queued;
        for ( NavMeshGeometry* pGeometry : { &direct, &queued } )
        {
            pGeometry->setWorldOrigin( WorldOrigin{ double3{ 100.0, 0.0, -200.0 } } );
            SW_REQUIRE_TRUE( pGeometry->addBox( float3{ 1.0f, 1.0f, 1.0f }, float4x4{}, 0 ) );
        }
        for ( uint32 meshIndex = 0; meshIndex < kMeshCount; ++meshIndex )
        {
            // 메시마다 정점 · 삼각형 수가 다르다(부채꼴 삼각형).
            vector<MeshVertex> listVertex;
            vector<uint32>     listIndex;
            for ( uint32 pointIndex = 0; pointIndex < meshIndex + 3; ++pointIndex )
            {
                const float32 offset = static_cast<float32>( pointIndex );
                listVertex.push_back( MeshVertex::make( float3{ offset, 0.25f * offset, offset * offset }, float3{ 0.0f, 1.0f, 0.0f }, float2{} ) );
                if ( pointIndex < 2 )
                    continue;
                listIndex.push_back( 0 );
                listIndex.push_back( pointIndex );
                listIndex.push_back( pointIndex - 1 );
            }
            const bool     bBrokenMesh = bBroken && meshIndex == kBrokenIndex;
            const float32  distance    = bBrokenMesh ? std::numeric_limits<float32>::quiet_NaN() : static_cast<float32>( meshIndex ) * 10.0f;
            const float4x4 world       = float4x4::makeTranslation( float3{ distance, 0.0f, 1.0f } );
            const uint8    area        = static_cast<uint8>( meshIndex );
            if ( bBrokenMesh == false )
                SW_REQUIRE_TRUE( direct.addTriangles( listVertex, listIndex.data(), static_cast<uint32>( listIndex.size() ), world, area ) );
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            SW_REQUIRE_TRUE( mesh->setGeometry( std::move( listVertex ), std::move( listIndex ) ) );
            queued.queueMesh( std::move( mesh ), world, area, hashed_string{ "NavMeshAssetTestQueuedMesh" } );
        }
        queued.resolveQueuedInputs();

        SW_EXPECT_EQUAL( direct.getVertices().size(), queued.getVertices().size() );
        SW_EXPECT_EQUAL( direct.getTriangleCount(), queued.getTriangleCount() );
        SW_EXPECT_EQUAL( direct.computeHash(), queued.computeHash() );
        SW_EXPECT_NEAR( direct.getBounds()._min._x, queued.getBounds()._min._x, 0.0f );
        SW_EXPECT_NEAR( direct.getBounds()._max._x, queued.getBounds()._max._x, 0.0f );
        SW_EXPECT_NEAR( direct.getBounds()._max._z, queued.getBounds()._max._z, 0.0f );
        queued.resolveQueuedInputs(); // 줄이 비었다 — 두 번 더하지 않는다
        SW_EXPECT_EQUAL( direct.getTriangleCount(), queued.getTriangleCount() );
    }
}

/** @brief [NavMeshAssetTest] 줄에 세운 입력(`queueInput`)은 줄 차례로 메시보다 먼저 풀려, 씬을 훑으며 바로 더하던 때와 입력 해시가 같다(전체 해시는 차례에 달린다 — 쿠킹본이 그대로 맞는다) */
SW_TEST_CASE( NavMeshAssetTest, QueuedInputsResolveInOrderBeforeMeshes )
{
    struct BoxInput final : NavGeometryInput
    {
        float32 _size{ 1.0f };

        void addTo( NavMeshGeometry& inoutGeometry ) const override { SW_EXPECT_TRUE( inoutGeometry.addBox( float3{ _size, 1.0f, _size }, float4x4{}, 1 ) ); }
    };
    vector<MeshVertex> listVertex;
    for ( const float3& point : { float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 0.0f, 6.0f }, float3{ 6.0f, 0.0f, 6.0f } } )
    {
        listVertex.push_back( MeshVertex::make( point, float3{ 0.0f, 1.0f, 0.0f }, float2{} ) );
    }
    vector<uint32>  listIndex{ 0, 1, 2 };
    NavMeshGeometry direct;
    NavMeshGeometry queued;
    for ( const float32 size : { 2.0f, 5.0f } )
    {
        SW_REQUIRE_TRUE( direct.addBox( float3{ size, 1.0f, size }, float4x4{}, 1 ) );
    }
    SW_REQUIRE_TRUE( direct.addTriangles( listVertex, listIndex.data(), 3, float4x4{}, 0 ) );

    shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setGeometry( std::move( listVertex ), std::move( listIndex ) ) );
    queued.queueMesh( std::move( mesh ), float4x4{}, 0, hashed_string{ "NavMeshAssetTestQueuedMesh" } );
    for ( const float32 size : { 2.0f, 5.0f } )
    {
        const shared_ptr<BoxInput> input = make_shared<BoxInput>();
        input->_size                     = size;
        queued.queueInput( input );
    }
    SW_EXPECT_TRUE( queued.isEmpty() );
    SW_EXPECT_TRUE( queued.hasQueuedInputs() );
    queued.resolveQueuedInputs();
    SW_EXPECT_FALSE( queued.hasQueuedInputs() );
    SW_EXPECT_EQUAL( direct.computeHash(), queued.computeHash() );
}

/** @brief [NavMeshAssetTest] 결함: 점을 충돌 에셋에서 받는 셰이프(스플라인 길의 충돌)는 제 점 칸이 비어 내비 입력에서 빠졌다 — 물리 바디와 같은 점으로 든다 */
SW_TEST_CASE( NavMeshAssetTest, ShapeWithCollisionAssetIsAdded )
{
    const vector<float3> listPoint{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 0.0f, 6.0f }, float3{ 6.0f, 0.0f, 6.0f } };
    const vector<uint32> listIndex{ 0, 1, 2 };
    PhysicsShapeDesc3D   own;
    own._type      = PhysicsShapeType3D::TriangleMesh;
    own._listPoint = listPoint;
    own._listIndex = listIndex;
    PhysicsShapeDesc3D built;
    built._type       = PhysicsShapeType3D::TriangleMesh;
    built._pBuiltMesh = make_shared<const MeshCollisionAsset>( MeshCollisionAsset::makeTriangleMesh( listPoint, listIndex ) );

    NavMeshGeometry ownGeometry;
    NavMeshGeometry builtGeometry;
    SW_REQUIRE_TRUE( ownGeometry.addPhysicsShape( own, float4x4{}, 0 ) );
    SW_REQUIRE_TRUE( builtGeometry.addPhysicsShape( built, float4x4{}, 0 ) );
    SW_EXPECT_EQUAL( 1u, builtGeometry.getTriangleCount() );
    SW_EXPECT_EQUAL( ownGeometry.computeHash(), builtGeometry.computeHash() );
}

/**
 * @brief [NavMeshAssetTest] 색인으로 모은 삼각형은 번호 차례로 한 번씩이고, 상자에 닿는 것은 모두 들며 셀 하나보다 먼 것은 들지 않는다
 * @details 촘촘한 면(번호가 이어진다)의 상자는 표시를 훑는 길, 목록의 처음과 끝에만 있는 먼 삼각형 둘의 상자는 정렬하는 길을 지난다. 변이: 어느 길이든 중복을 남기거나 끝 번호를 빠뜨리면 진다.
 */
SW_TEST_CASE( NavMeshAssetTest, CollectedTrianglesAreSortedUniqueAndComplete )
{
    constexpr uint32   kQuadPerRow = 64;
    constexpr float32  kQuadSize   = 0.25f;
    constexpr float32  kCellSize   = 2.0f;
    constexpr float32  kFarX       = 100.0f;
    vector<MeshVertex> listVertex;
    const auto         addTriangle = [&listVertex]( const float3& a, const float3& b, const float3& c )
    {
        for ( const float3& point : { a, b, c } )
        {
            listVertex.push_back( MeshVertex::make( point, float3{ 0.0f, 1.0f, 0.0f }, float2{} ) );
        }
    };
    addTriangle( float3{ kFarX, 0.0f, 0.0f }, float3{ kFarX, 0.0f, 3.0f }, float3{ kFarX + 3.0f, 0.0f, 3.0f } );
    for ( uint32 quadIndex = 0; quadIndex < kQuadPerRow * kQuadPerRow; ++quadIndex )
    {
        const float32 x = static_cast<float32>( quadIndex % kQuadPerRow ) * kQuadSize;
        const float32 z = static_cast<float32>( quadIndex / kQuadPerRow ) * kQuadSize;
        addTriangle( float3{ x, 0.0f, z }, float3{ x, 0.0f, z + kQuadSize }, float3{ x + kQuadSize, 0.0f, z + kQuadSize } );
        addTriangle( float3{ x, 0.0f, z }, float3{ x + kQuadSize, 0.0f, z + kQuadSize }, float3{ x + kQuadSize, 0.0f, z } );
    }
    addTriangle( float3{ kFarX, 0.0f, 0.0f }, float3{ kFarX + 3.0f, 0.0f, 3.0f }, float3{ kFarX + 3.0f, 0.0f, 0.0f } );
    NavMeshGeometry geometry;
    SW_REQUIRE_TRUE( geometry.addTriangleList( listVertex, float4x4{}, 0 ) );
    geometry.rebuildSpatialIndex( kCellSize );

    const float2 arrMin[4]           = { float2{ 0.0f, 0.0f }, float2{ 3.1f, 4.3f }, float2{ 1.9f, 0.1f }, float2{ kFarX + 1.0f, 1.0f } };
    const float2 arrMax[4]           = { float2{ kFarX + 3.0f, 16.0f }, float2{ 6.3f, 5.1f }, float2{ 2.1f, 15.9f }, float2{ kFarX + 2.0f, 2.0f } };
    const bool   arrFarTriangleOnly[4] = { false, false, false, true };
    for ( size_t caseIndex = 0; caseIndex < 4; ++caseIndex )
    {
        const float2&  min = arrMin[caseIndex];
        const float2&  max = arrMax[caseIndex];
        vector<uint32> listTriangle;
        geometry.collectTriangles( min, max, listTriangle );
        SW_REQUIRE_TRUE( listTriangle.empty() == false );
        if ( arrFarTriangleOnly[caseIndex] )
        {
            SW_REQUIRE_EQUAL( size_t{ 2 }, listTriangle.size() );
            SW_EXPECT_EQUAL( 0u, listTriangle[0] );
            SW_EXPECT_EQUAL( geometry.getTriangleCount() - 1, listTriangle[1] );
        }

        uint32        unorderedCount = 0;
        uint32        missingCount   = 0;
        uint32        tooFarCount    = 0;
        vector<uint8> listCollected( geometry.getTriangleCount() );
        for ( size_t slot = 0; slot < listTriangle.size(); ++slot )
        {
            SW_REQUIRE_TRUE( listTriangle[slot] < geometry.getTriangleCount() );
            listCollected[listTriangle[slot]] = 1;
            if ( slot > 0 && listTriangle[slot] <= listTriangle[slot - 1] )
                ++unorderedCount;
        }
        for ( uint32 triangleIndex = 0; triangleIndex < geometry.getTriangleCount(); ++triangleIndex )
        {
            AABB box = AABB::empty();
            for ( uint32 cornerIndex = 0; cornerIndex < 3; ++cornerIndex )
            {
                box = box.unionWith( geometry.getVertices()[geometry.getIndices()[triangleIndex * 3 + cornerIndex]] );
            }
            const bool bCollected = listCollected[triangleIndex] != 0;
            const bool bTouches   = box._min._x <= max._x && min._x <= box._max._x && box._min._z <= max._y && min._y <= box._max._z;
            const bool bNearX     = box._min._x <= max._x + kCellSize && min._x - kCellSize <= box._max._x;
            const bool bNearZ     = box._min._z <= max._y + kCellSize && min._y - kCellSize <= box._max._z;
            const bool bNear      = bNearX && bNearZ;
            if ( bTouches && bCollected == false )
                ++missingCount;
            if ( bCollected && bNear == false )
                ++tooFarCount;
        }
        SW_EXPECT_EQUAL( 0u, unorderedCount );
        SW_EXPECT_EQUAL( 0u, missingCount );
        SW_EXPECT_EQUAL( 0u, tooFarCount );
    }
}

/**
 * @brief [NavMeshAssetTest] 입력 해시는 같은 입력이면 같고, 조각(원소 4096 개)의 어느 자리 하나가 달라도 다르다
 * @details 해시는 조각마다 병렬로 재어 차례로 섞는다. 변이: 끝의 덜 찬 조각을 빠뜨리거나 조각의 시작을 밀면 경계의 한 원소를 바꾼 입력이 같은 해시를 낸다.
 */
SW_TEST_CASE( NavMeshAssetTest, InputHashSeesEveryBlockElement )
{
    constexpr uint32   kPointCount = 9999; // 조각 둘과 덜 찬 조각 하나
    vector<MeshVertex> listVertex;
    vector<uint32>     listIndex;
    for ( uint32 pointIndex = 0; pointIndex < kPointCount; ++pointIndex )
    {
        const float32 offset = static_cast<float32>( pointIndex );
        listVertex.push_back( MeshVertex::make( float3{ offset, 0.5f, -offset }, float3{ 0.0f, 1.0f, 0.0f }, float2{} ) );
        listIndex.push_back( pointIndex );
    }
    const auto computeHash = []( const vector<MeshVertex>& listPoint, const vector<uint32>& listCorner, uint8 area )
    {
        NavMeshGeometry geometry;
        SW_EXPECT_TRUE( geometry.addTriangles( listPoint, listCorner.data(), static_cast<uint32>( listCorner.size() ), float4x4{}, area ) );
        return geometry.computeHash();
    };
    const uint64 hash = computeHash( listVertex, listIndex, 0 );
    SW_EXPECT_EQUAL( hash, computeHash( listVertex, listIndex, 0 ) );
    SW_EXPECT_NOT_EQUAL( hash, computeHash( listVertex, listIndex, 1 ) );
    for ( const uint32 changedIndex : { 0u, 4095u, 4096u, 8191u, 8192u, kPointCount - 1 } )
    {
        vector<MeshVertex> listMoved = listVertex;
        listMoved[changedIndex]._arrPosition[1] += 1.0f;
        SW_EXPECT_NOT_EQUAL( hash, computeHash( listMoved, listIndex, 0 ) );
        vector<uint32> listOtherCorner = listIndex;
        listOtherCorner[changedIndex]  = ( changedIndex + 1 ) % kPointCount;
        SW_EXPECT_NOT_EQUAL( hash, computeHash( listVertex, listOtherCorner, 0 ) );
    }
}

SW_TEST_FILE_END()
