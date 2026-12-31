// `.mesh` 바이트는 신뢰 경계다 — 어느 길이로 잘려도 · 어느 개수를 꾸며도 · NaN 을 넣어도 할당 전에 거절하고 반쯤 읽은 데이터를 남기지 않는다(nogpu).
#include "pch.h"

#include "Core/Math/BitUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshAssetFormatTestAccess.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestMeshAssetFormatBytes )

using namespace sw;

namespace
{
    struct XTestUtil
    {
        // 바이트 자리: 매직(0) · 버전(4) · 정점 수(8) · 인덱스 수(12) · 정점 크기(16) · 뼈 수(20) · UV 경계(24) · 정점(40).
        static constexpr size_t kOffsetVertexCount = 8;
        static constexpr size_t kOffsetIndexCount  = 12;
        static constexpr size_t kOffsetUVBounds    = 24;
        static constexpr uint32 kVertexCount       = 4;
        static constexpr uint32 kIndexCount        = 6;
        /** @brief 스킨 없는 메시에서 첫 덩어리가 시작하는 자리입니다. */
        static constexpr size_t kFirstChunkOffset = MeshAssetFormat::kHeaderSize + kVertexCount * MeshAssetFormat::kVertexSize + kIndexCount * MeshAssetFormat::getIndexBytes( kVertexCount );
        /** @brief 덩어리 내용의 첫 칸(개수) 자리입니다(이름 4 · 길이 4 뒤). */
        static constexpr size_t kFirstChunkCountOffset = kFirstChunkOffset + 8;

        static MeshAssetData makeQuad()
        {
            MeshAssetData data{};
            data._listVertex.resize( kVertexCount );
            const float32 arrPosition[kVertexCount][2] = {
                {0.0f, 0.0f},
                {1.0f, 0.0f},
                {1.0f, 1.0f},
                {0.0f, 1.0f}
            };
            for ( uint32 index = 0; index < kVertexCount; ++index )
            {
                data._listVertex[index]._arrPosition[0] = arrPosition[index][0];
                data._listVertex[index]._arrPosition[1] = arrPosition[index][1];
                data._listVertex[index]._arrNormal[2]   = 1.0f;
                data._listVertex[index]._arrUV[0]       = arrPosition[index][0];
                data._listVertex[index]._arrColor[3]    = 1.0f;
            }
            data._listIndex = vector<uint32>{ 0, 1, 2, 0, 2, 3 };
            return data;
        }

        static void addSection( MeshAssetData& inoutData ) { inoutData._listSection.push_back( MeshSection{ hashed_string( "Left" ), 0, 3, MeshViewVisibility::Both } ); }

        static void addMorph( MeshAssetData& inoutData )
        {
            MeshMorphTarget target{};
            target._name = hashed_string( "Smile" );
            MeshMorphTarget::Delta delta{};
            delta._vertexIndex = 1;
            delta._position    = float3{ 0.5f, 0.0f, 0.0f };
            target._listDelta.push_back( delta );
            inoutData._listMorphTarget.push_back( target );
        }

        /** @brief 정점 4 가 정점 0 과 같은 자리(UV 이음매)인 스킨드 사각형입니다. 모프 타깃은 정점 4 · 1 · 0 을 차례로 움직입니다. */
        static MeshAssetData makeSkinnedSeamQuad()
        {
            MeshAssetData data = makeQuad();
            data._listVertex.push_back( data._listVertex[0] );
            data._listVertex[4]._arrUV[0] = 1.0f;
            data._listIndex               = vector<uint32>{ 0, 1, 2, 4, 2, 3 };
            data._skinBinding._listInverseBind.resize( 1 );
            data._listSkinVertex.resize( data._listVertex.size() );
            MeshMorphTarget target{};
            target._name = hashed_string( "Belly" );
            for ( const uint32 vertexIndex : { 4u, 1u, 0u } )
            {
                MeshMorphTarget::Delta delta{};
                delta._vertexIndex = vertexIndex;
                delta._position._z = 1.0f + static_cast<float32>( vertexIndex );
                target._listDelta.push_back( delta );
            }
            data._listMorphTarget.push_back( target );
            return data;
        }

        static void addLOD( MeshAssetData& inoutData )
        {
            MeshLODLevel level{};
            level._error      = 0.0375f;
            level._listVertex = inoutData._listVertex;
            level._listIndex  = inoutData._listIndex;
            inoutData._listLOD.push_back( level );
        }

        static vector<uint8> makeBytes( const MeshAssetData& data )
        {
            vector<uint8> bytes;
            MeshAssetFormatTestAccess::makeBytes( data, bytes );
            return bytes;
        }

        template <typename T>
        static void patch( vector<uint8>& inoutBytes, size_t offset, const T& value )
        {
            Memory::copy( inoutBytes.data() + offset, &value, sizeof( T ) );
        }

        /** @brief 읽기가 지고 내용을 비워야 합니다. */
        static void expectRefused( const vector<uint8>& bytes )
        {
            MeshAssetData read = makeQuad();
            SW_EXPECT_FALSE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), bytes.size(), read ) );
            SW_EXPECT_TRUE( read._listVertex.empty() );
            SW_EXPECT_TRUE( read._listIndex.empty() );
            SW_EXPECT_TRUE( read._listSection.empty() );
        }
    };
} // namespace

/** @brief [MeshAssetFormatBytesTest] 구간의 날 이름(원본 머티리얼 · 메시)이 `SSRC` 덩어리로 왕복하고, 구간 수가 다른 덩어리는 깨진 파일이다 */
SW_TEST_CASE( MeshAssetFormatBytesTest, SectionSourceNamesRoundTrip )
{
    MeshAssetData data = XTestUtil::makeQuad();
    data._listSection.push_back( MeshSection{ hashed_string( "wood" ), 0, 3, MeshViewVisibility::Both, hashed_string( "Wood" ), hashed_string( "Table" ) } );
    data._listSection.push_back( MeshSection{ hashed_string( "stone" ), 3, 3, MeshViewVisibility::Both } );
    const vector<uint8> bytes = XTestUtil::makeBytes( data );
    MeshAssetData       read{};
    SW_REQUIRE_TRUE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), bytes.size(), read ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, read._listSection.size() );
    SW_EXPECT_TRUE( read._listSection[0]._sourceMaterial == hashed_string( "Wood" ) );
    SW_EXPECT_TRUE( read._listSection[0]._sourceNode == hashed_string( "Table" ) );
    SW_EXPECT_TRUE( read._listSection[1].hasSourceNames() == false );
}

/** @brief [MeshAssetFormatBytesTest] 이음매 정점(같은 위치, 다른 UV)과 이음매 변의 표시가 왕복한다 — 나머지 정점은 표시가 없다 */
SW_TEST_CASE( MeshAssetFormatBytesTest, SeamMarkRoundTrips )
{
    MeshAssetData data = XTestUtil::makeQuad();
    data._listVertex.push_back( data._listVertex[0] ); // 정점 0 과 같은 위치 · 노멀, 다른 UV
    data._listVertex[4]._arrUV[0] = 1.0f;
    data._listIndex               = vector<uint32>{ 0, 1, 2, 4, 2, 3 };
    const vector<uint8> bytes     = XTestUtil::makeBytes( data );
    MeshAssetData       read{};
    SW_REQUIRE_TRUE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), bytes.size(), read ) );
    SW_REQUIRE_EQUAL( size_t{ 5 }, read._listVertex.size() );
    SW_EXPECT_TRUE( read._listVertex[0].isOnSeam() );
    SW_EXPECT_TRUE( read._listVertex[4].isOnSeam() );
    SW_EXPECT_TRUE( read._listVertex[2].isOnSeam() ); // 이음매 변(0-2 · 4-2)의 다른 끝 — 갈리지 않았어도 이음매다
    SW_EXPECT_FALSE( read._listVertex[1].isOnSeam() );
    SW_EXPECT_FALSE( read._listVertex[3].isOnSeam() );
}

/** @brief [MeshAssetFormatBytesTest] 모든 덩어리가 왕복한다 — 읽기를 공통 도구로 옮겨도 형식은 그대로다 */
SW_TEST_CASE( MeshAssetFormatBytesTest, EveryChunkRoundTrips )
{
    MeshAssetData data = XTestUtil::makeQuad();
    XTestUtil::addSection( data );
    XTestUtil::addMorph( data );
    XTestUtil::addLOD( data );
    data._skinBinding._listInverseBind.resize( 2 );
    data._listSkinVertex.resize( XTestUtil::kVertexCount );
    data._listSkinVertex[3]._arrJoint[0] = 1;
    data._listLOD[0]._listSkinVertex.resize( XTestUtil::kVertexCount );
    const vector<uint8> bytes = XTestUtil::makeBytes( data );

    MeshAssetData read{};
    SW_REQUIRE_TRUE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), bytes.size(), read ) );
    SW_REQUIRE_EQUAL( size_t{ XTestUtil::kVertexCount }, read._listVertex.size() );
    SW_EXPECT_NEAR( 1.0f, read._listVertex[2]._arrPosition[1], 0.0f );
    SW_EXPECT_NEAR( 1.0f, read._listVertex[2]._arrUV[0], 1.0e-4f );
    SW_EXPECT_TRUE( read._listIndex == data._listIndex );
    SW_REQUIRE_EQUAL( size_t{ XTestUtil::kVertexCount }, read._listSkinVertex.size() );
    SW_EXPECT_EQUAL( uint16{ 1 }, read._listSkinVertex[3]._arrJoint[0] );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read._listSection.size() );
    SW_EXPECT_TRUE( read._listSection[0]._name == hashed_string( "Left" ) );
    SW_EXPECT_TRUE( read._listSection[0]._sourceMaterial.empty() ); // 날 이름이 없으면 `SSRC` 덩어리를 쓰지 않는다(옛 파일과 같은 바이트)
    SW_REQUIRE_EQUAL( size_t{ 1 }, read._listMorphTarget.size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read._listMorphTarget[0]._listDelta.size() );
    SW_EXPECT_NEAR( 0.5f, read._listMorphTarget[0]._listDelta[0]._position._x, 0.0f );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read._listLOD.size() );
    SW_EXPECT_NEAR( 0.0375f, read._listLOD[0]._error, 0.0f );
    SW_EXPECT_EQUAL( size_t{ XTestUtil::kVertexCount }, read._listLOD[0]._listSkinVertex.size() );
}

/**
 * @brief [MeshAssetFormatBytesTest] 쿡이 적은 단계 오차가 `.mesh` 를 지나 메시까지 비트 그대로 온다
 * @details 오차는 임포트의 단순화 결과(`ModelImportGeometry::tryMakeLODLevels`)라 다시 계산하지 않는다. 읽은 값이 어긋나면 런타임 단계가 쿡 때 잰 화면 오차와 다르다.
 */
SW_TEST_CASE( MeshAssetFormatBytesTest, LODErrorsRoundTripIntoMesh )
{
    MeshAssetData     data         = XTestUtil::makeQuad();
    constexpr float32 kArrError[2] = { 0.0125f, 0.05f };
    for ( const float32 error : kArrError )
    {
        MeshLODLevel level{};
        level._error      = error;
        level._listVertex = data._listVertex;
        level._listIndex  = data._listIndex;
        data._listLOD.push_back( level );
    }
    const vector<uint8> bytes = XTestUtil::makeBytes( data );

    MeshAssetData read{};
    SW_REQUIRE_TRUE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), bytes.size(), read ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, read._listLOD.size() );
    SW_EXPECT_EQUAL( BitUtil::floatToBits( kArrError[0] ), BitUtil::floatToBits( read._listLOD[0]._error ) );
    SW_EXPECT_EQUAL( BitUtil::floatToBits( kArrError[1] ), BitUtil::floatToBits( read._listLOD[1]._error ) );

    shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setGeometryWithTangents( std::move( read._listVertex ), std::move( read._listIndex ) ) );
    SW_REQUIRE_TRUE( mesh->setLODs( std::move( read._listLOD ) ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, mesh->getLODs().size() );
    SW_EXPECT_EQUAL( BitUtil::floatToBits( kArrError[0] ), BitUtil::floatToBits( mesh->getLODs()[0]._error ) );
    SW_EXPECT_EQUAL( BitUtil::floatToBits( kArrError[1] ), BitUtil::floatToBits( mesh->getLODs()[1]._error ) );
}

/** @brief [MeshAssetFormatBytesTest] 어느 길이로 잘려도 멈추지 않고 거절한다. 덩어리는 선택이라 덩어리 경계에서 끊긴 것만 읽힌다 */
SW_TEST_CASE( MeshAssetFormatBytesTest, EveryTruncatedLengthIsRefused )
{
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetShorterHeader" );
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetDeclaresVertices" );
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetTruncatedChunk" );
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetUnknownTruncated" );

    MeshAssetData data = XTestUtil::makeQuad();
    XTestUtil::addSection( data );
    XTestUtil::addLOD( data );
    const vector<uint8> bytes = XTestUtil::makeBytes( data );

    uint32 readCount = 0;
    for ( size_t length = 0; length < bytes.size(); ++length )
    {
        MeshAssetData read{};
        if ( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), length, read ) )
        {
            ++readCount;
            SW_EXPECT_EQUAL( size_t{ XTestUtil::kVertexCount }, read._listVertex.size() );
            continue;
        }
        SW_EXPECT_TRUE( read._listVertex.empty() );
    }
    SW_EXPECT_EQUAL( 2u, readCount ); // 덩어리 없음 · 구간만
}

/** @brief [MeshAssetFormatBytesTest] 머리와 덩어리의 꾸민 개수는 할당 전에 거절한다(잡으면 이 테스트가 메모리에서 멈춘다) */
SW_TEST_CASE( MeshAssetFormatBytesTest, CraftedCountsAreRefused )
{
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetDeclaresVertices" );
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetMalformedSection" );
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetMalformedMorph" );
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetMalformedLOD" );
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetUnknownTruncated" );
    constexpr uint32 kHuge = 0xFFFFFFFFu; // 3 의 배수라 삼각형 검사를 지난다

    const vector<uint8> plain = XTestUtil::makeBytes( XTestUtil::makeQuad() );
    for ( const size_t offset : { XTestUtil::kOffsetVertexCount, XTestUtil::kOffsetIndexCount } )
    {
        vector<uint8> crafted = plain;
        XTestUtil::patch( crafted, offset, kHuge );
        XTestUtil::expectRefused( crafted );
    }

    MeshAssetData withSection = XTestUtil::makeQuad();
    XTestUtil::addSection( withSection );
    vector<uint8> sectionCount = XTestUtil::makeBytes( withSection );
    XTestUtil::patch( sectionCount, XTestUtil::kFirstChunkCountOffset, kHuge );
    XTestUtil::expectRefused( sectionCount );

    vector<uint8> sectionNameLength = XTestUtil::makeBytes( withSection );
    XTestUtil::patch( sectionNameLength, XTestUtil::kFirstChunkCountOffset + sizeof( uint32 ), kHuge );
    XTestUtil::expectRefused( sectionNameLength );

    vector<uint8> chunkLength = XTestUtil::makeBytes( withSection );
    XTestUtil::patch( chunkLength, XTestUtil::kFirstChunkOffset + sizeof( uint32 ), kHuge );
    XTestUtil::expectRefused( chunkLength );

    MeshAssetData withMorph = XTestUtil::makeQuad();
    XTestUtil::addMorph( withMorph );
    vector<uint8> morphCount = XTestUtil::makeBytes( withMorph );
    XTestUtil::patch( morphCount, XTestUtil::kFirstChunkCountOffset, kHuge );
    XTestUtil::expectRefused( morphCount );

    // 대상 수 · 이름 길이 · 이름 "Smile" 뒤가 차이 수다.
    vector<uint8> deltaCount = XTestUtil::makeBytes( withMorph );
    XTestUtil::patch( deltaCount, XTestUtil::kFirstChunkCountOffset + sizeof( uint32 ) * 2 + 5, kHuge );
    XTestUtil::expectRefused( deltaCount );

    MeshAssetData withLOD = XTestUtil::makeQuad();
    XTestUtil::addLOD( withLOD );
    vector<uint8> levelCount = XTestUtil::makeBytes( withLOD );
    XTestUtil::patch( levelCount, XTestUtil::kFirstChunkCountOffset, kHuge );
    XTestUtil::expectRefused( levelCount );

    // 단계 수 · 임계값 뒤가 단계의 정점 수다.
    vector<uint8> levelVertexCount = XTestUtil::makeBytes( withLOD );
    XTestUtil::patch( levelVertexCount, XTestUtil::kFirstChunkCountOffset + sizeof( uint32 ) * 2, kHuge );
    XTestUtil::expectRefused( levelVertexCount );
}

/** @brief [MeshAssetFormatBytesTest] 어느 덩어리든 두 번 오면 앞의 내용을 조용히 덮거나 잇지 않고 거절한다(`LSKN` · `SSRC` 는 내용 검사만으로는 두 번째를 받았다) */
SW_TEST_CASE( MeshAssetFormatBytesTest, RepeatedChunkIsRefused )
{
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetRepeatedChunk" );
    MeshAssetData data = XTestUtil::makeQuad();
    data._listSection.push_back( MeshSection{ hashed_string( "wood" ), 0, 3, MeshViewVisibility::Both, hashed_string( "Wood" ), hashed_string( "Table" ) } );
    XTestUtil::addMorph( data );
    XTestUtil::addLOD( data );
    data._skinBinding._listInverseBind.resize( 1 );
    data._listSkinVertex.resize( XTestUtil::kVertexCount );
    data._listLOD[0]._listSkinVertex.resize( XTestUtil::kVertexCount );
    data._colorEncoding = MeshVertexColorEncoding::Float32;
    const vector<uint8> bytes = XTestUtil::makeBytes( data );

    // 덩어리 없는 같은 메시의 길이가 첫 덩어리 자리다(LOD 정점이 기본 정점과 같아 UV 경계도 같다).
    MeshAssetData withoutChunk = data;
    withoutChunk._listSection.clear();
    withoutChunk._listMorphTarget.clear();
    withoutChunk._listLOD.clear();
    withoutChunk._colorEncoding = MeshVertexColorEncoding::Unorm8;
    size_t offset               = XTestUtil::makeBytes( withoutChunk ).size();

    uint32 chunkCount = 0;
    while ( offset + 2 * sizeof( uint32 ) <= bytes.size() )
    {
        uint32 contentLength = 0;
        Memory::copy( &contentLength, bytes.data() + offset + sizeof( uint32 ), sizeof( uint32 ) );
        const size_t chunkEnd = offset + 2 * sizeof( uint32 ) + contentLength;
        SW_REQUIRE_TRUE( chunkEnd <= bytes.size() );
        vector<uint8> repeated = bytes;
        repeated.insert( repeated.end(), bytes.begin() + static_cast<ptrdiff_t>( offset ), bytes.begin() + static_cast<ptrdiff_t>( chunkEnd ) );
        XTestUtil::expectRefused( repeated );
        ++chunkCount;
        offset = chunkEnd;
    }
    SW_EXPECT_EQUAL( 6u, chunkCount ); // MRPH · SECT · SSRC · LODS · LSKN · DCOL
}

/** @brief [MeshAssetFormatBytesTest] NaN · 무한대는 어느 칸에서든 거절한다 — 위치 · UV 경계 */
SW_TEST_CASE( MeshAssetFormatBytesTest, NonFiniteValuesAreRefused )
{
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetNonFinite" );
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetInvalidUV" );
    const float32       kNaN  = std::numeric_limits<float32>::quiet_NaN();
    const vector<uint8> plain = XTestUtil::makeBytes( XTestUtil::makeQuad() );
    for ( const size_t offset : { size_t{ XTestUtil::kOffsetUVBounds }, size_t{ MeshAssetFormat::kHeaderSize } } )
    {
        vector<uint8> crafted = plain;
        XTestUtil::patch( crafted, offset, kNaN );
        XTestUtil::expectRefused( crafted );
    }
}

/**
 * @brief [MeshAssetFormatBytesTest] 스킨드 메시에 구운 용접 번호 표가 읽은 메시에서 새로 만든 표와 같고 메시까지 오며, 기하 · 모프를 바꾸면 비고, 스킨 없는 메시는 표가 없다
 * @details 변이: 쓰기가 표 대신 정점 번호를 쓰면 이음매 정점 4 의 번호가 0 이 아니고, 첫 차이를 거르지 않으면 타깃의 차이 번호가 셋이다.
 */
SW_TEST_CASE( MeshAssetFormatBytesTest, WeldTableIsBakedForSkinnedMeshes )
{
    const vector<uint8> bytes = XTestUtil::makeBytes( XTestUtil::makeSkinnedSeamQuad() );
    MeshAssetData       read{};
    SW_REQUIRE_TRUE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), bytes.size(), read ) );
    const MeshWeldTable expected = MeshWeldTable::make( read._listVertex, read._listMorphTarget );
    SW_EXPECT_TRUE( read._weldTable._listVertexToWelded == expected._listVertexToWelded );
    SW_EXPECT_TRUE( read._weldTable._listMorphFirstDelta == expected._listMorphFirstDelta );
    SW_EXPECT_TRUE( read._weldTable._listVertexToWelded == vector<uint32>( { 0u, 1u, 2u, 3u, 0u } ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read._weldTable._listMorphFirstDelta.size() );
    SW_EXPECT_TRUE( read._weldTable._listMorphFirstDelta[0] == vector<uint32>( { 0u, 1u } ) ); // 차이 2 는 정점 0 — 정점 4 와 같은 형상 정점이라 빠진다

    const vector<MeshMorphTarget> listTarget = read._listMorphTarget;
    const shared_ptr<Mesh>        mesh       = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->replaceContent( std::move( read ) ) );
    SW_EXPECT_TRUE( mesh->getWeldTable()._listVertexToWelded == expected._listVertexToWelded );
    SW_REQUIRE_TRUE( mesh->setMorphTargets( listTarget ) );
    SW_EXPECT_TRUE( mesh->getWeldTable().isEmpty() );

    MeshAssetData withMorph = XTestUtil::makeQuad();
    XTestUtil::addMorph( withMorph );
    const vector<uint8> plain = XTestUtil::makeBytes( withMorph );
    MeshAssetData       readPlain{};
    SW_REQUIRE_TRUE( MeshAssetFormatTestAccess::readFromBytes( plain.data(), plain.size(), readPlain ) );
    SW_EXPECT_TRUE( readPlain._weldTable.isEmpty() );
    SW_EXPECT_EQUAL( size_t{ 1 }, readPlain._listMorphTarget.size() );
}

/** @brief [MeshAssetFormatBytesTest] 형상 정점 번호를 건너뛰는 용접 표와, 차이 수를 넘거나 순서가 뒤바뀐 첫 차이 번호는 거절한다(읽은 번호로 배열을 바로 읽는다) */
SW_TEST_CASE( MeshAssetFormatBytesTest, CraftedWeldTableIsRefused )
{
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetWeldMapOrder" );
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetMalformedMorph" );
    const MeshAssetData data        = XTestUtil::makeSkinnedSeamQuad();
    const vector<uint8> bytes       = XTestUtil::makeBytes( data );
    const size_t        vertexCount = data._listVertex.size();
    const size_t        weldOffset  = MeshAssetFormat::kHeaderSize + vertexCount * ( MeshAssetFormat::kVertexSize + MeshAssetFormat::kSkinVertexSize ) + sizeof( uint64 ) + MeshAssetFormat::kInverseBindSize;

    vector<uint8> skipped = bytes;
    XTestUtil::patch( skipped, weldOffset + sizeof( uint16 ), uint16{ 2 } ); // 정점 1 이 형상 정점 1 을 건너뛴다
    XTestUtil::expectRefused( skipped );

    // 모프 덩어리가 마지막이라 파일 끝의 두 칸이 첫 차이 번호 0 · 1 이다.
    vector<uint8> pastDeltas = bytes;
    XTestUtil::patch( pastDeltas, bytes.size() - sizeof( uint32 ), 3u );
    XTestUtil::expectRefused( pastDeltas );
    vector<uint8> repeatedDelta = bytes;
    XTestUtil::patch( repeatedDelta, bytes.size() - sizeof( uint32 ), 0u );
    XTestUtil::expectRefused( repeatedDelta );
}

SW_TEST_FILE_END()
