// StreamingHLODCookTest — 씬 스트리밍 (라) HLOD 굽기: 셀을 나눌 때 조각마다 정적 메시를 인스턴스 메시로 모은 대리 씬 오브젝트(늘 올라 있음)를 굽고 조각에 그 파일 id 를 적는다.
// 움직이는 메시 · 숨긴 메시 · 늘 올라 있는 씬 오브젝트는 대리에 들지 않고, 인스턴스 자리는 원본의 월드 자리다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/Streaming/SceneCellSplitter.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Rendering/Visual/Component/InstancedMeshComponentTestAccess.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

SW_TEST_FILE_BEGIN( TestStreamingHLODCook )

using namespace sw;

namespace
{
    struct StreamingHLODCookTestUtil
    {
        static string makeMesh( const utf8* pID, const utf8* pName, const utf8* pMesh, const utf8* pPosition, const utf8* pScale, const utf8* pStatic, const utf8* pVisible = "true",
                                const utf8* pObjectFlags = "" )
        {
            StringBuilder<constant::buffer::kMax1024> builder;
            builder.appendFormat( "<node id=\"%#\" name=\"%#\"><GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"true\"%#><_listComponent><MeshComponent _localPosition=\"%#\" _localRotation=\"0,0,0\" "
                                  "_localScale=\"%#\" _attachOwner=\"None\" _attachComponent=\"None\" _meshID=\"%#\" _bStatic=\"%#\" _bVisible=\"%#\" /></_listComponent></GameObject></node>",
                                  pID, pName, pName, pObjectFlags, pPosition, pScale, pMesh, pStatic, pVisible );
            return builder.toString();
        }

        /**
         * @brief 10 m 셀 스트리밍 씬 — 셀 (0,0) 에 정적 Rock1 · Rock2(같은 메시), 셀 (1,0) 에 움직이는 Lamp 와 숨긴 정적 Ghost, 셀 (2,0) 에 스케일 2 인 정적 Barrel,
         *        늘 올라 있는 정적 Ground(원점 셀)입니다.
         */
        static void writeScene( const test::ScopedScratchDomain& domain, uint32 mergeMaxInstanceCount = 0 )
        {
            StringBuilder<constant::buffer::kMax64> mergeAttribute;
            mergeAttribute.appendFormat( "_hlodMergeMaxInstanceCount=\"%#\"", mergeMaxInstanceCount );
            test::SceneSettingsFixture settings{};
            settings._bStreaming                   = true;
            settings._maxCellLoadsPerFrame         = 8;
            settings._addToWorldBudgetMicroseconds = 2000;
            settings._cellSize                     = 10;
            settings._loadingRadius                = 10;
            settings._extraAttributes              = mergeAttribute.view();
            const string scene                     = test::SceneXMLTestUtil::makeGameObjectsXML( "HLODCook",
                                                                                { makeMesh( "1", "Rock1", "Cube", "2,0,2", "1,1,1", "true" ), makeMesh( "2", "Rock2", "Cube", "5,0,5", "1,1,1", "true" ),
                                                                                  makeMesh( "3", "Lamp", "Cube", "15,0,5", "1,1,1", "false" ), makeMesh( "4", "Ghost", "Cube", "16,0,5", "1,1,1", "true", "false" ),
                                                                                  makeMesh( "5", "Barrel", "Sphere", "25,0,5", "2,2,2", "true" ),
                                                                                  makeMesh( "6", "Ground", "Cube", "1,0,1", "1,1,1", "true", "true", " _bAlwaysLoaded=\"true\"" ) },
                                                                                settings );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "hlod.scene.xml" ), scene ).has_value() );
        }

        /** @brief @p object 의 합친 대리(부품을 가진 인스턴스 메시)입니다. 없으면 nullptr 입니다. */
        static const InstancedMeshComponent* findMerged( const GameObject& object )
        {
            for ( const Component* pComponent : object.getComponents() )
            {
                const bool bInstanced = pComponent != nullptr && pComponent->getTypeInfo() == InstancedMeshComponent::StaticType();
                if ( bInstanced && static_cast<const InstancedMeshComponent*>( pComponent )->isMerged() )
                    return static_cast<const InstancedMeshComponent*>( pComponent );
            }
            return nullptr;
        }

        static const SceneDocument::StreamingCell* findCell( const SceneDocument& doc, int32 x )
        {
            for ( const SceneDocument::StreamingCell& cell : doc._listStreamingCell )
            {
                if ( cell._cell == StreamingCellCoord{ x, 0 } )
                    return &cell;
            }
            return nullptr;
        }
    };
    using Util = StreamingHLODCookTestUtil;
} // namespace

/** @brief [StreamingHLODCookTest] 씬 쿠킹이 글로 아는 칸 이름(`SceneMeshKeys`)이 메시 형식의 실제 칸이다 — 멤버 이름을 바꾸면 여기서 진다 */
SW_TEST_CASE( StreamingHLODCookTest, CookKeysArePropertiesOfTheMeshTypes )
{
    struct TypeKeys
    {
        const TypeInfo*     _pType;
        vector<const utf8*> _listKey;
    };
    const TypeKeys arrTypeKeys[] = {
        { MeshComponent::StaticType(),
          { SceneMeshKeys::kMeshID, SceneMeshKeys::kMaterialPath, SceneMeshKeys::kSectionName, SceneMeshKeys::kRenderFlags, SceneMeshKeys::kStatic, SceneMeshKeys::kVisible, SceneMeshKeys::kCustomData0,
            SceneMeshKeys::kCustomData1, SceneMeshKeys::kLocalPosition, SceneMeshKeys::kLocalRotation, SceneMeshKeys::kLocalScale } },
        { InstancedMeshComponent::StaticType(),
          { SceneMeshKeys::kMeshID, SceneMeshKeys::kMaterialPath, SceneMeshKeys::kSectionName, SceneMeshKeys::kRenderFlags, SceneMeshKeys::kInstanceList, SceneMeshKeys::kPartList } },
        { InstancedMeshTransform::StaticType(), { SceneMeshKeys::kPosition, SceneMeshKeys::kRotation, SceneMeshKeys::kScale } },
        { HLODMeshPart::StaticType(), { SceneMeshKeys::kMeshID, SceneMeshKeys::kSectionName, SceneMeshKeys::kPosition, SceneMeshKeys::kRotation, SceneMeshKeys::kScale } },
    };
    for ( const TypeKeys& typeKeys : arrTypeKeys )
    {
        SW_REQUIRE_NOT_NULL( typeKeys._pType );
        for ( const utf8* pKey : typeKeys._listKey )
        {
            SW_EXPECT_TRUE_MSG( typeKeys._pType->findProperty( hashed_string( pKey ) ) != nullptr, pKey );
        }
    }
}

/** @brief [StreamingHLODCookTest] 정적 메시가 있는 조각만 대리를 받고, 대리는 늘 올라 있는 기본 씬 오브젝트이며 조각이 그 파일 id 를 가리킨다 */
SW_TEST_CASE( StreamingHLODCookTest, SplitBuildsProxyPerFragmentWithStaticMeshes )
{
    const test::ScopedScratchDomain domain;
    Util::writeScene( domain );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "hlod.scene.xml" ) ) );
    SW_REQUIRE_TRUE( SceneCellSplitter::split( SceneEngineSubsystems::makeFromBoundEngine(), doc, "hlod.scene.xml" ) );

    SW_REQUIRE_EQUAL( size_t{ 3 }, doc._listStreamingCell.size() );
    const SceneDocument::StreamingCell* pFirst      = Util::findCell( doc, 0 );
    const SceneDocument::StreamingCell* pMovingCell = Util::findCell( doc, 1 );
    const SceneDocument::StreamingCell* pScaled     = Util::findCell( doc, 2 );
    SW_REQUIRE_TRUE( pFirst != nullptr && pMovingCell != nullptr && pScaled != nullptr );
    SW_EXPECT_TRUE( pFirst->_hlodFileID != 0 );
    SW_EXPECT_EQUAL( uint64{ 0 }, pMovingCell->_hlodFileID ); // 움직이는 메시와 숨긴 메시뿐이다
    SW_EXPECT_TRUE( pScaled->_hlodFileID != 0 );
    // 조각의 경계는 씬 오브젝트의 월드 크기다(스케일 2 인 통은 24 ~ 26) — 움직이는 메시도 몸이라 잰다.
    SW_EXPECT_NEAR( 24.0f, pScaled->_contentBounds._minX, 0.1f );
    SW_EXPECT_NEAR( 26.0f, pScaled->_contentBounds._maxX, 0.1f );
    SW_EXPECT_TRUE( pMovingCell->_contentBounds.isValid() );
    SW_EXPECT_TRUE( pFirst->_hlodFileID != pScaled->_hlodFileID );

    // 기본 목록: Ground + 대리 둘. 대리의 파일 id 는 씬 오브젝트와 겹치지 않는다.
    uint32 proxyCount = 0;
    for ( const SceneDocument::GameObjectNode& node : doc._listGameObjectNode )
    {
        const bool bProxy = node._fileID == pFirst->_hlodFileID || node._fileID == pScaled->_hlodFileID;
        proxyCount += bProxy ? 1u : 0u;
        SW_EXPECT_TRUE( bProxy == false || node._fileID > 6 );
    }
    SW_EXPECT_EQUAL( 2u, proxyCount );
    SW_EXPECT_EQUAL( size_t{ 3 }, doc._listGameObjectNode.size() );
}

/** @brief [StreamingHLODCookTest] 대리를 지으면 (메시, 머티리얼, 구간)마다 인스턴스 메시 하나이고 인스턴스 자리 · 스케일은 원본의 월드 값이며, 대리는 늘 올라 있다 */
SW_TEST_CASE( StreamingHLODCookTest, ProxyInstancesUseWorldPlacement )
{
    const test::ScopedScratchDomain domain;
    Util::writeScene( domain );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "hlod.scene.xml" ) ) );
    SW_REQUIRE_TRUE( SceneCellSplitter::split( SceneEngineSubsystems::makeFromBoundEngine(), doc, "hlod.scene.xml" ) );

    Scene scene{ "HLODCook" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager& objects = *scene.getObjectManager();
    const GameObject*  pFirst  = objects.findGameObjectByName( hashed_string( "HLOD_0_0" ) );
    const GameObject*  pScaled = objects.findGameObjectByName( hashed_string( "HLOD_2_0" ) );
    SW_REQUIRE_TRUE( pFirst != nullptr && pScaled != nullptr );
    SW_EXPECT_TRUE( pFirst->isAlwaysLoaded() );
    SW_EXPECT_TRUE( objects.findGameObjectByName( hashed_string( "HLOD_1_0" ) ) == nullptr );

    const InstancedMeshComponent* pFirstInstances = pFirst->getComponent<InstancedMeshComponent>();
    SW_REQUIRE_NOT_NULL( pFirstInstances );
    SW_EXPECT_EQUAL( string( "Cube" ), InstancedMeshComponentTestAccess::getMeshID( *pFirstInstances ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, InstancedMeshComponentTestAccess::getInstances( *pFirstInstances ).size() );
    SW_EXPECT_NEAR( 2.0f, InstancedMeshComponentTestAccess::getInstances( *pFirstInstances )[0]._position._x, 1e-4f );
    SW_EXPECT_NEAR( 5.0f, InstancedMeshComponentTestAccess::getInstances( *pFirstInstances )[1]._position._z, 1e-4f );

    const InstancedMeshComponent* pScaledInstances = pScaled->getComponent<InstancedMeshComponent>();
    SW_REQUIRE_NOT_NULL( pScaledInstances );
    SW_EXPECT_EQUAL( string( "Sphere" ), InstancedMeshComponentTestAccess::getMeshID( *pScaledInstances ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, InstancedMeshComponentTestAccess::getInstances( *pScaledInstances ).size() );
    SW_EXPECT_NEAR( 25.0f, InstancedMeshComponentTestAccess::getInstances( *pScaledInstances )[0]._position._x, 1e-4f );
    SW_EXPECT_NEAR( 2.0f, InstancedMeshComponentTestAccess::getInstances( *pScaledInstances )[0]._scale._y, 1e-4f );
}

/**
 * @brief [StreamingHLODCookTest] 합치는 상한 이하로 놓인 메시는 머티리얼마다 합친 메시 하나(부품을 가진 `InstancedMeshComponent`)로, 하나뿐인 머티리얼은 인스턴스로 둔다
 * @details 셀 (0,0) 의 바위 둘(같은 메시, 상한 2)은 부품 둘인 합친 메시가 되고 중심에 놓인다. 셀 (2,0) 은 통 하나라 합칠 것이 없다.
 */
SW_TEST_CASE( StreamingHLODCookTest, RareMeshesMergeByMaterial )
{
    const test::ScopedScratchDomain domain;
    Util::writeScene( domain, 2 );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "hlod.scene.xml" ) ) );
    SW_REQUIRE_TRUE( SceneCellSplitter::split( SceneEngineSubsystems::makeFromBoundEngine(), doc, "hlod.scene.xml" ) );

    Scene scene{ "HLODCook" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager& objects = *scene.getObjectManager();
    const GameObject*  pFirst  = objects.findGameObjectByName( hashed_string( "HLOD_0_0" ) );
    const GameObject*  pScaled = objects.findGameObjectByName( hashed_string( "HLOD_2_0" ) );
    SW_REQUIRE_TRUE( pFirst != nullptr && pScaled != nullptr );

    const InstancedMeshComponent* pMerged = Util::findMerged( *pFirst );
    SW_REQUIRE_NOT_NULL( pMerged );
    SW_REQUIRE_EQUAL( size_t{ 2 }, InstancedMeshComponentTestAccess::getParts( *pMerged ).size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, InstancedMeshComponentTestAccess::getInstances( *pMerged ).size() );
    SW_EXPECT_NEAR( 3.5f, InstancedMeshComponentTestAccess::getInstances( *pMerged )[0]._position._x, 1e-4f ); // (2 + 5) / 2
    SW_EXPECT_NEAR( -1.5f, InstancedMeshComponentTestAccess::getParts( *pMerged )[0]._position._x, 1e-4f );
    SW_EXPECT_NEAR( 1.5f, InstancedMeshComponentTestAccess::getParts( *pMerged )[1]._position._z, 1e-4f );
    SW_EXPECT_TRUE( Util::findMerged( *pScaled ) == nullptr );
    SW_EXPECT_NOT_NULL( pScaled->getComponent<InstancedMeshComponent>() );
}

/**
 * @brief [StreamingHLODCookTest] 합친 대리는 워커가 부품을 합친 뒤 도착 단계에서 배치를 얻고, 그 메시는 부품 둘의 인덱스를 모두 가진다
 * @details 변이: 합치기를 낸 뒤 기다리기를 걸지 않거나 끝난 결과를 가져가지 않으면 배치가 끝내 나타나지 않는다.
 */
SW_TEST_CASE( StreamingHLODCookTest, MergedProxyDrawsAfterWorkerMerge )
{
    const shared_ptr<Mesh> cube = PrimitiveMeshBuilder::getOrCreatePrimitive( "Cube" );
    SW_REQUIRE_NOT_NULL( cube );
    const test::ScopedScratchDomain domain;
    Util::writeScene( domain, 2 );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "hlod.scene.xml" ) ) );
    SW_REQUIRE_TRUE( SceneCellSplitter::split( SceneEngineSubsystems::makeFromBoundEngine(), doc, "hlod.scene.xml" ) );

    const test::ScopedDeterministicRunPolicy liveRun{ false }; // 합치기가 낸 자리에서 끝나지 않고 워커로 간다
    Scene                                    scene{ "HLODCook" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    PrimitiveRegistry& registry = scene.getObjectManager()->getPrimitiveRegistry();
    engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().waitLoadTasks( "StreamingHLODCookTest" );
    registry.updateAssetWaiters( GameSeconds{ 0.0f } );

    bool bMergedDrawn = false;
    for ( const PrimitiveInstanceEntry& entry : registry.getInstanceEntries() )
    {
        const Mesh* const pMesh = entry._pBatch != nullptr ? entry._pBatch->getRawMesh() : nullptr;
        bMergedDrawn            = bMergedDrawn || ( pMesh != nullptr && pMesh->getIndexCount() == cube->getIndexCount() * 2 );
    }
    SW_EXPECT_TRUE( bMergedDrawn );
}

/** @brief [StreamingHLODCookTest] 부품 합치기 — 정점은 부품 자리로 옮고 노멀은 단위 길이로 남으며, 거울 스케일은 감김을 뒤집는다. 없는 구간은 더하지 않고 알린다 */
SW_TEST_CASE( StreamingHLODCookTest, PartsAppendIntoOneMesh )
{
    const shared_ptr<Mesh> cube = PrimitiveMeshBuilder::getOrCreatePrimitive( "Cube" );
    SW_REQUIRE_NOT_NULL( cube );
    HLODMeshPart part;
    part._position = float3{ 10.0f, 0.0f, 0.0f };
    part._scale    = float3{ 2.0f, 1.0f, 1.0f };
    vector<MeshVertex> listVertex;
    vector<uint32>     listIndex;
    SW_REQUIRE_TRUE( InstancedMeshComponent::appendPart( part, *cube, listVertex, listIndex ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( cube->getIndexCount() ), listIndex.size() );
    const size_t firstVertexCount = listVertex.size();
    float32      minX             = MathUtil::kMaxFloat;
    float32      maxX             = -MathUtil::kMaxFloat;
    for ( const MeshVertex& vertex : listVertex )
    {
        minX = MathUtil::min( minX, vertex._arrPosition[0] );
        maxX = MathUtil::max( maxX, vertex._arrPosition[0] );
        SW_EXPECT_NEAR( 1.0f, vertex.getNormal().getLength(), 1e-4f );
    }
    const float32 cubeWidth = cube->getLocalBoundsMax()._x - cube->getLocalBoundsMin()._x;
    SW_EXPECT_NEAR( 10.0f - cubeWidth, minX, 1e-4f );
    SW_EXPECT_NEAR( 10.0f + cubeWidth, maxX, 1e-4f );

    HLODMeshPart mirrored;
    mirrored._scale = float3{ -1.0f, 1.0f, 1.0f };
    SW_REQUIRE_TRUE( InstancedMeshComponent::appendPart( mirrored, *cube, listVertex, listIndex ) );
    SW_EXPECT_EQUAL( firstVertexCount * 2, listVertex.size() );
    // 거울상도 바깥을 본다 — 첫 삼각형의 기하 노멀이 정점 노멀과 같은 쪽이다.
    const size_t firstMirrored = static_cast<size_t>( cube->getIndexCount() );
    const auto   position      = [&listVertex, &listIndex]( size_t index )
    {
        const MeshVertex& vertex = listVertex[listIndex[index]];
        return vertex.getPosition();
    };
    const MeshVertex& corner = listVertex[listIndex[firstMirrored]];
    const float3      originalNormal = listVertex[listIndex[0]].getNormal();
    const float3      originalFace = ( position( 1 ) - position( 0 ) ).cross( position( 2 ) - position( 0 ) );
    const float3      mirroredNormal = corner.getNormal();
    const float3      mirroredFace = ( position( firstMirrored + 1 ) - position( firstMirrored ) ).cross( position( firstMirrored + 2 ) - position( firstMirrored ) );
    SW_EXPECT_EQUAL( originalFace.dot( originalNormal ) > 0.0f, mirroredFace.dot( mirroredNormal ) > 0.0f );

    HLODMeshPart missing;
    missing._sectionName = hashed_string( "NoSuchSection" );
    SW_EXPECT_FALSE( InstancedMeshComponent::appendPart( missing, *cube, listVertex, listIndex ) );
    SW_EXPECT_EQUAL( firstVertexCount * 2, listVertex.size() );
}

/** @brief [StreamingHLODCookTest] 셀에 든 인스턴스 메시(씬 인스턴스를 묶은 것)도 인스턴스마다 대리에 들고, 같은 메시의 정적 메시와 한 묶음이다 */
SW_TEST_CASE( StreamingHLODCookTest, InstancedMeshesJoinTheProxy )
{
    const test::ScopedScratchDomain           domain;
    StringBuilder<constant::buffer::kMax4096> text;
    text.append( "<gameObjects>" );
    text.append( Util::makeMesh( "1", "Rock", "Cube", "2,0,2", "1,1,1", "true" ) );
    text.append( "<node id=\"2\" name=\"Props\"><GameObject _schemaVersion=\"0\" _name=\"Props\" _bActive=\"true\"><_listComponent><InstancedMeshComponent _localPosition=\"4,0,4\" "
                 "_attachOwner=\"None\" _attachComponent=\"None\" _meshID=\"Cube\"><_listInstance><InstancedMeshTransform _position=\"0,0,0\" /><InstancedMeshTransform _position=\"1,0,0\" _scale=\"2,2,2\" />"
                 "</_listInstance></InstancedMeshComponent></_listComponent></GameObject></node></gameObjects>" );
    test::SceneSettingsFixture settings{};
    settings._bStreaming                   = true;
    settings._maxCellLoadsPerFrame         = 8;
    settings._addToWorldBudgetMicroseconds = 2000;
    settings._cellSize                     = 10;
    settings._loadingRadius                = 10;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "hlodinstanced.scene.xml" ), test::SceneXMLTestUtil::makeMinimal( "HLODInstanced", text.view(), settings ) ).has_value() );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "hlodinstanced.scene.xml" ) ) );
    SW_REQUIRE_TRUE( SceneCellSplitter::split( SceneEngineSubsystems::makeFromBoundEngine(), doc, "hlodinstanced.scene.xml" ) );

    Scene scene{ "HLODInstanced" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    const GameObject* pProxy = scene.getObjectManager()->findGameObjectByName( hashed_string( "HLOD_0_0" ) );
    SW_REQUIRE_NOT_NULL( pProxy );
    const InstancedMeshComponent* pInstances = pProxy->getComponent<InstancedMeshComponent>();
    SW_REQUIRE_NOT_NULL( pInstances );
    SW_REQUIRE_EQUAL( size_t{ 3 }, InstancedMeshComponentTestAccess::getInstances( *pInstances ).size() );
    SW_EXPECT_NEAR( 4.0f, InstancedMeshComponentTestAccess::getInstances( *pInstances )[1]._position._x, 1e-4f );
    SW_EXPECT_NEAR( 5.0f, InstancedMeshComponentTestAccess::getInstances( *pInstances )[2]._position._x, 1e-4f );
    SW_EXPECT_NEAR( 2.0f, InstancedMeshComponentTestAccess::getInstances( *pInstances )[2]._scale._x, 1e-4f );
}

/**
 * @brief [StreamingHLODCookTest] 대리는 원본의 패스 · 레이어 값으로 묶음을 가르고 그 값을 옮긴다 — 그림자를 끈 바위는 대리에서도 그림자를 드리우지 않는다
 * @details 셀 (0,0) 에 같은 메시의 바위 셋(하나는 기본, 둘은 그림자 끔 · 레이어 2)을 둔다. 상한 0 이면 값마다 인스턴스 메시 하나, 상한 2 면 그림자 끈 둘만 합친 메시 하나가 된다.
 */
SW_TEST_CASE( StreamingHLODCookTest, ProxyKeepsSourceRenderFlags )
{
    const auto makeRock = []( const utf8* pID, const utf8* pPosition, bool bNoShadow )
    {
        StringBuilder<constant::buffer::kMax1024> builder;
        builder.appendFormat( "<node id=\"%#\" name=\"Rock%#\"><GameObject _schemaVersion=\"0\" _name=\"Rock%#\" _bActive=\"true\"><_listComponent><MeshComponent _localPosition=\"%#\" "
                              "_attachOwner=\"None\" _attachComponent=\"None\" _meshID=\"Cube\" _bStatic=\"true\">%#</MeshComponent></_listComponent></GameObject></node>",
                              pID, pID, pID, pPosition, bNoShadow ? "<_renderFlags _bCastShadow=\"false\" _renderLayerMask=\"2\" />" : "" );
        return builder.toString();
    };
    for ( const uint32 mergeMaxInstanceCount : { 0u, 2u } )
    {
        const test::ScopedScratchDomain           domain;
        StringBuilder<constant::buffer::kMax4096> text;
        text.append( "<gameObjects>" ).append( makeRock( "1", "2,0,2", false ) ).append( makeRock( "2", "4,0,4", true ) ).append( makeRock( "3", "6,0,6", true ) ).append( "</gameObjects>" );
        StringBuilder<constant::buffer::kMax64> mergeAttribute;
        mergeAttribute.appendFormat( "_hlodMergeMaxInstanceCount=\"%#\"", mergeMaxInstanceCount );
        test::SceneSettingsFixture settings{};
        settings._bStreaming                   = true;
        settings._maxCellLoadsPerFrame         = 8;
        settings._addToWorldBudgetMicroseconds = 2000;
        settings._cellSize                     = 10;
        settings._loadingRadius                = 10;
        settings._extraAttributes              = mergeAttribute.view();
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "hlodflags.scene.xml" ), test::SceneXMLTestUtil::makeMinimal( "HLODFlags", text.view(), settings ) ).has_value() );
        SceneDocument doc{};
        SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "hlodflags.scene.xml" ) ) );
        SW_REQUIRE_TRUE( SceneCellSplitter::split( SceneEngineSubsystems::makeFromBoundEngine(), doc, "hlodflags.scene.xml" ) );

        Scene scene{ "HLODFlags" };
        SW_REQUIRE_TRUE( scene.instantiate( doc ) );
        const GameObject* pProxy = scene.getObjectManager()->findGameObjectByName( hashed_string( "HLOD_0_0" ) );
        SW_REQUIRE_NOT_NULL( pProxy );
        uint32 castShadowCount = 0;
        uint32 noShadowCount   = 0;
        uint32 mergedCount     = 0;
        for ( const Component* pComponent : pProxy->getComponents() )
        {
            const bool bInstanced = pComponent != nullptr && pComponent->getTypeInfo() == InstancedMeshComponent::StaticType();
            if ( bInstanced == false )
                continue;
            const InstancedMeshComponent& instances = *static_cast<const InstancedMeshComponent*>( pComponent );
            const bool                    bMerged   = instances.isMerged();
            const PrimitiveRenderFlags&   flags     = InstancedMeshComponentTestAccess::getRenderFlags( instances );
            const size_t                  count     = bMerged ? InstancedMeshComponentTestAccess::getParts( instances ).size() : InstancedMeshComponentTestAccess::getInstances( instances ).size();
            mergedCount += bMerged ? 1u : 0u;
            SW_EXPECT_EQUAL( flags._bCastShadow ? 1u : 2u, flags._renderLayerMask );
            SW_EXPECT_TRUE( bMerged == false || flags._bCastShadow == false ); // 그림자를 드리우는 바위는 하나뿐이라 합치지 않는다
            ( flags._bCastShadow ? castShadowCount : noShadowCount ) += static_cast<uint32>( count );
        }
        SW_EXPECT_EQUAL( 1u, castShadowCount );
        SW_EXPECT_EQUAL( 2u, noShadowCount );
        SW_EXPECT_EQUAL( mergeMaxInstanceCount == 0 ? 0u : 1u, mergedCount );
    }
}

SW_TEST_FILE_END()
