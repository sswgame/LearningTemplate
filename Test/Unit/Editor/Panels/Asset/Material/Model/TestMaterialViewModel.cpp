// MaterialViewModelTest — 문서 편집 알림은 모델 연산이 이름과 함께 낸다(감사 E-16): 연산 한 번 → 알림 한 번, 이름은 모델이 정한다. 미리보기 도형 바꾸기.
#include "pch.h"

#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/Asset/Material/Model/MaterialViewModel.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include "Unit/Editor/Common/Workspace/EditorTestWorkspace.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMaterialViewModel )

using namespace sw;
using namespace sw::editor;

/** @brief [MaterialViewModelTest] 이름 확정 한 번은 알림 한 번("Edit Material Name")이고, 없는 프로퍼티 쓰기는 알리지 않는다 */
SW_TEST_CASE( MaterialViewModelTest, CommitNameNotifiesOnceWithItsName )
{
    uint32                     count{ 0 };
    string                     lastLabel;
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count, &lastLabel]( string_view label )
    {
        ++count;
        lastLabel = string{ label };
    } ) };
    MaterialViewModel          model;
    model.setDocumentEditRecorder( recorder );
    model.editNameBuffer() = "Probe";
    model.commitName();
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( lastLabel == "Edit Material Name" );

    MaterialProperty missing{};
    missing._name = "NoSuchProperty";
    SW_EXPECT_FALSE( model.setProperty( missing ) );
    SW_EXPECT_EQUAL( count, 1u );
}

/** @brief [MaterialViewModelTest] 값 글은 float32 를 깎지 않는다(유효 6 자리 `%g` 면 0.12345679 가 0.123457 이 된다) */
SW_TEST_CASE( MaterialViewModelTest, WriteFloatsKeepsFloat32Precision )
{
    const float32 arrValue[4] = { 0.12345679f, 1.0f, -2.5f, 123456.79f };
    string        written;
    MaterialViewModel::writeFloats( written, arrValue, 1 );
    SW_EXPECT_TRUE( written == "0.12345679" );
    MaterialViewModel::writeFloats( written, arrValue, 4 );
    SW_EXPECT_TRUE( written == "0.12345679,1,-2.5,123456.79" );
}

/** @brief [MaterialViewModelTest] 미리보기 도형을 바꾸면 놓인 대상이 바로 바뀌고, 씬이 없을 때 고른 도형은 다음에 여는 씬이 쓴다 */
SW_TEST_CASE( MaterialViewModelTest, PreviewModelAppliesNowAndToTheNextScene )
{
    SceneSubsystem* pSceneManager = editor::findSubsystem<SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    const auto findMeshID = []( const Scene& scene ) -> string
    {
        for ( const MeshComponent* pMesh : scene.getObjectManager()->getPrimitiveRegistry().getAll() )
        {
            if ( pMesh != nullptr )
                return string{ pMesh->getMeshID() };
        }
        return {};
    };
    MaterialViewModel model;
    Scene* const      pFirst = pSceneManager->createPreviewScene( "MaterialModelFirst" );
    SW_REQUIRE_NOT_NULL( pFirst );
    model.populateScene( *pFirst );
    SW_EXPECT_EQUAL( string( "Sphere" ), findMeshID( *pFirst ) );
    model.setPreviewModel( pFirst, "Cube" );
    SW_EXPECT_EQUAL( string( "Cube" ), findMeshID( *pFirst ) );
    SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pFirst ) );

    model.setPreviewModel( nullptr, "Plane" );
    Scene* const pSecond = pSceneManager->createPreviewScene( "MaterialModelSecond" );
    SW_REQUIRE_NOT_NULL( pSecond );
    model.populateScene( *pSecond );
    SW_EXPECT_EQUAL( string( "Plane" ), findMeshID( *pSecond ) );
    SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pSecond ) );
}

SW_TEST_FILE_END()
