// MeshComponentSectionTest — 구간 이름은 지정한 메시의 구간이다. 메시 id 가 빈 컴포넌트는 기본 도형에서 구간을 찾지 않고 실행 중 지정을 기다린다.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"

SW_TEST_FILE_BEGIN( TestMeshComponentSection )

using namespace sw;

/**
 * @brief [MeshComponentSectionTest] 메시 id 없이 구간 이름만 있으면 기본 도형을 잡지 않고(구간 없음 오류도 없다) 그리지 않으며, 실행 중 지정한 메시의 그 구간을 그린다. 구간 이름이 없으면 기본 도형 그대로다
 * @details 스플라인 길은 같은 오브젝트의 메시 컴포넌트(`slot<k>`)에 메시를 나중에 건다 — 그 앞에 기본 도형에서 구간을 찾으면 오류가 나고 큐브가 한 프레임 보인다.
 */
SW_TEST_CASE( MeshComponentSectionTest, SectionWaitsForTheAssignedMesh )
{
    const test::ScopedScratchDomain domain;
    const string                    sceneXML = test::SceneXMLTestUtil::makeMinimalSceneXML( "Section",
                                                                                            "<gameObjects>"
                                                                                            "<node id=\"1\" name=\"Slot\"><GameObject _schemaVersion=\"0\" _name=\"Slot\" _bActive=\"true\"><_listComponent><MeshComponent _localPosition=\"0,0,0\" "
                                                                                            "_localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _sectionName=\"slot1\" _bVisible=\"true\" /></_listComponent></GameObject></node>"
                                                                                            "<node id=\"2\" name=\"Plain\"><GameObject _schemaVersion=\"0\" _name=\"Plain\" _bActive=\"true\"><_listComponent><MeshComponent _localPosition=\"0,0,0\" "
                                                                                            "_localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bVisible=\"true\" /></_listComponent></GameObject></node>"
                                                                                            "</gameObjects>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "section.scene.xml" ), sceneXML ).has_value() );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "section.scene.xml" ) ) );
    Scene scene{ "Section" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager& objects = *scene.getObjectManager();

    const GameObject* const pPlain = objects.findGameObjectByName( hashed_string( "Plain" ) );
    SW_REQUIRE_NOT_NULL( pPlain );
    SW_EXPECT_TRUE( pPlain->getComponent<MeshComponent>()->getMesh() != nullptr ); // 구간 이름이 없으면 기본 도형

    GameObject* const pSlot = objects.findGameObjectByName( hashed_string( "Slot" ) );
    SW_REQUIRE_NOT_NULL( pSlot );
    MeshComponent* const pMesh = pSlot->getComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    SW_EXPECT_TRUE( pMesh->getMesh() == nullptr ); // 기본 도형을 잡지 않았다
    pMesh->resolveRenderAssets();
    SW_EXPECT_TRUE( pMesh->getMesh() == nullptr ); // 다시 풀어도 같다

    // 두 구간짜리 메시를 실행 중에 걸면 그 메시가 이기고, 다시 풀어도 기본 도형으로 바뀌지 않는다.
    vector<MeshVertex> listVertex( 6 );
    vector<uint32>     listIndex{ 0, 1, 2, 3, 4, 5 };
    MeshSection        slot0;
    slot0._name                 = hashed_string( "slot0" );
    slot0._firstIndex           = 0;
    slot0._indexCount           = 3;
    MeshSection slot1           = slot0;
    slot1._name                 = hashed_string( "slot1" );
    slot1._firstIndex           = 3;
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setGeometry( std::move( listVertex ), std::move( listIndex ) ) );
    SW_REQUIRE_TRUE( mesh->setSections( { slot0, slot1 } ) );
    pMesh->setMesh( mesh );
    pMesh->resolveRenderAssets();
    SW_EXPECT_TRUE( pMesh->getMesh() == mesh );
    SW_EXPECT_TRUE( mesh->findSectionIndex( pMesh->getSectionName() ).has_value() );
}

SW_TEST_FILE_END()
