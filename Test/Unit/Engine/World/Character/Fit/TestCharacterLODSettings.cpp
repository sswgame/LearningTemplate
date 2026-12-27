#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Character/Fit/CharacterLODSettings.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include "Framework/TestCaseRegistration.h"

#include <meshoptimizer.h>

SW_TEST_FILE_BEGIN( TestCharacterLODSettings )

using namespace sw;

// 조립한 캐릭터 메시의 LOD(CharacterLODSettings::populateLODs) — 단계마다 구간이 그대로 있고 구간마다 줄며, 단계는 쓰는 정점만 스킨과 함께 가진다. 디바이스 없음(nogpu).

namespace
{
    struct CharacterLODSettingsTestInternal
    {
        static constexpr uint32 kGrid = 8u; ///< 구간 하나가 kGrid x kGrid 사각형 평면 — 안쪽 정점은 오차 없이 줄어든다

        /**
         * @brief 평면 격자 둘(구간 둘, x 로 떨어져 있다)인 스킨드 메시입니다. 구간 0 의 정점은 x < kGrid, 구간 1 은 x > kGrid 다.
         * @param bCheckerSecond 구간 1 을 바둑판 높낮이(z 0 · 1)로 만든다. 어느 정점을 지워도 모양이 바뀌어 단순화 오차가 0 보다 크다.
         */
        static shared_ptr<Mesh> makeTwoSectionGrid( bool bSkin = true, bool bCheckerSecond = false )
        {
            vector<MeshVertex>     vertices;
            vector<uint32>         indices;
            vector<MeshSkinVertex> skins;
            vector<MeshSection>    sections;
            for ( uint32 section = 0; section < 2u; ++section )
            {
                const uint32 first      = static_cast<uint32>( vertices.size() );
                const uint32 firstIndex = static_cast<uint32>( indices.size() );
                for ( uint32 y = 0; y <= kGrid; ++y )
                {
                    for ( uint32 x = 0; x <= kGrid; ++x )
                    {
                        MeshVertex vertex{};
                        vertex._positionArray[0] = static_cast<float>( x + section * ( kGrid + 2u ) );
                        vertex._positionArray[1] = static_cast<float>( y );
                        vertex._positionArray[2] = ( bCheckerSecond && section == 1u ) ? static_cast<float>( ( x + y ) % 2u ) : 0.0f;
                        vertex._normalArray[2]   = 1.0f;
                        vertex._colorArray[3]    = 1.0f;
                        vertices.push_back( vertex );
                        MeshSkinVertex skin{};
                        skin._jointArray[0]  = static_cast<uint16>( section );
                        skin._weights[0] = 1.0f;
                        skins.push_back( skin );
                    }
                }
                for ( uint32 y = 0; y < kGrid; ++y )
                {
                    for ( uint32 x = 0; x < kGrid; ++x )
                    {
                        const uint32 corner = first + y * ( kGrid + 1u ) + x;
                        indices.insert( indices.end(), { corner, corner + 1u, corner + kGrid + 2u, corner, corner + kGrid + 2u, corner + kGrid + 1u } );
                    }
                }
                MeshSection meshSection;
                meshSection._name       = hashed_string( section == 0 ? "s0" : "s1" );
                meshSection._firstIndex = firstIndex;
                meshSection._indexCount = static_cast<uint32>( indices.size() ) - firstIndex;
                sections.push_back( meshSection );
            }
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            SW_EXPECT_TRUE( mesh->setGeometryWithTangents( std::move( vertices ), std::move( indices ) ) );
            if ( bSkin )
                SW_EXPECT_TRUE( mesh->setSkin( std::move( skins ), MeshSkinBinding::makeIdentity( 2u ) ) );
            SW_EXPECT_TRUE( mesh->setSections( std::move( sections ) ) );
            return mesh;
        }

        /** @brief 울퉁불퉁한 높이(z)입니다 — 어느 정점을 지워도 모양이 조금 바뀐다. */
        static float32 bumpHeight( uint32 x, uint32 y ) { return static_cast<float32>( ( x * 7u + y * 3u ) % 5u ) * 0.05f; }

        /** @brief ( @p originX .. + @p size, 0 .. @p size ) 격자의 정점과 삼각형을 더합니다. @p bChecker 면 높이가 바둑판(0 · 1)이다. */
        static void addGrid( uint32 originX, uint32 size, const float32 ( &normals )[3], bool bChecker, vector<MeshVertex>& inoutVertices, vector<uint32>& inoutIndices )
        {
            const uint32 first = static_cast<uint32>( inoutVertices.size() );
            for ( uint32 y = 0; y <= size; ++y )
            {
                for ( uint32 x = 0; x <= size; ++x )
                {
                    MeshVertex vertex{};
                    vertex._positionArray[0] = static_cast<float32>( originX + x );
                    vertex._positionArray[1] = static_cast<float32>( y );
                    vertex._positionArray[2] = bChecker ? static_cast<float32>( ( x + y ) % 2u ) : bumpHeight( originX + x, y );
                    vertex._normalArray[0]   = normals[0];
                    vertex._normalArray[1]   = normals[1];
                    vertex._normalArray[2]   = normals[2];
                    vertex._colorArray[3]    = 1.0f;
                    inoutVertices.push_back( vertex );
                }
            }
            for ( uint32 y = 0; y < size; ++y )
            {
                for ( uint32 x = 0; x < size; ++x )
                {
                    const uint32 corner = first + y * ( size + 1u ) + x;
                    inoutIndices.insert( inoutIndices.end(), { corner, corner + 1u, corner + size + 2u, corner, corner + size + 2u, corner + size + 1u } );
                }
            }
        }

        /** @brief 위치 하나에 정점 @p count 개를 더합니다(삼각형은 부르는 쪽이 잇는다). */
        static void addVerticesAt( float32 x, float32 y, float32 z, uint32 count, vector<MeshVertex>& inoutVertices )
        {
            for ( uint32 index = 0; index < count; ++index )
            {
                MeshVertex vertex{};
                vertex._positionArray[0] = x;
                vertex._positionArray[1] = y;
                vertex._positionArray[2] = z;
                vertex._normalArray[2]   = 1.0f;
                inoutVertices.push_back( vertex );
            }
        }

        /**
         * @brief 구간 셋인 메시입니다 — 단순화가 구간 밖 정점을 보는 자리를 모두 건드린다.
         * @details s0 · s1 은 x = kGrid 열을 같은 위치 · 다른 법선으로 나눠 가진다(구간을 넘는 위치 묶음). s1 에는 떨어진 삼각형 하나(prune 조각)가 있다.
         *          s2 는 x 가 가장 큰 바둑판이다(다른 구간의 축 끝, 목표에 못 닿아 다시 줄이는 구간). 어느 구간도 쓰지 않는 정점 묶음(하나 · 둘 · 셋)이 y · z 의 끝을 갖는다.
         */
        static shared_ptr<Mesh> makeSharedSeamMesh()
        {
            constexpr float32      upArray[3]     = { 0.0f, 0.0f, 1.0f };
            constexpr float32      tiltedArray[3] = { 0.0f, 0.6f, 0.8f };
            vector<MeshVertex>     vertices;
            vector<uint32>         indices;
            vector<MeshSection>    sections;
            const utf8* const      names[3] = { "s0", "s1", "s2" };
            for ( uint32 section = 0; section < 3u; ++section )
            {
                const uint32 firstIndex = static_cast<uint32>( indices.size() );
                if ( section == 0u )
                    addGrid( 0u, kGrid, upArray, false, vertices, indices );
                if ( section == 1u )
                {
                    addGrid( kGrid, kGrid, tiltedArray, false, vertices, indices );
                    const uint32 detached = static_cast<uint32>( vertices.size() );
                    addVerticesAt( 20.0f, 20.0f, 0.1f, 1u, vertices );
                    addVerticesAt( 20.2f, 20.0f, 0.1f, 1u, vertices );
                    addVerticesAt( 20.0f, 20.2f, 0.1f, 1u, vertices );
                    indices.insert( indices.end(), { detached, detached + 1u, detached + 2u } );
                }
                if ( section == 2u )
                    addGrid( 3u * kGrid, kGrid / 2u, upArray, true, vertices, indices );
                MeshSection meshSection;
                meshSection._name       = hashed_string( names[section] );
                meshSection._firstIndex = firstIndex;
                meshSection._indexCount = static_cast<uint32>( indices.size() ) - firstIndex;
                sections.push_back( meshSection );
            }
            addVerticesAt( 5.0f, -5.0f, 0.0f, 1u, vertices ); // y 최소
            addVerticesAt( 1.0f, 1.0f, -1.0f, 2u, vertices ); // z 최소
            addVerticesAt( 2.0f, 2.0f, 9.0f, 3u, vertices );  // z 최대
            vector<MeshSkinVertex> skins( vertices.size() );
            shared_ptr<Mesh>       mesh = Mesh::create( MeshCPUAccess::Keep );
            SW_EXPECT_TRUE( mesh->setGeometryWithTangents( std::move( vertices ), std::move( indices ) ) );
            SW_EXPECT_TRUE( mesh->setSkin( std::move( skins ), MeshSkinBinding::makeIdentity( 1u ) ) );
            SW_EXPECT_TRUE( mesh->setSections( std::move( sections ) ) );
            return mesh;
        }

        /** @brief 기준 구현의 범위 하나(구간 또는 메시 전체)입니다. */
        struct ReferenceRange
        {
            CharacterLODLevelRule _rule{};
            uint32                _firstIndex{ 0 };
            uint32                _indexCount{ 0 };
            vector<uint32>        _indexList{};
            float32               _error{ 0.0f };
            bool                  _bDropped{ false };
            bool                  _bReachedTarget{ true };
        };

        /** @brief @p range 를 메시 정점 전체를 넘겨 허용 오차 @p maxError 로 단순화합니다(`CharacterLODSettings::populateLODs` 가 구간 정점만 넘기는 것의 기준). */
        static void simplifyWhole( const Mesh& mesh, float32 maxError, ReferenceRange& range )
        {
            range._indexList.clear();
            range._error          = 0.0f;
            range._bReachedTarget = true;
            if ( range._bDropped || range._indexCount == 0 )
                return;
            const vector<MeshVertex>& vertices          = mesh.getCPUView().getVertices();
            const uint32              sourceTriangleCount = range._indexCount / 3u;
            const size_t              targetCount         = MathUtil::max( static_cast<size_t>( static_cast<float32>( sourceTriangleCount ) * range._rule._triangleRatio ), size_t( 1 ) ) * 3u;
            const unsigned int        flags               = ( range._rule._bLockBorder ? meshopt_SimplifyLockBorder : 0u ) | ( range._rule._bPermissive ? meshopt_SimplifyPermissive : 0u ) |
                                           ( range._rule._bPrune ? meshopt_SimplifyPrune : 0u );
            constexpr float32 normalWeights[3] = { 0.5f, 0.5f, 0.5f };
            range._indexList.resize( range._indexCount );
            const size_t kept = meshopt_simplifyWithAttributes( range._indexList.data(), mesh.getIndices().data() + range._firstIndex, range._indexCount, &vertices[0]._positionArray[0], vertices.size(),
                                                                sizeof( MeshVertex ), &vertices[0]._normalArray[0], sizeof( MeshVertex ), normalWeights, 3, nullptr, targetCount, maxError, flags, &range._error );
            range._bReachedTarget = kept <= targetCount;
            meshopt_optimizeVertexCache( range._indexList.data(), range._indexList.data(), kept, vertices.size() );
            range._indexList.resize( kept );
        }

        /**
         * @brief `CharacterLODSettings::populateLODs` 와 같은 규칙으로 LOD 를 만들되 단순화마다 메시 정점 전체를 넘기는 기준 구현입니다.
         * @details 단계 오차 맞춤(목표에 못 닿은 범위를 닿은 범위의 최대 오차로 다시 줄인다) · 구간 규칙 · 정점 모으기를 같은 차례로 따른다.
         */
        static bool buildReferenceLODs( Mesh& inoutMesh, const CharacterLODSettings& settings, const vector<CharacterLODSectionRule>& rules )
        {
            const vector<MeshSection>&    sections = inoutMesh.getSections();
            const vector<MeshVertex>&     vertices  = inoutMesh.getCPUView().getVertices();
            const vector<MeshSkinVertex>& skins    = inoutMesh.getSkinVertices();
            vector<MeshLODLevel>          levels;
            vector<ReferenceRange>        ranges( sections.empty() ? 1u : sections.size() );
            const float32                 errorScale    = meshopt_simplifyScale( &vertices[0]._positionArray[0], vertices.size(), sizeof( MeshVertex ) );
            float32                       previousError = 0.0f;
            for ( size_t rangeIndex = 0; rangeIndex < ranges.size(); ++rangeIndex )
            {
                ranges[rangeIndex]._firstIndex = sections.empty() ? 0u : sections[rangeIndex]._firstIndex;
                ranges[rangeIndex]._indexCount = sections.empty() ? inoutMesh.getIndexCount() : sections[rangeIndex]._indexCount;
            }
            for ( size_t levelIndex = 0; levelIndex < settings._levels.size(); ++levelIndex )
            {
                const CharacterLODLevelRule& rule = settings._levels[levelIndex];
                MeshLODLevel                 level{};
                for ( size_t rangeIndex = 0; rangeIndex < ranges.size(); ++rangeIndex )
                {
                    ReferenceRange& range = ranges[rangeIndex];
                    range._rule           = rule;
                    range._bDropped       = false;
                    if ( sections.empty() )
                        continue;
                    const CharacterLODSectionRule* pSectionRule = VectorUtil::findBy<&CharacterLODSectionRule::_section>( rules, sections[rangeIndex]._name );
                    if ( pSectionRule == nullptr )
                        continue;
                    range._bDropped            = pSectionRule->_dropLevel > 0 && levelIndex + 1u >= pSectionRule->_dropLevel;
                    range._rule._triangleRatio = MathUtil::min( rule._triangleRatio * pSectionRule->_detail, 1.0f );
                    range._rule._maxError      = rule._maxError / pSectionRule->_detail;
                }
                bool    bAnyReached  = false;
                float32 reachedError = 0.0f;
                for ( ReferenceRange& range : ranges )
                {
                    simplifyWhole( inoutMesh, range._rule._maxError, range );
                    const bool bEmpty = range._bDropped || range._indexCount == 0;
                    if ( bEmpty || range._bReachedTarget == false )
                        continue;
                    bAnyReached  = true;
                    reachedError = MathUtil::max( reachedError, range._error );
                }
                if ( bAnyReached )
                {
                    for ( ReferenceRange& range : ranges )
                    {
                        if ( range._bReachedTarget == false && range._error > reachedError )
                            simplifyWhole( inoutMesh, reachedError, range );
                    }
                }
                float32        relativeError = 0.0f;
                vector<uint32> levelIndices;
                for ( const ReferenceRange& range : ranges )
                {
                    if ( sections.empty() == false )
                        level._sectionRanges.push_back( MeshLODSectionRange{ static_cast<uint32>( levelIndices.size() ), static_cast<uint32>( range._indexList.size() ) } );
                    levelIndices.insert( levelIndices.end(), range._indexList.begin(), range._indexList.end() );
                    relativeError = MathUtil::max( relativeError, range._error );
                }
                level._error  = MathUtil::max( relativeError * errorScale, previousError );
                previousError = level._error;
                vector<uint32> newIndices( vertices.size(), constant::invalid_index::kUint32 );
                for ( uint32& index : levelIndices )
                {
                    if ( newIndices[index] == constant::invalid_index::kUint32 )
                    {
                        newIndices[index] = static_cast<uint32>( level._vertexList.size() );
                        level._vertexList.push_back( vertices[index] );
                        if ( skins.empty() == false )
                            level._skinVertices.push_back( skins[index] );
                    }
                    index = newIndices[index];
                }
                level._indexList = levelIndices;
                levels.push_back( std::move( level ) );
            }
            return inoutMesh.setLODs( std::move( levels ) );
        }

        /** @brief 두 메시의 낮은 단계(인덱스 · 정점 · 범위 · 오차)가 비트까지 같은지 봅니다. */
        static void expectSameLODs( const Mesh& expected, const Mesh& actual )
        {
            SW_REQUIRE_EQUAL( expected.getLODCount(), actual.getLODCount() );
            SW_EXPECT_TRUE( expected.getLODIndices() == actual.getLODIndices() );
            for ( size_t lodIndex = 0; lodIndex < expected.getLODs().size(); ++lodIndex )
            {
                const MeshLOD& lhs = expected.getLODs()[lodIndex];
                const MeshLOD& rhs = actual.getLODs()[lodIndex];
                SW_EXPECT_TRUE( lhs._error == rhs._error );
                SW_EXPECT_EQUAL( lhs._firstIndex, rhs._firstIndex );
                SW_EXPECT_EQUAL( lhs._indexCount, rhs._indexCount );
                SW_EXPECT_EQUAL( lhs._firstVertex, rhs._firstVertex );
                SW_EXPECT_EQUAL( lhs._vertexCount, rhs._vertexCount );
                SW_REQUIRE_EQUAL( lhs._sectionRanges.size(), rhs._sectionRanges.size() );
                for ( size_t section = 0; section < lhs._sectionRanges.size(); ++section )
                {
                    SW_EXPECT_EQUAL( lhs._sectionRanges[section]._firstIndex, rhs._sectionRanges[section]._firstIndex );
                    SW_EXPECT_EQUAL( lhs._sectionRanges[section]._indexCount, rhs._sectionRanges[section]._indexCount );
                }
            }
            const vector<MeshVertex>& expectedList = expected.getCPUView().getLODVertices();
            const vector<MeshVertex>& actualList   = actual.getCPUView().getLODVertices();
            SW_REQUIRE_EQUAL( expectedList.size(), actualList.size() );
            for ( size_t vertex = 0; vertex < expectedList.size(); ++vertex )
            {
                for ( size_t axis = 0; axis < 3u; ++axis )
                {
                    SW_EXPECT_TRUE( expectedList[vertex]._positionArray[axis] == actualList[vertex]._positionArray[axis] );
                    SW_EXPECT_TRUE( expectedList[vertex]._normalArray[axis] == actualList[vertex]._normalArray[axis] );
                }
            }
        }
    };
} // namespace

/**
 * @brief [CharacterMeshLODTest] 단계마다 구간 범위가 LOD 0 구간 순서로 이어지고 구간마다 삼각형이 줄며, 단계 정점은 그 단계가 쓰는 것만 스킨과 함께 있고 구간끼리 섞이지 않는지 검증
 */
SW_TEST_CASE( CharacterMeshLODTest, LevelsKeepSectionsAndOnlyTheirVertices )
{
    using Internal                           = CharacterLODSettingsTestInternal;
    const shared_ptr<Mesh> mesh              = Internal::makeTwoSectionGrid();
    const uint32           lod0IndexCount    = mesh->getIndexCount();
    const uint32           lod0VertexCount   = mesh->getVertexCount();
    const uint32           sectionIndexCount = mesh->getSections()[0]._indexCount;

    CharacterLODSettings settings;
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( R"(<CharacterLODSettings><Level triangle_ratio="0.5" max_error="0.01" lock_border="true" permissive="false" prune="false"/><Level triangle_ratio="0.2" max_error="0.05" lock_border="false" permissive="true" prune="false"/></CharacterLODSettings>)",
                                                    "test" ) );
    SW_REQUIRE_TRUE( CharacterLODSettings::populateLODs( *mesh, settings, {} ) );
    SW_REQUIRE_EQUAL( 3u, mesh->getLODCount() );
    SW_EXPECT_EQUAL( mesh->getCPUView().getLODVertices().size(), mesh->getLODSkinVertices().size() );

    uint32  previousIndexCount = lod0IndexCount;
    float32 previousError      = 0.0f;
    for ( const MeshLOD& lod : mesh->getLODs() )
    {
        // 단계 오차는 단순화가 낸 메시 공간 거리이고 단계가 낮아질수록 줄지 않는다(`Mesh::selectLOD` 가 첫 초과에서 멈춘다).
        SW_EXPECT_TRUE( lod._error >= previousError );
        previousError = lod._error;
        // 구간 범위는 단계 안에서 LOD 0 구간 순서로 빈틈없이 이어진다.
        SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( lod._sectionRanges.size() ) );
        SW_EXPECT_EQUAL( lod._firstIndex, lod._sectionRanges[0]._firstIndex );
        SW_EXPECT_EQUAL( lod._sectionRanges[0]._firstIndex + lod._sectionRanges[0]._indexCount, lod._sectionRanges[1]._firstIndex );
        SW_EXPECT_EQUAL( lod._indexCount, lod._sectionRanges[0]._indexCount + lod._sectionRanges[1]._indexCount );
        SW_EXPECT_TRUE( lod._indexCount < previousIndexCount );
        SW_EXPECT_TRUE( lod._vertexCount < lod0VertexCount );
        previousIndexCount = lod._indexCount;
        for ( uint32 section = 0; section < 2u; ++section )
        {
            const MeshLODSectionRange& range = lod._sectionRanges[section];
            SW_EXPECT_TRUE( 0u < range._indexCount && range._indexCount < sectionIndexCount );
            for ( uint32 index = range._firstIndex; index < range._firstIndex + range._indexCount; ++index )
            {
                // 인덱스 값은 정점 흐름 번호다 — 이 단계의 정점 범위 안이고, 그 정점은 같은 구간의 것이다(스킨 뼈도 따라왔다).
                const uint32 vertex = mesh->getLODIndices()[index - lod0IndexCount];
                SW_REQUIRE_TRUE( lod._firstVertex <= vertex && vertex < lod._firstVertex + lod._vertexCount );
                const uint32 local = vertex - lod0VertexCount;
                SW_EXPECT_EQUAL( section == 0u, mesh->getCPUView().getLODVertices()[local]._positionArray[0] < static_cast<float>( Internal::kGrid + 1u ) );
                SW_EXPECT_EQUAL( static_cast<uint16>( section ), mesh->getLODSkinVertices()[local]._jointArray[0] );
            }
        }
    }
}

/**
 * @brief [CharacterMeshLODTest] 구간 규칙 — `_dropLevel` 의 구간은 그 단계부터 범위가 비고, `_detail` 이 큰 구간은 같은 단계에서 삼각형을 더 남기는지 검증
 */
SW_TEST_CASE( CharacterMeshLODTest, SectionRulesDropAndProtectSections )
{
    using Internal = CharacterLODSettingsTestInternal;
    CharacterLODSettings settings;
    settings._levels.push_back( CharacterLODLevelRule{ 0.5f, 0.01f, true, false, false } );
    settings._levels.push_back( CharacterLODLevelRule{ 0.2f, 0.05f, true, false, false } );

    const shared_ptr<Mesh> plain = Internal::makeTwoSectionGrid();
    SW_REQUIRE_TRUE( CharacterLODSettings::populateLODs( *plain, settings, {} ) );
    const shared_ptr<Mesh>                ruled = Internal::makeTwoSectionGrid();
    const vector<CharacterLODSectionRule> rules{
        CharacterLODSectionRule{hashed_string( "s0" ), 1.0f, 2u},
        CharacterLODSectionRule{hashed_string( "s1" ), 2.0f, 0u}
    };
    SW_REQUIRE_TRUE( CharacterLODSettings::populateLODs( *ruled, settings, rules ) );
    SW_REQUIRE_EQUAL( 3u, ruled->getLODCount() );

    // s0: LOD 1 은 그대로 줄고, LOD 2 부터 비어 그리지 않는다.
    SW_EXPECT_TRUE( ruled->getLODs()[0]._sectionRanges[0]._indexCount > 0u );
    SW_EXPECT_EQUAL( 0u, ruled->getLODs()[1]._sectionRanges[0]._indexCount );
    // s1: 비율이 두 배라 규칙 없는 메시보다 LOD 1 삼각형이 많다.
    SW_EXPECT_TRUE( ruled->getLODs()[0]._sectionRanges[1]._indexCount > plain->getLODs()[0]._sectionRanges[1]._indexCount );
}

/**
 * @brief [CharacterMeshLODTest] 허용 오차에 막혀 목표 비율에 못 닿은 구간이 단계 오차를 끌어올리지 않는지 검증 — 목표에 닿은 구간(평면)의 오차로 다시 줄여 삼각형을 더 남긴다
 */
SW_TEST_CASE( CharacterMeshLODTest, UnreachedSectionDoesNotRaiseLevelError )
{
    using Internal = CharacterLODSettingsTestInternal;
    // 구간 1(바둑판)은 비율을 작게(`_detail` 0.1), 허용 오차를 크게 받아 목표에 못 닿은 채 오차가 커진다. 구간 0(평면)은 오차 없이 목표에 닿는다.
    CharacterLODSettings settings;
    settings._levels.push_back( CharacterLODLevelRule{ 0.5f, 0.05f, true, false, false } );
    const CharacterLODSectionRule checkerRule{ hashed_string( "s1" ), 0.1f, 0u };

    // 대조: 평면 구간을 빼면 목표에 닿은 구간이 없어 바둑판이 낸 오차가 단계 오차다.
    const shared_ptr<Mesh> alone = Internal::makeTwoSectionGrid( true, true );
    SW_REQUIRE_TRUE( CharacterLODSettings::populateLODs( *alone, settings, {
                                                                            CharacterLODSectionRule{ hashed_string( "s0" ), 1.0f, 1u },
                                                                            checkerRule
    } ) );
    SW_REQUIRE_EQUAL( 2u, alone->getLODCount() );
    const MeshLOD& aloneLOD = alone->getLODs()[0];
    SW_REQUIRE_TRUE( aloneLOD._error > 0.0f );

    const shared_ptr<Mesh> mixed = Internal::makeTwoSectionGrid( true, true );
    SW_REQUIRE_TRUE( CharacterLODSettings::populateLODs( *mixed, settings, { checkerRule } ) );
    SW_REQUIRE_EQUAL( 2u, mixed->getLODCount() );
    const MeshLOD& mixedLOD = mixed->getLODs()[0];
    SW_EXPECT_TRUE( mixedLOD._error < aloneLOD._error );
    SW_EXPECT_TRUE( mixedLOD._sectionRanges[1]._indexCount > aloneLOD._sectionRanges[1]._indexCount );
    SW_EXPECT_TRUE( mixedLOD._sectionRanges[0]._indexCount > 0u );
}

/**
 * @brief [CharacterMeshLODTest] 단계가 낮아질수록 비율이 작아지지 않는 표는 거절하고 비는지 검증
 */
SW_TEST_CASE( CharacterMeshLODTest, SettingsRejectNonDecreasingLevels )
{
    SW_EXPECT_LOG( "CharacterMeshLOD.SettingsLevelInvalid" );
    CharacterLODSettings settings;
    SW_EXPECT_FALSE( settings.loadFromDetachedText( R"(<CharacterLODSettings><Level triangle_ratio="0.5" max_error="0.01" lock_border="true" permissive="false" prune="false"/><Level triangle_ratio="0.6" max_error="0.01" lock_border="true" permissive="false" prune="false"/></CharacterLODSettings>)",
                                                    "test" ) );
    SW_EXPECT_TRUE( settings._levels.empty() );
}

/**
 * @brief [CharacterMeshLODTest] 스킨 없는 모프 메시의 고정 스킨 원본은 같은 원본이면 한 벌을 나누고, 구간 · LOD(단계 스킨 포함)가 따라오는지 검증
 */
SW_TEST_CASE( CharacterMeshLODTest, RigidSkinSourceIsSharedAndKeepsSectionsAndLevels )
{
    using Internal              = CharacterLODSettingsTestInternal;
    const shared_ptr<Mesh> mesh = Internal::makeTwoSectionGrid( false );
    MeshMorphTarget        target;
    target._name = hashed_string( "smile" );
    target._deltas.push_back( MeshMorphDelta{} );
    SW_REQUIRE_TRUE( mesh->setMorphTargets( { target } ) );
    CharacterLODSettings settings;
    settings._levels.push_back( CharacterLODLevelRule{ 0.5f, 0.01f, true, false, false } );
    SW_REQUIRE_TRUE( CharacterLODSettings::populateLODs( *mesh, settings, {} ) );

    const shared_ptr<Mesh> rigid = Mesh::acquireRigidSkinSource( *mesh );
    SW_EXPECT_TRUE( rigid == Mesh::acquireRigidSkinSource( *mesh ) ); // 유닛마다 사본이 아니다
    SW_EXPECT_TRUE( rigid->hasSkin() );
    SW_EXPECT_EQUAL( 1u, rigid->getMorphTargetCount() );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( rigid->getSections().size() ) );
    SW_REQUIRE_EQUAL( mesh->getLODCount(), rigid->getLODCount() );
    SW_EXPECT_EQUAL( rigid->getCPUView().getLODVertices().size(), rigid->getLODSkinVertices().size() );
    const MeshLOD& expected = mesh->getLODs()[0];
    const MeshLOD& actual   = rigid->getLODs()[0];
    SW_EXPECT_EQUAL( expected._indexCount, actual._indexCount );
    SW_EXPECT_EQUAL( expected._sectionRanges[1]._firstIndex, actual._sectionRanges[1]._firstIndex );
    SW_EXPECT_TRUE( mesh->getLODIndices() == rigid->getLODIndices() );
    SW_EXPECT_TRUE( actual._jointList == vector<uint16>{ 0 } ); // 사본 단계의 스킨은 본 0 하나다
}

/**
 * @brief [CharacterMeshLODTest] 구간마다 그 구간이 쓰는 정점만 단순화에 넘겨도 메시 전체를 넘긴 것과 단계가 비트까지 같은지 검증
 *        — 구간을 넘는 위치 묶음, 다른 구간 · 쓰지 않는 정점이 가진 축 끝, prune 조각, 경계 잠금 · permissive 조합, 목표에 못 닿아 다시 줄이는 구간
 */
SW_TEST_CASE( CharacterMeshLODTest, RangeVerticesMatchWholeMeshSimplification )
{
    using Internal = CharacterLODSettingsTestInternal;
    CharacterLODSettings settingsLoose;
    settingsLoose._levels.push_back( CharacterLODLevelRule{ 0.5f, 0.02f, true, false, false } );
    settingsLoose._levels.push_back( CharacterLODLevelRule{ 0.25f, 0.05f, false, true, true } );
    settingsLoose._levels.push_back( CharacterLODLevelRule{ 0.1f, 0.3f, false, true, true } );
    CharacterLODSettings settingsLocked;
    settingsLocked._levels.push_back( CharacterLODLevelRule{ 0.5f, 0.05f, true, false, true } );
    settingsLocked._levels.push_back( CharacterLODLevelRule{ 0.2f, 0.2f, true, true, false } );
    const vector<CharacterLODSectionRule> rules{ CharacterLODSectionRule{ hashed_string( "s2" ), 0.1f, 0u } };

    for ( const CharacterLODSettings* pSettings : { &settingsLoose, &settingsLocked } )
    {
        for ( const bool bRuled : { false, true } )
        {
            const vector<CharacterLODSectionRule> usedRules = bRuled ? rules : vector<CharacterLODSectionRule>{};
            const shared_ptr<Mesh>                whole        = Internal::makeSharedSeamMesh();
            const shared_ptr<Mesh>                ranged       = Internal::makeSharedSeamMesh();
            SW_REQUIRE_TRUE( Internal::buildReferenceLODs( *whole, *pSettings, usedRules ) );
            SW_REQUIRE_TRUE( CharacterLODSettings::populateLODs( *ranged, *pSettings, usedRules ) );
            Internal::expectSameLODs( *whole, *ranged );
        }
    }
}

SW_TEST_FILE_END()
