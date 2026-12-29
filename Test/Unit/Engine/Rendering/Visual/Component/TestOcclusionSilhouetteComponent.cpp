// OcclusionSilhouetteComponentTest — 씬 XML 에 적은 실루엣 칸(색 · 모드 · 켜짐)을 읽어 같은 오브젝트의 메시마다 실루엣 강조를 걸고, 늦게 붙은 메시 · 꺼진 상호작용 강조 뒤에도 실루엣이 남는다. nogpu.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/Color.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/OcclusionSilhouetteComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestOcclusionSilhouetteComponent )

using namespace sw;

namespace
{
    /** @struct OcclusionSilhouetteComponentTestAccess @brief `OcclusionSilhouetteComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct OcclusionSilhouetteComponentTestAccess
    {
        static constexpr const utf8* kApplyToMeshes = "applyToMeshes";

        static void applyToMeshes( OcclusionSilhouetteComponent& self ) { test::ReflectedMethod<void()>::call( self, kApplyToMeshes ); }
    };
} // namespace

/**
 * @brief [OcclusionSilhouetteComponentTest] 적은 모드 · 색으로 오브젝트의 메시 둘 모두에 실루엣을 걸고(색은 sRGB 를 풀고 a 는 불투명도), 끄면 강조를 지운다
 * @details 캐릭터는 메시가 여럿이다 — 한 메시만 받으면 몸 일부만 비친다.
 */
SW_TEST_CASE( OcclusionSilhouetteComponentTest, AppliesTheWrittenModeAndColorToEveryMesh )
{
    const test::ScopedScratchDomain domain;
    const string                    sceneXML = test::SceneXMLTestUtil::makeMinimal( "Silhouette",
                                                                                            "<gameObjects>"
                                                                                            "<node id=\"1\" name=\"Body\"><GameObject _schemaVersion=\"0\" _name=\"Body\" _bActive=\"true\"><_listComponent>"
                                                                                            "<MeshComponent _localID=\"11\" _localPosition=\"0,0,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bVisible=\"true\" />"
                                                                                            "<MeshComponent _localID=\"12\" _localPosition=\"0,1,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bVisible=\"true\" />"
                                                                                            "<OcclusionSilhouetteComponent _localID=\"13\" _color=\"1,0.5,0,0.25\" _mode=\"Outline\" _bEnabled=\"true\" />"
                                                                                            "</_listComponent></GameObject></node>"
                                                                                            "</gameObjects>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "silhouette.scene.xml" ), sceneXML ).has_value() );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "silhouette.scene.xml" ) ) );
    Scene scene{ "Silhouette" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );

    GameObject* const pBody = scene.getObjectManager()->findGameObjectByName( hashed_string( "Body" ) );
    SW_REQUIRE_NOT_NULL( pBody );
    OcclusionSilhouetteComponent* const pSilhouette = pBody->getComponent<OcclusionSilhouetteComponent>();
    SW_REQUIRE_NOT_NULL( pSilhouette );
    SW_EXPECT_TRUE( pSilhouette->getMode() == OcclusionSilhouetteMode::Outline );

    OcclusionSilhouetteComponentTestAccess::applyToMeshes( *pSilhouette );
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

/**
 * @brief [OcclusionSilhouetteComponentTest] 플레이 뒤에 붙은 메시도 자기 시작에서 실루엣을 받고, 상호작용 강조를 껐다 켜면 누가 다시 걸지 않아도 실루엣이 돌아온다
 * @details 외형 조립 · 장비는 플레이 중에 메시를 붙인다. 변이: `MeshComponent::onBeginPlay` 의 실루엣 받기를 빼면 둘째 단언이, 실루엣 칸을 강조 칸과 합치면 마지막 단언이 진다.
 */
SW_TEST_CASE( OcclusionSilhouetteComponentTest, LateMeshAndReleasedHighlightKeepTheSilhouette )
{
    GameObjectManager manager;
    GameObject* const pBody = manager.createGameObject( hashed_string( "Body" ) );
    SW_REQUIRE_NOT_NULL( pBody );
    SW_REQUIRE_NOT_NULL( pBody->addComponent<MeshComponent>() );
    OcclusionSilhouetteComponent* const pSilhouette = pBody->addComponent<OcclusionSilhouetteComponent>();
    SW_REQUIRE_NOT_NULL( pSilhouette );
    manager.mergePendingAdds();
    manager.beginPlay();
    const InstanceHighlight silhouette = pSilhouette->makeHighlight();
    SW_REQUIRE_TRUE( silhouette._style == InstanceHighlightStyle::OccludedFill );

    MeshComponent* const pLate = pBody->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pLate );
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 플레이 중에 붙은 컴포넌트는 다음 틱 단계에서 시작한다
    SW_EXPECT_TRUE( pLate->getHighlight() == silhouette );

    pLate->setHighlight( InstanceHighlightStyle::Outline, float3{ 1.0f, 1.0f, 0.0f } );
    SW_EXPECT_TRUE( pLate->getHighlight()._style == InstanceHighlightStyle::Outline ); // 켜진 동안은 상호작용 강조가 이긴다
    pLate->setHighlight( InstanceHighlightStyle::None, float3{} );
    SW_EXPECT_TRUE( pLate->getHighlight() == silhouette );
}

SW_TEST_FILE_END()
