#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/CharacterLODSettings.h"
#include "Engine/World/Character/Fit/CharacterMeshUtil.h"
#include "Engine/World/Character/Fit/FitPartDef.h"
#include "Engine/World/Character/Fit/FitSolver.h"
#include "Engine/World/Character/Fit/FitTables.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceMeshPart.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshAssetFormatTestAccess.h"

SW_TEST_FILE_BEGIN( TestAppearanceMeshAssembly )

using namespace sw;

// 외형 런타임 조립(언리얼 Mutable 과 같은 단계) — 체형 모프를 굽고(`AppearanceMeshPart::assemble`) 몸과 부품을 구간 있는 메시 하나로 합친다(`mergeParts`).
// 씬 · 컴포넌트 · 디바이스 없이 돈다(nogpu).

namespace
{
    struct AppearanceMeshAssemblyTestInternal
    {
        /** @brief 사각형(정점 넷 · 삼각형 둘) @p quadCount 개인 스킨드 메시입니다. 정점 i 는 x = i 에서 @p offset 만큼 옮긴 자리이고 뼈 i % 4 에 가중치 1 이다. */
        static shared_ptr<Mesh> makeQuads( uint32 quadCount, const float3& offset = float3{} )
        {
            vector<MeshVertex>     listVertex( MathUtil::multiplySize( quadCount, 4u ) );
            vector<uint32>         listIndex;
            vector<MeshSkinVertex> listSkin( listVertex.size() );
            for ( uint32 quad = 0; quad < quadCount; ++quad )
            {
                const uint32 first = quad * 4u;
                for ( uint32 corner = 0; corner < 4u; ++corner )
                {
                    MeshVertex& vertex     = listVertex[first + corner];
                    vertex._arrPosition[0] = static_cast<float>( first + corner ) + offset._x;
                    const uint32 cornerRow = corner / 2u;
                    vertex._arrPosition[1] = static_cast<float>( cornerRow ) + offset._y;
                    vertex._arrPosition[2] = offset._z;
                    vertex._arrNormal[2]   = 1.0f;
                    vertex._arrColor[3]    = 1.0f;
                    MeshSkinVertex& skin   = listSkin[first + corner];
                    skin._arrJoint[0]      = static_cast<uint16>( ( first + corner ) % 4u );
                    skin._arrWeight[0]     = 1.0f;
                }
                listIndex.insert( listIndex.end(), { first, first + 1u, first + 2u, first, first + 2u, first + 3u } );
            }
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            SW_EXPECT_TRUE( mesh->setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) ) );
            SW_EXPECT_TRUE( mesh->setSkin( std::move( listSkin ), MeshSkinBinding::makeIdentity( 4u ) ) );
            return mesh;
        }

        static ResolvedPart makePart( const hashed_string& owner, const utf8* pName )
        {
            ResolvedPart part;
            part._owner    = owner;
            part._partName = hashed_string( pName );
            return part;
        }

        /** @brief 조립 한 번의 결과입니다. */
        struct Assembled
        {
            vector<shared_ptr<Mesh>> _listMesh{};
            FitResult                _fit{};
            string                   _report{};
            bool                     _bSucceeded{ false };
        };

        static Assembled assemble( const ResolvedAppearance& resolved, const vector<AppearanceMeshPart>& listPart, const FitTables& tables, ParallelForWrapFunction pWrapper,
                                   const CharacterBoneArray& bindBones = CharacterBoneArray{} )
        {
            const ScopedParallelForWrapper wrapper{ pWrapper };
            Assembled                      result;
            result._bSucceeded = AppearanceMeshPart::assemble( nullptr, resolved, listPart, &tables, bindBones, result._listMesh, result._report, &result._fit );
            return result;
        }

        template <typename T>
        static bool isSameBytes( const vector<T>& left, const vector<T>& right )
        {
            return left.size() == right.size() && ( left.empty() || Memory::compare( left.data(), right.data(), left.size() * sizeof( T ) ) == 0 );
        }

        /** @brief 두 조립의 보고 · 피팅 결과 · 구운 메시가 바이트 단위로 같은지 봅니다. */
        static void expectSameAssembly( const Assembled& expected, const Assembled& actual )
        {
            SW_REQUIRE_TRUE( actual._bSucceeded );
            SW_EXPECT_TRUE( expected._report == actual._report );
            SW_REQUIRE_EQUAL( expected._fit._listPart.size(), actual._fit._listPart.size() );
            for ( size_t index = 0; index < expected._fit._listPart.size(); ++index )
            {
                const FitPartResult& expectedFit = expected._fit._listPart[index];
                const FitPartResult& actualFit   = actual._fit._listPart[index];
                SW_EXPECT_EQUAL( expectedFit._cutTriangleCount, actualFit._cutTriangleCount );
                SW_EXPECT_TRUE( isSameBytes( expectedFit._listVisibleBit, actualFit._listVisibleBit ) );
                SW_EXPECT_TRUE( isSameBytes( expectedFit._listVertexDelta, actualFit._listVertexDelta ) );
                SW_EXPECT_TRUE( isSameBytes( expectedFit._listVertexRegion, actualFit._listVertexRegion ) );
            }
            SW_REQUIRE_EQUAL( expected._listMesh.size(), actual._listMesh.size() );
            for ( size_t index = 0; index < expected._listMesh.size(); ++index )
            {
                SW_REQUIRE_TRUE( expected._listMesh[index] != nullptr );
                SW_REQUIRE_TRUE( actual._listMesh[index] != nullptr );
                const Mesh& expectedMesh = *expected._listMesh[index];
                const Mesh& actualMesh   = *actual._listMesh[index];
                SW_EXPECT_TRUE( isSameBytes( expectedMesh.getCPUView().getVertices(), actualMesh.getCPUView().getVertices() ) );
                SW_EXPECT_TRUE( isSameBytes( expectedMesh.getIndices(), actualMesh.getIndices() ) );
                SW_EXPECT_TRUE( isSameBytes( expectedMesh.getSkinVertices(), actualMesh.getSkinVertices() ) );
            }
        }
    };
} // namespace

/**
 * @brief [AppearanceMeshAssemblyTest] 몸 모프는 몸에만 구워지고(모프가 없는 옷은 원본을 그린다), 몸과 옷이 부품 구간 이름의 메시 하나로 합쳐지며 구운 위치가 남는지 검증
 */
SW_TEST_CASE( AppearanceMeshAssemblyTest, BakesBodyShapeThenMergesPartsIntoOneMesh )
{
    using Internal                = AppearanceMeshAssemblyTestInternal;
    const shared_ptr<Mesh> body   = Internal::makeQuads( 2u );
    const shared_ptr<Mesh> outfit = Internal::makeQuads( 1u );
    MeshMorphTarget        heavy{ hashed_string( "Heavy" ), {} };
    heavy._listDelta.push_back( MeshMorphTarget::Delta{
        0u, float3{ 0.0f, 0.0f, 2.0f },
        float3{}
    } );
    SW_REQUIRE_TRUE( body->setMorphTargets( { heavy } ) );

    ResolvedAppearance resolved;
    resolved._listMorph.push_back( ResolvedAppearance::Morph{ hashed_string{}, hashed_string( "Heavy" ), 0.5f } ); // 체형 축이 정한 몸 모프
    const ResolvedPart bodyPart   = Internal::makePart( hashed_string{}, "Body" );
    const ResolvedPart outfitPart = Internal::makePart( hashed_string( "Torso" ), "Shirt" );

    vector<AppearanceMeshPart> listPart{
        AppearanceMeshPart{  bodyPart._partName,  bodyPart._owner,   body.get(), nullptr},
        AppearanceMeshPart{outfitPart._partName, outfitPart._owner, outfit.get(), nullptr}
    };
    vector<shared_ptr<Mesh>> listBaked;
    string                   report;
    SW_REQUIRE_TRUE( AppearanceMeshPart::assemble( nullptr, resolved, listPart, nullptr, CharacterBoneArray{}, listBaked, report ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listBaked.size() ) );
    SW_REQUIRE_TRUE( listBaked[0] != nullptr );
    SW_EXPECT_TRUE( listBaked[1] == nullptr );                                                     // 옷에는 그 이름의 모프가 없다 — 바꿀 것이 없어 원본을 그린다
    SW_EXPECT_NEAR( 1.0f, listBaked[0]->getCPUView().getVertices()[0]._arrPosition[2], 1e-5f );    // 2 × 0.5 를 레스트에 구웠다
    SW_EXPECT_FALSE( listBaked[0]->findMorphTargetIndex( hashed_string( "Heavy" ) ).has_value() ); // 구운 모프는 사본에서 빠진다

    vector<MeshMergePart>           listMergePart;
    vector<CharacterLODSectionRule> listLODRule;
    listMergePart.push_back( AppearanceMeshPart::makeMergePart( bodyPart, *listBaked[0], true ) );
    AppearanceMeshPart::appendLODRules( bodyPart, listMergePart.back(), listLODRule );
    listMergePart.push_back( AppearanceMeshPart::makeMergePart( outfitPart, *outfit, false ) );
    AppearanceMeshPart::appendLODRules( outfitPart, listMergePart.back(), listLODRule );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listLODRule.size() ) );

    const CharacterLODSettings       noLevels; // 단계가 없으면 LOD 0 만 — LOD 만들기는 CharacterLODSettings 테스트가 본다
    const expected<shared_ptr<Mesh>> merged = AppearanceMeshPart::mergeParts( listMergePart, noLevels, listLODRule );
    SW_REQUIRE_TRUE( merged.has_value() );
    const Mesh& mesh = **merged;
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( mesh.getSections().size() ) );
    SW_EXPECT_TRUE( mesh.getSections()[0]._name == hashed_string( "Body" ) );
    SW_EXPECT_TRUE( mesh.getSections()[1]._name == hashed_string( "Torso.Shirt" ) );
    SW_EXPECT_EQUAL( 12u, mesh.getVertexCount() );
    SW_EXPECT_NEAR( 1.0f, mesh.getCPUView().getVertices()[0]._arrPosition[2], 1e-5f );

    // 합칠 조각이 없으면 까닭과 함께 거절한다.
    const vector<MeshMergePart>      listEmpty;
    const expected<shared_ptr<Mesh>> rejected = AppearanceMeshPart::mergeParts( listEmpty, noLevels, listLODRule );
    SW_EXPECT_FALSE( rejected.has_value() );
}

/**
 * @brief [AppearanceMeshAssemblyTest] 부품 · 정점을 워커에 나눠 피팅 · 베이크한 결과가 한 스레드의 결과와 바이트 단위로 같고, 용접 번호 표를 굽지 않은 메시는 피팅하지 않고 까닭을 알리는지 검증
 */
SW_TEST_CASE( AppearanceMeshAssemblyTest, ParallelAssembleMatchesSerialBytes )
{
    using Internal = AppearanceMeshAssemblyTestInternal;
    FitTables tables;
    SW_REQUIRE_TRUE( tables.loadFromDetachedText( R"(<FitTables>
        <Layer name="Body" order="0"/><Layer name="Shirt" order="10"/><Layer name="Coat" order="20"/>
        <Profile name="Skin" rigidity="0" coverageDistance="0.02"/>
        <Profile name="Cloth" rigidity="0" pushDistance="0.004" falloffWidth="0.05" coverageDistance="0.02"/>
        <Profile name="Leather" rigidity="0.5" pushDistance="0.003" falloffWidth="0.04" coverageDistance="0.015"/>
        <Interaction inner="Skin" outer="Cloth" operator="Cut"/><Interaction inner="Skin" outer="Cloth" operator="Push"/>
        <Interaction inner="Cloth" outer="Leather" operator="Push"/></FitTables>)",
                                                  "test" ) );
    FitPartDef bodyFit;
    FitPartDef shirtFit;
    FitPartDef coatFit;
    SW_REQUIRE_TRUE( bodyFit.loadFromDetachedText( R"(<PartFit layer="Body" profile="Skin"/>)", "body" ) );
    SW_REQUIRE_TRUE( shirtFit.loadFromDetachedText( R"(<PartFit layer="Shirt" profile="Cloth"/>)", "shirt" ) );
    SW_REQUIRE_TRUE( coatFit.loadFromDetachedText( R"(<PartFit layer="Coat" profile="Leather"/>)", "coat" ) );

    // 옷은 안쪽 겹의 삼각형 안, 조금 아래에 두어 밀어내기가 정점을 옮기게 한다(옮긴 겹의 트리를 다시 짓는다).
    // 사각형의 둘째 삼각형은 뒤집혀 첫째와 겹친다(y = x/3 ~ x/2). 첫 정점을 그 띠 밖에 둔다.
    const shared_ptr<Mesh> rawBody = Internal::makeQuads( 2u );
    const shared_ptr<Mesh> shirt   = MeshAssetFormatTestAccess::makeLoadedCopy( *Internal::makeQuads( 1u, float3{ 0.7f, 0.2f, -0.001f } ) );
    const shared_ptr<Mesh> coat    = MeshAssetFormatTestAccess::makeLoadedCopy( *Internal::makeQuads( 1u, float3{ 1.0f, 0.25f, -0.002f } ) );
    MeshMorphTarget        heavy{ hashed_string( "Heavy" ), {} };
    heavy._listDelta.push_back( MeshMorphTarget::Delta{
        4u, float3{ 0.0f, 0.0f, 2.0f },
        float3{}
    } );
    SW_REQUIRE_TRUE( rawBody->setMorphTargets( { heavy } ) );
    const shared_ptr<Mesh> body = MeshAssetFormatTestAccess::makeLoadedCopy( *rawBody );
    SW_REQUIRE_TRUE( body != nullptr && shirt != nullptr && coat != nullptr );
    ResolvedAppearance resolved;
    resolved._listMorph.push_back( ResolvedAppearance::Morph{ hashed_string{}, hashed_string( "Heavy" ), 0.5f } );

    const vector<AppearanceMeshPart> listPart{
        AppearanceMeshPart{ hashed_string( "Body" ),        hashed_string{},  body.get(),  &bodyFit},
        AppearanceMeshPart{hashed_string( "Shirt" ), hashed_string( "Torso" ), shirt.get(), &shirtFit},
        AppearanceMeshPart{ hashed_string( "Coat" ),  hashed_string( "Back" ),  coat.get(),  &coatFit}
    };
    const Internal::Assembled serial   = Internal::assemble( resolved, listPart, tables, nullptr );
    const Internal::Assembled parallel = Internal::assemble( resolved, listPart, tables, &ParallelForTestUtil::runOnWorkers );
    SW_REQUIRE_TRUE( serial._bSucceeded );
    SW_REQUIRE_EQUAL( size_t( 3 ), serial._fit._listPart.size() );
    SW_REQUIRE_EQUAL( size_t( 3 ), serial._listMesh.size() );
    Internal::expectSameAssembly( serial, parallel );
    // 코드가 지은 메시는 구운 용접 번호 표가 없다 — 실행 중에 만들지 않고 부품 이름과 함께 진다.
    vector<AppearanceMeshPart> listRawPart = listPart;
    listRawPart[0]._pMesh                  = rawBody.get();
    const Internal::Assembled refused      = Internal::assemble( resolved, listRawPart, tables, nullptr );
    SW_EXPECT_FALSE( refused._bSucceeded );
    SW_EXPECT_TRUE( refused._listMesh.empty() );
    SW_EXPECT_TRUE( refused._report.find( "Body" ) != string::npos );
    // 음성 대조: 옷 두 겹이 모두 움직여야 겹 트리를 다시 짓는 길을 탄 것이다.
    for ( size_t index = 1; index < 3; ++index )
    {
        bool bMoved = false;
        for ( const float3& delta : serial._fit._listPart[index]._listVertexDelta )
        {
            bMoved = bMoved || delta.getLengthSquared() > 0.0f;
        }
        SW_EXPECT_TRUE( bMoved );
    }
}

/**
 * @brief [AppearanceMeshAssemblyTest] 몸 수정이 숨긴 영역은 피팅이 정점 영역을 구했든(숨김 영역을 가진 옷) 구하지 않았든 몸에서 같은 삼각형을 빼는지 검증
 */
SW_TEST_CASE( AppearanceMeshAssemblyTest, ResolvedHiddenRegionDoesNotNeedTheFitTable )
{
    using Internal = AppearanceMeshAssemblyTestInternal;
    FitTables tables;
    SW_REQUIRE_TRUE( tables.loadFromDetachedText( R"(<FitTables>
        <Layer name="Body" order="0"/><Layer name="Shirt" order="10"/><Region name="Arm" bones="b0 b1 b2" minWeight="0.5"/><Region name="Nobody" group="absent"/>
        <Profile name="Skin" rigidity="0"/><Profile name="Cloth" rigidity="0"/></FitTables>)",
                                                  "test" ) );
    FitPartDef bodyFit;
    FitPartDef plainFit;
    FitPartDef hidingFit;
    SW_REQUIRE_TRUE( bodyFit.loadFromDetachedText( R"(<PartFit layer="Body" profile="Skin"/>)", "body" ) );
    SW_REQUIRE_TRUE( plainFit.loadFromDetachedText( R"(<PartFit layer="Shirt" profile="Cloth"/>)", "plain" ) );
    SW_REQUIRE_TRUE( hidingFit.loadFromDetachedText( R"(<PartFit layer="Shirt" profile="Cloth"><Hide region="Nobody"/></PartFit>)", "hiding" ) ); // 몸에 없는 영역이라 아무것도 숨기지 않는다
    CharacterBoneArray bones;
    for ( const utf8* pName : { "b0", "b1", "b2", "b3" } )
    {
        SW_REQUIRE_TRUE( bones.addBone( hashed_string( pName ), -1, float4x4::Identity ).has_value() );
    }
    const shared_ptr<Mesh> body  = MeshAssetFormatTestAccess::makeLoadedCopy( *Internal::makeQuads( 2u ) );
    const shared_ptr<Mesh> shirt = MeshAssetFormatTestAccess::makeLoadedCopy( *Internal::makeQuads( 1u, float3{ 0.0f, 0.0f, 1.0f } ) );
    ResolvedAppearance     resolved;
    resolved._listHiddenRegion.push_back( hashed_string( "Arm" ) );
    const auto assembleWith = [&]( const FitPartDef& shirtFit )
    {
        const vector<AppearanceMeshPart> listPart{
            AppearanceMeshPart{ hashed_string( "Body" ),          hashed_string{},  body.get(),  &bodyFit},
            AppearanceMeshPart{hashed_string( "Shirt" ), hashed_string( "Torso" ), shirt.get(), &shirtFit}
        };
        return Internal::assemble( resolved, listPart, tables, nullptr, bones );
    };
    const Internal::Assembled withTable    = assembleWith( hidingFit );
    const Internal::Assembled withoutTable = assembleWith( plainFit );
    SW_REQUIRE_TRUE( withTable._bSucceeded );
    Internal::expectSameAssembly( withTable, withoutTable );
    // 사각형마다 앞 삼각형(뼈 b0 · b1 · b2)만 영역 안이다. 뒤 삼각형은 b3 을 쓴다.
    const FitPartResult& bodyResult = withoutTable._fit._listPart[0];
    SW_EXPECT_EQUAL( 2u, bodyResult._cutTriangleCount );
    SW_EXPECT_FALSE( bodyResult.isTriangleVisible( 0 ) );
    SW_EXPECT_TRUE( bodyResult.isTriangleVisible( 1 ) );
    SW_EXPECT_FALSE( bodyResult.isTriangleVisible( 2 ) );
    SW_EXPECT_TRUE( bodyResult.isTriangleVisible( 3 ) );
}

/**
 * @brief [AppearanceMeshAssemblyTest] 여러 부품이 실패하면 병렬로 돌아도 보고 문장과 그 순서가 한 스레드와 같은지 검증
 */
SW_TEST_CASE( AppearanceMeshAssemblyTest, ParallelAssembleKeepsReportOrder )
{
    using Internal = AppearanceMeshAssemblyTestInternal;
    FitTables tables;
    SW_REQUIRE_TRUE( tables.loadFromDetachedText( R"(<FitTables><Layer name="Body" order="0"/><Profile name="Skin"/></FitTables>)", "test" ) );
    FitPartDef unknownLayer;
    SW_REQUIRE_TRUE( unknownLayer.loadFromDetachedText( R"(<PartFit layer="Nope" profile="Skin"/>)", "unknown" ) );

    const shared_ptr<Mesh>           mesh = Internal::makeQuads( 1u );
    const vector<AppearanceMeshPart> listPart{
        AppearanceMeshPart{ hashed_string( "First" ), hashed_string{}, mesh.get(), &unknownLayer},
        AppearanceMeshPart{hashed_string( "Second" ), hashed_string{},    nullptr,       nullptr},
        AppearanceMeshPart{ hashed_string( "Third" ), hashed_string{}, mesh.get(), &unknownLayer}
    };
    const ResolvedAppearance  resolved;
    const Internal::Assembled serial   = Internal::assemble( resolved, listPart, tables, nullptr );
    const Internal::Assembled parallel = Internal::assemble( resolved, listPart, tables, &ParallelForTestUtil::runOnWorkers );
    SW_EXPECT_FALSE( serial._bSucceeded );
    SW_EXPECT_FALSE( parallel._bSucceeded );
    SW_EXPECT_TRUE( serial._listMesh.empty() );
    SW_EXPECT_TRUE( parallel._listMesh.empty() );
    SW_EXPECT_TRUE( serial._report == parallel._report );
    const size_t first  = serial._report.find( "First" );
    const size_t second = serial._report.find( "Second" );
    const size_t third  = serial._report.find( "Third" );
    SW_EXPECT_TRUE( first < second );
    SW_EXPECT_TRUE( second < third );
    SW_EXPECT_TRUE( third != string::npos );
}

SW_TEST_FILE_END()
