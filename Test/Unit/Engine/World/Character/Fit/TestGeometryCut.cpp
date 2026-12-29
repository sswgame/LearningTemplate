#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct AppearanceGeometryTestAccess @brief `AppearanceGeometry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AppearanceGeometryTestAccess
    {
        static void extractTriangles( const AppearanceGeometry& source, vector_reference<const uint8> triangleSelectedList, AppearanceGeometry& outGeometry, vector<uint32>* pOutVertexRemaps = nullptr ) { AppearanceGeometry::extractTriangles( source, triangleSelectedList, outGeometry, pOutVertexRemaps ); }
        static void findBoundaryLoops( const AppearanceGeometry& geometry, vector<vector<uint32>>& outLoops ) { AppearanceGeometry::findBoundaryLoops( geometry, outLoops ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestGeometryCut )

using namespace sw;

// 형상 자르기(GeometryCut) — 삼각형 뽑기 · 나누기 · 붙이기 · 경계 고리 · 캡 · 닫힘 판정. 디바이스 없음(nogpu).

namespace
{
    struct GeometryCutTestUtil
    {
        /** @brief x 로 늘어선 사각형 @p quadCount 개(z = 0, 윗면 +z)입니다. 열 x 의 정점은 (x, 0) 이 2x, (x, 1) 이 2x + 1 입니다. 넓이는 사각형 수와 같습니다. */
        static AppearanceGeometry makeStrip( uint32 quadCount, float32 originX = 0.0f )
        {
            AppearanceGeometry geometry;
            for ( uint32 column = 0; column <= quadCount; ++column )
            {
                for ( uint32 row = 0; row <= 1u; ++row )
                {
                    geometry._positions.push_back( float3{ originX + static_cast<float32>( column ), static_cast<float32>( row ), 0.0f } );
                }
            }
            for ( uint32 quad = 0; quad < quadCount; ++quad )
            {
                const uint32 corner = quad * 2u;
                geometry._indices.insert( geometry._indices.end(), { corner, corner + 2u, corner + 3u, corner, corner + 3u, corner + 1u } );
            }
            return geometry;
        }

        /** @brief 선택 필드를 모두 채웁니다. 정점 v 의 법선은 +z, UV 는 (v, 0), 스킨은 본 v, 그룹은 0 이고, 삼각형 t 의 부품은 t 입니다. 모프 "m" 의 델타는 (v, 0, 0) 입니다. */
        static void fillOptionalProperties( AppearanceGeometry& inoutGeometry )
        {
            inoutGeometry._groupNames = { hashed_string( "torso" ) };
            GeometryMorphTarget morph;
            morph._name = hashed_string( "m" );
            for ( uint32 vertex = 0; vertex < inoutGeometry.getVertexCount(); ++vertex )
            {
                SkinInfluence skin;
                skin._joints[0]  = static_cast<uint16>( vertex );
                skin._weights[0] = 1.0f;
                inoutGeometry._normals.push_back( float3::UnitZ );
                inoutGeometry._uvs.push_back( float2( static_cast<float32>( vertex ), 0.0f ) );
                inoutGeometry._skins.push_back( skin );
                inoutGeometry._vertexGroups.push_back( static_cast<uint16>( 0 ) );
                morph._positionDeltas.push_back( float3{ static_cast<float32>( vertex ), 0.0f, 0.0f } );
                morph._normalDeltas.push_back( float3{ 0.0f, static_cast<float32>( vertex ), 0.0f } );
            }
            inoutGeometry._morphs.push_back( std::move( morph ) );
            for ( uint32 triangle = 0; triangle < inoutGeometry.getTriangleCount(); ++triangle )
            {
                inoutGeometry._triangleParts.push_back( static_cast<uint16>( triangle ) );
            }
        }

        /**
         * @brief 한 변 1 의 정육면체입니다. 면은 바깥에서 봤을 때 (b - a) × (c - a) 가 바깥을 향합니다.
         * @param bTop · bBottom 윗면(y = 1) · 아랫면(y = 0)을 넣을지입니다. 빼면 그 자리가 열린 경계입니다. 윗면 고리의 정점은 4..7, 아랫면 고리의 정점은 0..3 입니다.
         */
        static AppearanceGeometry makeBox( bool bTop, bool bBottom )
        {
            AppearanceGeometry geometry;
            geometry._positions = {
                float3{0.0f, 0.0f, 0.0f},
                float3{1.0f, 0.0f, 0.0f},
                float3{1.0f, 0.0f, 1.0f},
                float3{0.0f, 0.0f, 1.0f},
                float3{0.0f, 1.0f, 0.0f},
                float3{1.0f, 1.0f, 0.0f},
                float3{1.0f, 1.0f, 1.0f},
                float3{0.0f, 1.0f, 1.0f}
            };
            addQuad( geometry, 0, 4, 5, 1 ); // z = 0
            addQuad( geometry, 3, 2, 6, 7 ); // z = 1
            addQuad( geometry, 0, 3, 7, 4 ); // x = 0
            addQuad( geometry, 1, 5, 6, 2 ); // x = 1
            if ( bTop )
                addQuad( geometry, 4, 7, 6, 5 );
            if ( bBottom )
                addQuad( geometry, 0, 1, 2, 3 );
            return geometry;
        }

        static void addQuad( AppearanceGeometry& inoutGeometry, uint32 a, uint32 b, uint32 c, uint32 d )
        {
            inoutGeometry._indices.insert( inoutGeometry._indices.end(), { a, b, c, a, c, d } );
        }

        /** @brief 정사면체 모양의 닫힌 형상입니다(삼각형 넷, 감음이 맞습니다). */
        static AppearanceGeometry makeTetrahedron()
        {
            AppearanceGeometry geometry;
            geometry._positions = {
                float3{0.0f, 0.0f, 0.0f},
                float3{1.0f, 0.0f, 0.0f},
                float3{0.0f, 1.0f, 0.0f},
                float3{0.0f, 0.0f, 1.0f}
            };
            geometry._indices = { 0u, 2u, 1u, 0u, 1u, 3u, 0u, 3u, 2u, 1u, 2u, 3u };
            return geometry;
        }

        static float32 computeArea( const AppearanceGeometry& geometry )
        {
            float32 area = 0.0f;
            for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
            {
                const float3& a = geometry._positions[geometry._indices[static_cast<size_t>( triangle ) * 3]];
                const float3& b = geometry._positions[geometry._indices[static_cast<size_t>( triangle ) * 3 + 1]];
                const float3& c = geometry._positions[geometry._indices[static_cast<size_t>( triangle ) * 3 + 2]];
                area += ( b - a ).cross( c - a ).getLength() * 0.5f;
            }
            return area;
        }

        static void expectNear( const float3& expected, const float3& actual, float32 tolerance )
        {
            SW_EXPECT_NEAR( expected._x, actual._x, tolerance );
            SW_EXPECT_NEAR( expected._y, actual._y, tolerance );
            SW_EXPECT_NEAR( expected._z, actual._z, tolerance );
        }
    };
} // namespace

/**
 * @brief [GeometryCutTest] 뽑은 삼각형이 쓰는 정점만 원래 순서로 남고, 번호 표와 모든 선택 필드가 그 정점을 따라간다
 */
SW_TEST_CASE( GeometryCutTest, ExtractKeepsUsedVerticesInOriginalOrder )
{
    using Util                = GeometryCutTestUtil;
    AppearanceGeometry source = Util::makeStrip( 3 );
    Util::fillOptionalProperties( source );
    vector<uint8> selectedList( source.getTriangleCount(), SW_FALSE );
    selectedList[2] = 7; // 0 이 아니면 뽑는다
    selectedList[3] = SW_TRUE;

    AppearanceGeometry out;
    out._positions.push_back( float3{ 9.0f, 9.0f, 9.0f } ); // 받는 쪽의 옛 내용은 지운다
    vector<uint32> remaps;
    AppearanceGeometryTestAccess::extractTriangles( source, selectedList, out, &remaps );

    SW_REQUIRE_TRUE( out.isValid() );
    SW_REQUIRE_EQUAL( 4u, out.getVertexCount() );
    SW_REQUIRE_EQUAL( 2u, out.getTriangleCount() );
    const uint32 expectedRemaps[] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 1u, 2u, 3u, 0xFFFFFFFFu, 0xFFFFFFFFu };
    SW_REQUIRE_EQUAL( SW_COUNT_OF( expectedRemaps ), remaps.size() );
    for ( size_t vertex = 0; vertex < remaps.size(); ++vertex )
    {
        SW_EXPECT_EQUAL( expectedRemaps[vertex], remaps[vertex] );
    }
    const uint32 expectedIndices[] = { 0u, 2u, 3u, 0u, 3u, 1u };
    for ( size_t corner = 0; corner < SW_COUNT_OF( expectedIndices ); ++corner )
    {
        SW_EXPECT_EQUAL( expectedIndices[corner], out._indices[corner] );
    }
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( out._skins.size() ) );
    SW_EXPECT_NEAR( 1.0f, Util::computeArea( out ), 1.0e-5f );
    for ( uint32 vertex = 0; vertex < 4u; ++vertex )
    {
        const uint32 original = vertex + 2u;
        SW_EXPECT_TRUE( out._positions[vertex] == source._positions[original] );
        SW_EXPECT_NEAR( static_cast<float32>( original ), out._uvs[vertex]._x, 1.0e-6f );
        SW_EXPECT_EQUAL( static_cast<uint32>( original ), static_cast<uint32>( out._skins[vertex]._joints[0] ) );
        SW_EXPECT_NEAR( static_cast<float32>( original ), out._morphs[0]._positionDeltas[vertex]._x, 1.0e-6f );
        SW_EXPECT_NEAR( static_cast<float32>( original ), out._morphs[0]._normalDeltas[vertex]._y, 1.0e-6f );
    }
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( out._triangleParts[0] ) );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( out._triangleParts[1] ) );
    SW_EXPECT_TRUE( out.findGroup( hashed_string( "torso" ) ) == uint16{ 0 } );
}

/**
 * @brief [GeometryCutTest] 마스크가 짧으면 모자란 삼각형은 뽑지 않고, 빈 마스크는 빈 형상이다. 길이가 맞지 않는 선택 필드는 없는 것으로 친다
 */
SW_TEST_CASE( GeometryCutTest, ExtractToleratesShortMaskAndPartialProperties )
{
    using Util                = GeometryCutTestUtil;
    AppearanceGeometry source = Util::makeStrip( 2 );
    source._normals.push_back( float3::UnitZ ); // 정점 수와 맞지 않다
    AppearanceGeometry out;

    const vector<uint8> shortList( 2, SW_TRUE );
    AppearanceGeometryTestAccess::extractTriangles( source, shortList, out );
    SW_EXPECT_EQUAL( 2u, out.getTriangleCount() );
    SW_EXPECT_EQUAL( 4u, out.getVertexCount() );
    SW_EXPECT_TRUE( out._normals.empty() );
    SW_EXPECT_TRUE( out.isValid() );

    const vector<uint8> emptyList;
    vector<uint32>      remaps;
    AppearanceGeometryTestAccess::extractTriangles( source, emptyList, out, &remaps );
    SW_EXPECT_EQUAL( 0u, out.getTriangleCount() );
    SW_EXPECT_EQUAL( 0u, out.getVertexCount() );
    SW_REQUIRE_EQUAL( source._positions.size(), remaps.size() );
    SW_EXPECT_EQUAL( 0xFFFFFFFFu, remaps[0] );
}

/**
 * @brief [GeometryCutTest] 나누면 넓이와 삼각형이 보존되고, 잘린 곳의 정점만 양쪽에 하나씩 복사된다
 */
SW_TEST_CASE( GeometryCutTest, SplitConservesAreaAndDuplicatesSeamVertices )
{
    using Util                      = GeometryCutTestUtil;
    const AppearanceGeometry source = Util::makeStrip( 4 );
    vector<uint8>            severedList( source.getTriangleCount(), SW_FALSE );
    for ( uint32 triangle = 0; triangle < 4u; ++triangle )
    {
        severedList[triangle] = SW_TRUE;
    }
    AppearanceGeometry kept;
    AppearanceGeometry severed;
    AppearanceGeometry::splitByTriangleMask( source, severedList, kept, severed );

    SW_EXPECT_TRUE( kept.isValid() );
    SW_EXPECT_TRUE( severed.isValid() );
    SW_EXPECT_EQUAL( source.getTriangleCount(), kept.getTriangleCount() + severed.getTriangleCount() );
    SW_EXPECT_EQUAL( source.getVertexCount() + 2u, kept.getVertexCount() + severed.getVertexCount() ); // 잘린 열 하나(정점 둘)
    SW_EXPECT_NEAR( Util::computeArea( source ), Util::computeArea( kept ) + Util::computeArea( severed ), 1.0e-5f );
    SW_EXPECT_NEAR( 2.0f, Util::computeArea( kept ), 1.0e-5f );
    SW_EXPECT_NEAR( 2.0f, severed._positions[severed.getVertexCount() - 1]._x, 1.0e-6f ); // 떨어진 쪽의 끝은 x = 2 열
    SW_EXPECT_NEAR( 2.0f, kept._positions[0]._x, 1.0e-6f );                               // 남은 쪽의 시작도 x = 2 열
}

/**
 * @brief [GeometryCutTest] 마스크가 비거나 짧으면 없는 칸은 남는 쪽이고, 전부 표시하면 남는 쪽이 비어 있다
 */
SW_TEST_CASE( GeometryCutTest, SplitTreatsMissingMaskEntriesAsKept )
{
    using Util                      = GeometryCutTestUtil;
    const AppearanceGeometry source = Util::makeStrip( 2 );
    AppearanceGeometry       kept;
    AppearanceGeometry       severed;

    const vector<uint8> emptyList;
    AppearanceGeometry::splitByTriangleMask( source, emptyList, kept, severed );
    SW_EXPECT_EQUAL( source.getTriangleCount(), kept.getTriangleCount() );
    SW_EXPECT_EQUAL( 0u, severed.getTriangleCount() );
    SW_EXPECT_EQUAL( 0u, severed.getVertexCount() );

    const vector<uint8> shortList( 1, SW_TRUE );
    AppearanceGeometry::splitByTriangleMask( source, shortList, kept, severed );
    SW_EXPECT_EQUAL( 3u, kept.getTriangleCount() );
    SW_EXPECT_EQUAL( 1u, severed.getTriangleCount() );

    const vector<uint8> allList( source.getTriangleCount(), SW_TRUE );
    AppearanceGeometry::splitByTriangleMask( source, allList, kept, severed );
    SW_EXPECT_EQUAL( 0u, kept.getTriangleCount() );
    SW_EXPECT_EQUAL( source.getTriangleCount(), severed.getTriangleCount() );
}

/**
 * @brief [GeometryCutTest] 붙이면 인덱스가 정점 수만큼 밀리고 넓이가 더해지며, 부품 번호는 준 값이 소스의 값보다 앞선다
 */
SW_TEST_CASE( GeometryCutTest, AppendOffsetsIndicesAndFillsParts )
{
    using Util                = GeometryCutTestUtil;
    AppearanceGeometry target = Util::makeStrip( 1 );
    AppearanceGeometry source = Util::makeStrip( 2, 5.0f );
    AppearanceGeometry::appendGeometry( target, source, 7 );

    SW_REQUIRE_TRUE( target.isValid() );
    SW_EXPECT_EQUAL( 10u, target.getVertexCount() );
    SW_EXPECT_EQUAL( 6u, target.getTriangleCount() );
    SW_EXPECT_EQUAL( 4u + source._indices[0], target._indices[6] );
    SW_EXPECT_NEAR( 3.0f, Util::computeArea( target ), 1.0e-5f );
    SW_REQUIRE_EQUAL( 6u, static_cast<uint32>( target._triangleParts.size() ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( CharacterGeometryConstant::kNoPart ), static_cast<uint32>( target._triangleParts[0] ) ); // 앞쪽은 부품이 없었다
    SW_EXPECT_EQUAL( 7u, static_cast<uint32>( target._triangleParts[2] ) );

    // 번호를 주지 않으면 소스의 부품 번호를 이어 간다.
    for ( uint32 triangle = 0; triangle < source.getTriangleCount(); ++triangle )
    {
        source._triangleParts.push_back( static_cast<uint16>( 100u + triangle ) );
    }
    AppearanceGeometry::appendGeometry( target, source );
    SW_REQUIRE_TRUE( target.isValid() );
    SW_EXPECT_EQUAL( 100u, static_cast<uint32>( target._triangleParts[6] ) );
    SW_EXPECT_EQUAL( 103u, static_cast<uint32>( target._triangleParts[9] ) );
}

/**
 * @brief [GeometryCutTest] 선택 필드가 한쪽에만 있으면 없는 쪽을 기본값으로 채워 길이를 맞춘다
 */
SW_TEST_CASE( GeometryCutTest, AppendFillsMissingOptionalProperties )
{
    using Util                = GeometryCutTestUtil;
    AppearanceGeometry target = Util::makeStrip( 1 );
    AppearanceGeometry source = Util::makeStrip( 1, 5.0f );
    Util::fillOptionalProperties( source );
    AppearanceGeometry::appendGeometry( target, source );

    SW_REQUIRE_TRUE( target.isValid() );
    SW_REQUIRE_EQUAL( 8u, static_cast<uint32>( target._normals.size() ) );
    SW_EXPECT_TRUE( target._normals[0] == float3::UnitY );
    SW_EXPECT_TRUE( target._normals[4] == float3::UnitZ );
    SW_EXPECT_NEAR( 0.0f, target._uvs[3]._x, 1.0e-6f );
    SW_EXPECT_NEAR( 2.0f, target._uvs[6]._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, target._skins[0]._weights[0], 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, target._skins[4]._weights[0], 1.0e-6f );
    SW_EXPECT_EQUAL( static_cast<uint32>( CharacterGeometryConstant::kNoGroup ), static_cast<uint32>( target._vertexGroups[0] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( target._vertexGroups[4] ) );

    // 반대 방향: 필드가 있는 쪽에 없는 소스를 붙인다.
    AppearanceGeometry bare = Util::makeStrip( 1, 9.0f );
    AppearanceGeometry::appendGeometry( target, bare );
    SW_REQUIRE_TRUE( target.isValid() );
    SW_EXPECT_TRUE( target._normals[8] == float3::UnitY );
    SW_EXPECT_EQUAL( static_cast<uint32>( CharacterGeometryConstant::kNoGroup ), static_cast<uint32>( target._vertexGroups[8] ) );
}

/**
 * @brief [GeometryCutTest] 정점 그룹은 번호가 아니라 이름으로 합치고, 소스 이름 표 밖의 번호는 그룹 없음이다
 */
SW_TEST_CASE( GeometryCutTest, AppendMergesGroupsByName )
{
    using Util                = GeometryCutTestUtil;
    AppearanceGeometry target = Util::makeStrip( 1 );
    target._groupNames     = { hashed_string( "torso" ), hashed_string( "head" ) };
    target._vertexGroups.assign( target.getVertexCount(), static_cast<uint16>( 0 ) );
    AppearanceGeometry source = Util::makeStrip( 1, 5.0f );
    source._groupNames     = { hashed_string( "head" ), hashed_string( "arm" ) };
    source._vertexGroups   = { 0u, 1u, 1u, 99u }; // head, arm, arm, 표 밖

    AppearanceGeometry::appendGeometry( target, source );
    SW_REQUIRE_TRUE( target.isValid() );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( target._groupNames.size() ) );
    SW_EXPECT_TRUE( target._groupNames[2] == hashed_string( "arm" ) );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( target._vertexGroups[4] ) ); // head 는 대상의 번호 1 이다
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( target._vertexGroups[5] ) ); // arm 은 새 번호 2 다
    SW_EXPECT_EQUAL( static_cast<uint32>( CharacterGeometryConstant::kNoGroup ), static_cast<uint32>( target._vertexGroups[7] ) );
}

/**
 * @brief [GeometryCutTest] 모프는 이름으로 합치고, 한쪽에만 있는 모프의 다른 쪽 구간은 0 이다
 */
SW_TEST_CASE( GeometryCutTest, AppendMergesMorphsByName )
{
    using Util                 = GeometryCutTestUtil;
    AppearanceGeometry  target = Util::makeStrip( 1 );
    GeometryMorphTarget shared;
    shared._name = hashed_string( "shared" );
    shared._positionDeltas.assign( 4, float3::UnitX );
    GeometryMorphTarget onlyTarget;
    onlyTarget._name = hashed_string( "onlyTarget" );
    onlyTarget._positionDeltas.assign( 4, float3::UnitY );
    target._morphs.push_back( shared );
    target._morphs.push_back( onlyTarget );

    AppearanceGeometry  source = Util::makeStrip( 1, 5.0f );
    GeometryMorphTarget sharedSource;
    sharedSource._name = hashed_string( "shared" );
    sharedSource._positionDeltas.assign( 4, float3::UnitZ );
    GeometryMorphTarget onlySource;
    onlySource._name = hashed_string( "onlySource" );
    onlySource._positionDeltas.assign( 4, float3::UnitZ );
    source._morphs.push_back( sharedSource );
    source._morphs.push_back( onlySource );

    AppearanceGeometry::appendGeometry( target, source );
    SW_REQUIRE_TRUE( target.isValid() ); // 모든 모프의 길이가 합친 정점 수다
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( target._morphs.size() ) );
    const GeometryMorphTarget* pShared     = target.findMorph( hashed_string( "shared" ) );
    const GeometryMorphTarget* pOnlyTarget = target.findMorph( hashed_string( "onlyTarget" ) );
    const GeometryMorphTarget* pOnlySource = target.findMorph( hashed_string( "onlySource" ) );
    SW_REQUIRE_NOT_NULL( pShared );
    SW_REQUIRE_NOT_NULL( pOnlyTarget );
    SW_REQUIRE_NOT_NULL( pOnlySource );
    SW_EXPECT_TRUE( pShared->_positionDeltas[0] == float3::UnitX );
    SW_EXPECT_TRUE( pShared->_positionDeltas[4] == float3::UnitZ );
    SW_EXPECT_TRUE( pOnlyTarget->_positionDeltas[4] == float3::Zero );
    SW_EXPECT_TRUE( pOnlySource->_positionDeltas[0] == float3::Zero );
    SW_EXPECT_TRUE( pOnlySource->_positionDeltas[4] == float3::UnitZ );
    SW_EXPECT_TRUE( pOnlySource->_normalDeltas.empty() );
}

/**
 * @brief [GeometryCutTest] 모프의 법선 델타는 붙이는 순서와 무관하게 남는다(결함: 앞쪽에 법선 델타가 없으면 뒤 부품의 델타를 버렸다)
 */
SW_TEST_CASE( GeometryCutTest, AppendKeepsMorphNormalDeltaInEitherOrder )
{
    using Util            = GeometryCutTestUtil;
    AppearanceGeometry  a = Util::makeStrip( 1 );
    GeometryMorphTarget morphA;
    morphA._name = hashed_string( "m" );
    morphA._positionDeltas.assign( 4, float3::UnitX );
    a._morphs.push_back( morphA );

    AppearanceGeometry  b      = Util::makeStrip( 1, 5.0f );
    GeometryMorphTarget morphB = morphA;
    morphB._normalDeltas.assign( 4, float3::UnitZ );
    b._morphs.push_back( morphB );

    // 법선 델타 없는 부품 뒤에 있는 부품을 붙인다.
    AppearanceGeometry bareFirst = a;
    AppearanceGeometry::appendGeometry( bareFirst, b );
    const GeometryMorphTarget* pBareFirst = bareFirst.findMorph( hashed_string( "m" ) );
    SW_REQUIRE_NOT_NULL( pBareFirst );
    SW_REQUIRE_EQUAL( 8u, static_cast<uint32>( pBareFirst->_normalDeltas.size() ) );
    SW_EXPECT_TRUE( pBareFirst->_normalDeltas[0] == float3::Zero );
    SW_EXPECT_TRUE( pBareFirst->_normalDeltas[4] == float3::UnitZ );

    // 반대 순서.
    AppearanceGeometry normalFirst = b;
    AppearanceGeometry::appendGeometry( normalFirst, a );
    const GeometryMorphTarget* pNormalFirst = normalFirst.findMorph( hashed_string( "m" ) );
    SW_REQUIRE_NOT_NULL( pNormalFirst );
    SW_REQUIRE_EQUAL( 8u, static_cast<uint32>( pNormalFirst->_normalDeltas.size() ) );
    SW_EXPECT_TRUE( pNormalFirst->_normalDeltas[0] == float3::UnitZ );
    SW_EXPECT_TRUE( pNormalFirst->_normalDeltas[4] == float3::Zero );
}

/**
 * @brief [GeometryCutTest] 경계 고리는 삼각형 감음 방향으로 나오고, 닫힌 형상 · 빈 형상에는 고리가 없다
 */
SW_TEST_CASE( GeometryCutTest, BoundaryLoopFollowsWinding )
{
    using Util = GeometryCutTestUtil;
    vector<vector<uint32>> loops;

    AppearanceGeometry triangle;
    triangle._positions = {
        float3{0.0f, 0.0f, 0.0f},
        float3{1.0f, 0.0f, 0.0f},
        float3{0.0f, 1.0f, 0.0f}
    };
    triangle._indices = { 0u, 1u, 2u };
    AppearanceGeometryTestAccess::findBoundaryLoops( triangle, loops );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( loops.size() ) );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( loops[0].size() ) );
    SW_EXPECT_EQUAL( 0u, loops[0][0] );
    SW_EXPECT_EQUAL( 1u, loops[0][1] );
    SW_EXPECT_EQUAL( 2u, loops[0][2] );

    AppearanceGeometryTestAccess::findBoundaryLoops( Util::makeBox( false, false ), loops );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( loops.size() ) ); // 위아래 구멍

    AppearanceGeometryTestAccess::findBoundaryLoops( Util::makeTetrahedron(), loops );
    SW_EXPECT_TRUE( loops.empty() );

    const AppearanceGeometry empty{};
    AppearanceGeometryTestAccess::findBoundaryLoops( empty, loops );
    SW_EXPECT_TRUE( loops.empty() );
}

/**
 * @brief [GeometryCutTest] UV 이음매로 갈라진 정점은 한 정점으로 보여 가짜 경계를 만들지 않는다 — 고리에는 처음 본 정점 번호가 나온다
 */
SW_TEST_CASE( GeometryCutTest, BoundaryLoopWeldsUVSeam )
{
    // 사각형 둘이 가운데 열을 위치만 같은 다른 정점(2 · 3 과 4 · 5)으로 나눈다.
    AppearanceGeometry geometry;
    geometry._positions = {
        float3{0.0f, 0.0f, 0.0f},
        float3{0.0f, 1.0f, 0.0f},
        float3{1.0f, 0.0f, 0.0f},
        float3{1.0f, 1.0f, 0.0f},
        float3{1.0f, 0.0f, 0.0f},
        float3{1.0f, 1.0f, 0.0f},
        float3{2.0f, 0.0f, 0.0f},
        float3{2.0f, 1.0f, 0.0f}
    };
    geometry._indices = { 0u, 2u, 3u, 0u, 3u, 1u, 4u, 6u, 7u, 4u, 7u, 5u };

    vector<vector<uint32>> loops;
    AppearanceGeometryTestAccess::findBoundaryLoops( geometry, loops );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( loops.size() ) );
    SW_EXPECT_EQUAL( 6u, static_cast<uint32>( loops[0].size() ) );
    for ( const uint32 vertex : loops[0] )
    {
        SW_EXPECT_TRUE( vertex != 4u && vertex != 5u );
    }
}

/**
 * @brief [GeometryCutTest] 한 점에서 만나는 나비 모양은 첫 경계만 잇고(문서화한 한계), 멈추지 않거나 깨진 고리를 내지 않는다. 퇴화 삼각형은 경계가 아니다
 */
SW_TEST_CASE( GeometryCutTest, BoundaryLoopHandlesDegenerateInput )
{
    AppearanceGeometry bowtie;
    bowtie._positions = {
        float3{ 0.0f,  0.0f, 0.0f},
        float3{ 1.0f,  0.0f, 0.0f},
        float3{ 0.0f,  1.0f, 0.0f},
        float3{-1.0f,  0.0f, 0.0f},
        float3{ 0.0f, -1.0f, 0.0f}
    };
    bowtie._indices = { 0u, 1u, 2u, 0u, 3u, 4u };
    vector<vector<uint32>> loops;
    AppearanceGeometryTestAccess::findBoundaryLoops( bowtie, loops );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( loops.size() ) );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( loops[0].size() ) );

    AppearanceGeometry degenerate;
    degenerate._positions = {
        float3{0.0f, 0.0f, 0.0f},
        float3{1.0f, 0.0f, 0.0f}
    };
    degenerate._indices = { 0u, 1u, 0u };
    AppearanceGeometryTestAccess::findBoundaryLoops( degenerate, loops );
    SW_EXPECT_TRUE( loops.empty() );
}

/**
 * @brief [GeometryCutTest] 캡을 붙이면 닫히고 넓이가 구멍만큼 늘며, 캡의 감음 · 법선은 바깥을 향하고 UV 는 [0, 1] 안이다
 */
SW_TEST_CASE( GeometryCutTest, CapClosesHoleFacingOutward )
{
    using Util                   = GeometryCutTestUtil;
    const AppearanceGeometry box = Util::makeBox( false, true );
    SW_EXPECT_FALSE( AppearanceGeometry::isClosed( box ) );

    AppearanceGeometry cap;
    SW_REQUIRE_EQUAL( 1u, AppearanceGeometry::createCaps( box, cap ) );
    SW_REQUIRE_TRUE( cap.isValid() );
    SW_REQUIRE_EQUAL( 5u, cap.getVertexCount() ); // 중심 + 고리 넷(복사)
    SW_REQUIRE_EQUAL( 4u, cap.getTriangleCount() );
    SW_EXPECT_NEAR( 1.0f, Util::computeArea( cap ), 1.0e-5f );
    Util::expectNear( float3{ 0.5f, 1.0f, 0.5f }, cap._positions[0], 1.0e-5f );
    SW_EXPECT_NEAR( 0.5f, cap._uvs[0]._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, cap._uvs[0]._y, 1.0e-6f );
    for ( uint32 vertex = 0; vertex < cap.getVertexCount(); ++vertex )
    {
        Util::expectNear( float3::UnitY, cap._normals[vertex], 1.0e-5f );
        SW_EXPECT_TRUE( -1.0e-5f <= cap._uvs[vertex]._x && cap._uvs[vertex]._x <= 1.0f + 1.0e-5f );
        SW_EXPECT_TRUE( -1.0e-5f <= cap._uvs[vertex]._y && cap._uvs[vertex]._y <= 1.0f + 1.0e-5f );
    }
    for ( uint32 triangle = 0; triangle < cap.getTriangleCount(); ++triangle )
    {
        const float3& a = cap._positions[cap._indices[static_cast<size_t>( triangle ) * 3]];
        const float3& b = cap._positions[cap._indices[static_cast<size_t>( triangle ) * 3 + 1]];
        const float3& c = cap._positions[cap._indices[static_cast<size_t>( triangle ) * 3 + 2]];
        SW_EXPECT_TRUE( ( b - a ).cross( c - a )._y > 0.0f );
    }

    AppearanceGeometry closed = box;
    AppearanceGeometry::appendGeometry( closed, cap );
    SW_EXPECT_TRUE( AppearanceGeometry::isClosed( closed ) );
    SW_EXPECT_NEAR( Util::computeArea( box ) + 1.0f, Util::computeArea( closed ), 1.0e-5f );
}

/**
 * @brief [GeometryCutTest] 캡의 스킨은 고리 정점 것을 복사하고 중심은 고리 첫 정점 것이다
 */
SW_TEST_CASE( GeometryCutTest, CapCopiesSkinFromLoop )
{
    using Util             = GeometryCutTestUtil;
    AppearanceGeometry box = Util::makeBox( false, true );
    Util::fillOptionalProperties( box );
    vector<vector<uint32>> loops;
    AppearanceGeometryTestAccess::findBoundaryLoops( box, loops );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( loops.size() ) );

    AppearanceGeometry cap;
    SW_REQUIRE_EQUAL( 1u, AppearanceGeometry::createCaps( box, cap ) );
    SW_REQUIRE_EQUAL( 5u, static_cast<uint32>( cap._skins.size() ) );
    SW_EXPECT_EQUAL( loops[0][0], static_cast<uint32>( cap._skins[0]._joints[0] ) );
    for ( uint32 corner = 0; corner < 4u; ++corner )
    {
        SW_EXPECT_EQUAL( loops[0][corner], static_cast<uint32>( cap._skins[corner + 1u]._joints[0] ) );
        SW_EXPECT_TRUE( cap._positions[corner + 1u] == box._positions[loops[0][corner]] );
    }
}

/**
 * @brief [GeometryCutTest] 이음매 표시가 있으면 표시가 선 고리만 막는다 — 자른 구멍만 막고 원래 구멍(목, 소매 끝)은 둔다
 */
SW_TEST_CASE( GeometryCutTest, CapSeamFilterSelectsLoops )
{
    using Util                   = GeometryCutTestUtil;
    const AppearanceGeometry box = Util::makeBox( false, false );
    AppearanceGeometry       cap;
    SW_EXPECT_EQUAL( 2u, AppearanceGeometry::createCaps( box, cap ) );
    SW_EXPECT_EQUAL( 10u, cap.getVertexCount() );

    vector<uint8> seams( box.getVertexCount(), SW_FALSE );
    SW_EXPECT_EQUAL( 0u, AppearanceGeometry::createCaps( box, cap, &seams ) );
    SW_EXPECT_EQUAL( 0u, cap.getVertexCount() );

    seams[6] = SW_TRUE; // 윗면 고리의 정점
    SW_EXPECT_EQUAL( 1u, AppearanceGeometry::createCaps( box, cap, &seams ) );
    SW_REQUIRE_EQUAL( 5u, cap.getVertexCount() );
    SW_EXPECT_NEAR( 1.0f, cap._positions[0]._y, 1.0e-5f );

    // 표시가 고리보다 짧아도 읽지 않을 뿐 오류가 아니다.
    const vector<uint8> shortList( 2, SW_TRUE );
    SW_EXPECT_EQUAL( 1u, AppearanceGeometry::createCaps( box, cap, &shortList ) );
    SW_EXPECT_NEAR( 0.0f, cap._positions[0]._y, 1.0e-5f );
}

/**
 * @brief [GeometryCutTest] 한 줄로 늘어선 퇴화 고리도 NaN 없이 대체 법선으로 막는다. 경계가 없으면 캡도 없다
 */
SW_TEST_CASE( GeometryCutTest, CapHandlesDegenerateLoop )
{
    using Util = GeometryCutTestUtil;
    AppearanceGeometry collinear;
    collinear._positions = {
        float3{0.0f, 0.0f, 0.0f},
        float3{1.0f, 0.0f, 0.0f},
        float3{2.0f, 0.0f, 0.0f}
    };
    collinear._indices = { 0u, 1u, 2u };
    AppearanceGeometry cap;
    SW_REQUIRE_EQUAL( 1u, AppearanceGeometry::createCaps( collinear, cap ) );
    SW_REQUIRE_TRUE( cap.isValid() );
    SW_EXPECT_TRUE( cap._normals[0] == float3::UnitY );
    for ( const float2& uv : cap._uvs )
    {
        SW_EXPECT_TRUE( uv.isFinite() );
    }

    SW_EXPECT_EQUAL( 0u, AppearanceGeometry::createCaps( Util::makeTetrahedron(), cap ) );
    SW_EXPECT_EQUAL( 0u, cap.getVertexCount() );
    const AppearanceGeometry empty{};
    SW_EXPECT_EQUAL( 0u, AppearanceGeometry::createCaps( empty, cap ) );
}

/**
 * @brief [GeometryCutTest] 닫힘은 방향 있는 모서리가 각각 정확히 한 번, 반대 방향이 한 번일 때다 — 감음이 뒤집히거나 면이 겹치거나 퇴화하면 닫히지 않았다
 */
SW_TEST_CASE( GeometryCutTest, IsClosedRequiresConsistentManifold )
{
    using Util = GeometryCutTestUtil;
    SW_EXPECT_TRUE( AppearanceGeometry::isClosed( Util::makeTetrahedron() ) );
    SW_EXPECT_TRUE( AppearanceGeometry::isClosed( Util::makeBox( true, true ) ) );
    SW_EXPECT_FALSE( AppearanceGeometry::isClosed( Util::makeBox( true, false ) ) );

    const AppearanceGeometry empty{};
    SW_EXPECT_FALSE( AppearanceGeometry::isClosed( empty ) );

    AppearanceGeometry flipped = Util::makeTetrahedron();
    std::swap( flipped._indices[0], flipped._indices[1] );
    SW_EXPECT_FALSE( AppearanceGeometry::isClosed( flipped ) );

    AppearanceGeometry duplicated = Util::makeTetrahedron();
    duplicated._indices.insert( duplicated._indices.end(), { 0u, 2u, 1u } ); // 같은 면이 두 번
    SW_EXPECT_FALSE( AppearanceGeometry::isClosed( duplicated ) );

    AppearanceGeometry degenerate = Util::makeTetrahedron();
    degenerate._indices.insert( degenerate._indices.end(), { 0u, 0u, 1u } );
    SW_EXPECT_FALSE( AppearanceGeometry::isClosed( degenerate ) );
}

/**
 * @brief [GeometryCutTest] 닫힘 판정은 위치로 용접한다 — 정점을 복사해 나눠도 닫힌 형상이다
 */
SW_TEST_CASE( GeometryCutTest, IsClosedWeldsDuplicatedVertices )
{
    using Util                  = GeometryCutTestUtil;
    AppearanceGeometry geometry = Util::makeTetrahedron();
    geometry._positions.push_back( geometry._positions[0] ); // 정점 0 의 복사본 4
    geometry._indices[0] = 4u;
    SW_EXPECT_TRUE( AppearanceGeometry::isClosed( geometry ) );
}

SW_TEST_FILE_END()
