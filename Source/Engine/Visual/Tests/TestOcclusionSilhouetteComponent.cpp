// OcclusionSilhouetteComponentTest — 씬 XML 에 적은 실루엣 칸(색 · 모드 · 켜짐)을 읽어 같은 오브젝트의 메시마다 실루엣 강조를 건다. nogpu.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/Color.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Content/Tests/ScopedScratchDomain.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneDocument.h"
#include "Engine/Scene/Tests/SceneSettingsFixture.h"
#include "Engine/Visual/Component/MeshComponent.h"
#include "Engine/Visual/Component/OcclusionSilhouetteComponent.h"

using namespace sw;

/**
 * @brief [OcclusionSilhouetteComponentTest] 적은 모드 · 색으로 오브젝트의 메시 둘 모두에 실루엣을 걸고(색은 sRGB 를 풀고 a 는 불투명도), 끄면 강조를 지운다
 * @details 캐릭터는 메시가 여럿이다 — 한 메시만 받으면 몸 일부만 비친다.
 */
SW_TEST_CASE( OcclusionSilhouetteComponentTest, AppliesTheWrittenModeAndColorToEveryMesh )
{
    const test::ScopedScratchDomain domain;
    const string                    sceneXML = test::makeMinimalSceneXML( "Silhouette",
                                                                          "<entities>"
                                                                                             "<entity id=\"1\" name=\"Body\"><GameObject _schemaVersion=\"0\" _name=\"Body\" _bActive=\"true\"><_listComponent>"
                                                                                             "<MeshComponent _localID=\"11\" _localPosition=\"0,0,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bVisible=\"true\" />"
                                                                                             "<MeshComponent _localID=\"12\" _localPosition=\"0,1,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bVisible=\"true\" />"
                                                                                             "<OcclusionSilhouetteComponent _localID=\"13\" _color=\"1,0.5,0,0.25\" _mode=\"Outline\" _bEnabled=\"true\" />"
                                                                                             "</_listComponent></GameObject></entity>"
                                                                                             "</entities>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "silhouette.scene.xml" ), sceneXML ).has_value() );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromDiskFile( domain.makeDiskPath( "silhouette.scene.xml" ) ) );
    Scene scene{ "Silhouette" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );

    GameObject* const pBody = scene.getObjectManager()->findGameObjectByName( hashed_string( "Body" ) );
    SW_REQUIRE_NOT_NULL( pBody );
    OcclusionSilhouetteComponent* const pSilhouette = pBody->getComponent<OcclusionSilhouetteComponent>();
    SW_REQUIRE_NOT_NULL( pSilhouette );
    SW_EXPECT_TRUE( pSilhouette->getMode() == OcclusionSilhouetteMode::Outline );

    pSilhouette->applyToMeshes();
    uint32 meshCount = 0;
    pBody->forEachComponentOfType<MeshComponent>( [&meshCount]( MeshComponent* pMesh )
    {
        const InstanceHighlight& highlight = pMesh->getHighlight();
        SW_EXPECT_TRUE( highlight._style == InstanceHighlightStyle::OccludedOutline );
        SW_EXPECT_NEAR( Color::decodeSRGB( 0.5f ), highlight._color._y, 1e-6f );
        SW_EXPECT_NEAR( 0.25f, highlight._opacity, 0.0f );
        ++meshCount;
    } );
    SW_EXPECT_EQUAL( 2u, meshCount );

    pSilhouette->setMode( OcclusionSilhouetteMode::Fill );
    pBody->forEachComponentOfType<MeshComponent>( []( MeshComponent* pMesh )
    { SW_EXPECT_TRUE( pMesh->getHighlight()._style == InstanceHighlightStyle::OccludedFill ); } );
    pSilhouette->setEnabled( false );
    pBody->forEachComponentOfType<MeshComponent>( []( MeshComponent* pMesh )
    { SW_EXPECT_TRUE( pMesh->getHighlight() == InstanceHighlight{} ); } );
}
