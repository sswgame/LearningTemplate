// SceneHLODMeshCookerTest — 합친 HLOD 대리를 쿠킹 때 씬마다 메시 하나(대리 컴포넌트마다 구간 하나)로 합치고, 쿠킹본의 대리는 그 구간을 그리는 인스턴스 메시가 된다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Cook/SceneHLODMeshCooker.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/Streaming/SceneCellSplitter.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshAssetFormatTestAccess.h"
#include "Unit/Engine/Rendering/Visual/Component/InstancedMeshComponentTestAccess.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"

SW_TEST_FILE_BEGIN( TestSceneHLODMeshCooker )

using namespace sw;

namespace
{
    struct SceneHLODMeshCookerTestUtil
    {
        static string makeMesh( const utf8* pID, const utf8* pMesh, const utf8* pPosition )
        {
            StringBuilder<constant::buffer::kMax1024> builder;
            builder.appendFormat( "<node id=\"%#\" name=\"M%#\"><GameObject _schemaVersion=\"0\" _name=\"M%#\" _bActive=\"true\"><_listComponent><MeshComponent _localPosition=\"%#\" _localRotation=\"0,0,0\" "
                                  "_localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _meshID=\"%#\" _bStatic=\"true\" _bVisible=\"true\" /></_listComponent></GameObject></node>",
                                  pID, pID, pID, pPosition, pMesh );
            return builder.toString();
        }

        /** @brief 도형 @p pMesh 하나가 합친 메시에 더하는 인덱스 수입니다(가장 낮은 LOD). */
        static uint32 getMergedIndexCount( const utf8* pMesh )
        {
            const shared_ptr<Mesh> mesh = PrimitiveMeshBuilder::getOrCreatePrimitive( pMesh );
            if ( mesh == nullptr )
                return 0;
            return mesh->getLODs().empty() ? mesh->getIndexCount() : mesh->getLODs().back()._indexCount;
        }

        /** @brief 10 m 셀 스트리밍 씬 — 셀 (0,0) 에 상자 · 공, 셀 (2,0) 에 상자 둘을 놓고 합치는 상한이 2 다. 나눈 문서를 돌려줍니다. */
        static bool loadSplitScene( const test::ScopedScratchDomain& domain, SceneDocument& outDoc )
        {
            test::SceneSettingsFixture settings{};
            settings._bStreaming                   = true;
            settings._maxCellLoadsPerFrame         = 8;
            settings._addToWorldBudgetMicroseconds = 2000;
            settings._cellSize                     = 10;
            settings._loadingRadius                = 10;
            settings._extraAttributes              = "_hlodMergeMaxInstanceCount=\"2\"";
            const string scene                     = test::SceneXMLTestUtil::makeGameObjectsXML( "HLODMesh", { makeMesh( "1", "Cube", "2,0,2" ), makeMesh( "2", "Sphere", "5,0,5" ), makeMesh( "3", "Cube", "22,0,2" ), makeMesh( "4", "Cube", "26,0,6" ) }, settings );
            return FileUtil::writeFile( domain.makeDiskPath( "hlodmesh.scene.xml" ), scene ).has_value() && outDoc.loadFromFile( domain.makeDiskPath( "hlodmesh.scene.xml" ) ) &&
                   SceneCellSplitter::split( SceneEngineSubsystems::makeFromBoundEngine(), outDoc, "hlodmesh.scene.xml" );
        }
    };
    using Util = SceneHLODMeshCookerTestUtil;
} // namespace

/** @brief [SceneHLODMeshCookerTest] 메시 경로는 쿠킹한 씬 옆이고, 쿠킹한 씬 경로가 아니면 비어 있다 */
SW_TEST_CASE( SceneHLODMeshCookerTest, MeshPathSitsNextToTheCookedScene )
{
    SW_EXPECT_EQUAL( string( "game/a/maps/town.hlod.mesh" ), SceneHLODMeshCooker::makeMeshPath( "game/a/maps/town.scene.bin" ) );
    SW_EXPECT_TRUE( SceneHLODMeshCooker::makeMeshPath( "game/a/maps/town.prefab.bin" ).empty() );
}

/**
 * @brief [SceneHLODMeshCookerTest] 합친 대리 컴포넌트마다 구간 하나이고, 바꾼 문서를 지으면 합친 메시 컴포넌트 없이 그 구간을 그리는 인스턴스 메시가 같은 자리에 선다
 * @details 구간 이름은 두 작업(메시 · 씬)이 따로 만든다 — 어긋나면 쿠킹본의 대리가 그려지지 않는다. 변이: 어느 한쪽의 이름 규칙을 바꾸면 구간 찾기 단언이 진다.
 */
SW_TEST_CASE( SceneHLODMeshCookerTest, ProxiesDrawSectionsOfOneCookedMesh )
{
    const test::ScopedScratchDomain domain;
    SceneDocument                   doc{};
    SW_REQUIRE_TRUE( Util::loadSplitScene( domain, doc ) );

    MeshAssetData data{};
    SW_REQUIRE_TRUE( SceneHLODMeshCooker::buildMesh( SceneEngineSubsystems::makeFromBoundEngine(), doc, "hlodmesh.scene.xml", data ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, data._listSection.size() ); // 셀 둘, 머티리얼 하나씩
    SW_EXPECT_EQUAL( static_cast<size_t>( Util::getMergedIndexCount( "Cube" ) * 3 + Util::getMergedIndexCount( "Sphere" ) ), data._listIndex.size() );
    vector<uint8> bytes;
    MeshAssetFormatTestAccess::makeBytes( data, bytes );
    MeshAssetData readBack{};
    SW_REQUIRE_TRUE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), bytes.size(), readBack ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, readBack._listSection.size() );

    // 대리가 그릴 메시를 실제로 두고 먼저 받아 쥔다 — 없는 파일의 비동기 로드는 이 테스트가 끝난 뒤 다른 테스트에 경고를 낸다.
    StringBuilder<constant::buffer::kMax256> meshIDBuilder;
    meshIDBuilder.appendFormat( "%#/hlodmesh.hlod.mesh", test::ScopedScratchDomain::kDomain );
    const string meshID( meshIDBuilder.view() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "hlodmesh.hlod.mesh" ), bytes.data(), bytes.size() ).has_value() );
    const shared_ptr<Mesh> mesh = MeshCache::load( meshID, MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh != nullptr );
    const optional<uint32> replaced = SceneHLODMeshCooker::replaceMergedProxies( doc, meshID );
    SW_REQUIRE_TRUE( replaced.has_value() );
    SW_EXPECT_EQUAL( 2u, *replaced );
    const optional<uint32> again = SceneHLODMeshCooker::replaceMergedProxies( doc, meshID );
    SW_EXPECT_TRUE( again.has_value() && *again == 0u ); // 바꿀 것이 남지 않았다

    Scene scene{ "HLODMesh" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager& objects = *scene.getObjectManager();
    for ( const utf8* pName : { "HLOD_0_0", "HLOD_2_0" } )
    {
        const GameObject* pProxy = objects.findGameObjectByName( hashed_string( pName ) );
        SW_REQUIRE_NOT_NULL( pProxy );
        for ( const Component* pComponent : pProxy->getComponents() )
        {
            const bool bInstanced = pComponent != nullptr && pComponent->getTypeInfo() == InstancedMeshComponent::StaticType();
            SW_EXPECT_TRUE( bInstanced == false || static_cast<const InstancedMeshComponent*>( pComponent )->isMerged() == false ); // 부품을 남긴 대리가 없다
        }
        const InstancedMeshComponent* pInstanced = pProxy->getComponent<InstancedMeshComponent>();
        SW_REQUIRE_NOT_NULL( pInstanced );
        SW_EXPECT_EQUAL( meshID, InstancedMeshComponentTestAccess::getMeshID( *pInstanced ) );
        SW_REQUIRE_EQUAL( size_t{ 1 }, InstancedMeshComponentTestAccess::getInstances( *pInstanced ).size() );
        bool bSectionFound = false;
        for ( const MeshSection& section : data._listSection )
        {
            bSectionFound = bSectionFound || section._name == InstancedMeshComponentTestAccess::getSectionName( *pInstanced );
        }
        SW_EXPECT_TRUE( bSectionFound );
    }
    const InstancedMeshComponent* pSecond = objects.findGameObjectByName( hashed_string( "HLOD_2_0" ) )->getComponent<InstancedMeshComponent>();
    SW_EXPECT_NEAR( 24.0f, InstancedMeshComponentTestAccess::getInstances( *pSecond )[0]._position._x, 1e-4f ); // (22 + 26) / 2
}

SW_TEST_FILE_END()
