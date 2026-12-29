// MeshPreviewViewModelTest — 미리보기 씬의 메시 오브젝트 세우기 · 찾기, 메시를 읽기 전의 LOD 표와 상태 줄, 그룸 문서의 가닥 수 · 굵기(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"

#include "Editor/Panels/Asset/Mesh/Model/MeshPreviewViewModel.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/StrandHairComponent.h"
#include "Engine/Rendering/Visual/StrandGroomAsset.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Scene/Scene.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMeshPreviewViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct MeshPreviewViewModelTestAccess @brief `MeshPreviewViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshPreviewViewModelTestAccess
    {
        static constexpr const utf8* kFindSubject = "findSubject";

        static MeshComponent* findSubject( const MeshPreviewViewModel& self, Scene* pScene ) { return test::ReflectedMethod<MeshComponent*( Scene* )>::call( self, kFindSubject, pScene ); }
    };

    /** @brief 세 점짜리 가닥 넷을 도메인의 @p pFileName 에 `.groom` 으로 쓰고 그 에셋 id 를 돌려줍니다. 가닥은 x 로 0 ~ 3 m, y 로 0 ~ 2 m 에 놓인다. */
    string writeTestGroom( const test::ScopedScratchDomain& domain, const utf8* pFileName )
    {
        StrandGroomAsset groom;
        groom._pointCount = 3;
        for ( uint32 strandIndex = 0; strandIndex < 4; ++strandIndex )
        {
            for ( uint32 pointIndex = 0; pointIndex < 3; ++pointIndex )
            {
                groom._listPoint.push_back( float3{ static_cast<float32>( strandIndex ), static_cast<float32>( pointIndex ), 0.0f } );
            }
        }
        vector<uint8> bytes;
        groom.makeBytes( bytes );
        SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), bytes ).has_value() );
        return test::ScopedScratchDomain::makeID( pFileName ).str();
    }
} // namespace

/** @brief [MeshPreviewViewModelTest] 씬이 없으면 대상이 없고 카메라를 맞추지 않으며 표는 지난 값을 비운다 */
SW_TEST_CASE( MeshPreviewViewModelTest, NoSceneHasNoSubject )
{
    MeshPreviewViewModel model;
    float3               center{};
    float32              radius = 0.0f;
    SW_EXPECT_NULL( MeshPreviewViewModelTestAccess::findSubject( model, nullptr ) );
    SW_EXPECT_FALSE( model.syncSubject( nullptr, "common/models/a.mesh", center, radius ) );
    model.applyLODChoice( nullptr ); // 씬이 없으면 아무것도 하지 않는다
    MeshPreviewViewModel::LODState state;
    state._vertexCount = 99;
    model.gatherLOD( nullptr, state );
    SW_EXPECT_TRUE( state._bHasSubject == SW_FALSE );
    SW_EXPECT_EQUAL( 0u, state._vertexCount );
    const int32 autoChoice = MeshPreviewViewModel::kAutoLOD;
    SW_EXPECT_EQUAL( autoChoice, model.editLODChoice() );
}

/** @brief [MeshPreviewViewModelTest] 세운 대상은 찾히고, 메시가 아직 없으면 표는 대상만 있다고 한다 — 경로가 빈 문서는 읽지 못했다고 적는다 */
SW_TEST_CASE( MeshPreviewViewModelTest, PopulatedSubjectWithoutAMesh )
{
    Scene                scene( "MeshPreviewTest" );
    MeshPreviewViewModel model;
    model.populateScene( scene );
    SW_REQUIRE_NOT_NULL( MeshPreviewViewModelTestAccess::findSubject( model, &scene ) );
    MeshPreviewViewModel::LODState state;
    model.gatherLOD( &scene, state );
    SW_EXPECT_TRUE( state._bHasSubject == SW_TRUE );
    SW_EXPECT_TRUE( state._bMeshRead == SW_FALSE );
    SW_EXPECT_TRUE( state._listLOD.empty() );

    SW_EXPECT_TRUE( model.loadDocument( "" ) == ReadResult::Read );
    const string loaded{ SW_LOCKEY( "EdStatus", "Loaded" ) }; // 상태 줄은 현지화 글이다 — 테스트가 고른 문화권과 무관하게 같은 키로 견준다
    SW_EXPECT_EQUAL( loaded, model.getStatus() );
    float3  center{};
    float32 radius = 0.0f;
    SW_EXPECT_FALSE( model.syncSubject( &scene, "", center, radius ) );
    SW_EXPECT_FALSE( model.getStatus() == loaded );
}

/** @brief [MeshPreviewViewModelTest] 다른 문서를 열면 고른 LOD 가 Auto 로 돌아간다 — 앞 메시에서 고른 단계가 새 메시에 남아 없는 단계를 고정했다 */
SW_TEST_CASE( MeshPreviewViewModelTest, OpeningADocumentResetsTheLODChoice )
{
    MeshPreviewViewModel model;
    model.editLODChoice() = 2;
    SW_EXPECT_TRUE( model.loadDocument( "common/models/b.mesh" ) == ReadResult::Read );
    const int32 autoChoice = MeshPreviewViewModel::kAutoLOD;
    SW_EXPECT_EQUAL( autoChoice, model.editLODChoice() );
}

/** @brief [MeshPreviewViewModelTest] 창이 문서로 받는 그룸 경로는 `.groom` 뿐이다 — 메시 · 모델 원본은 그룸이 아니다 */
SW_TEST_CASE( MeshPreviewViewModelTest, OnlyGroomPathsAreGroomDocuments )
{
    SW_EXPECT_TRUE( MeshPreviewViewModel::isGroomPath( "dev/game/grooms/side_part_bob.groom" ) );
    SW_EXPECT_FALSE( MeshPreviewViewModel::isGroomPath( "common/models/fracture/crate_medium.mesh" ) );
    SW_EXPECT_FALSE( MeshPreviewViewModel::isGroomPath( "" ) );
}

/**
 * @brief [MeshPreviewViewModelTest] 그룸 문서를 걸면 대상에 가닥 컴포넌트가 붙고 메시는 감춰지며, 가닥 수 · 점 수와 모든 점을 담는 경계 구가 나온다. 굵기는 미리보기 컴포넌트에만 걸린다
 */
SW_TEST_CASE( MeshPreviewViewModelTest, GroomDocumentShowsStrandsAndFramesThem )
{
    const test::ScopedScratchDomain domain;
    const string                    groomID = writeTestGroom( domain, "preview.groom" );

    Scene                scene( "MeshPreviewGroomTest" );
    MeshPreviewViewModel model;
    model.populateScene( scene );
    SW_EXPECT_TRUE( model.loadDocument( groomID ) == ReadResult::Read );
    float3  center{};
    float32 radius = 0.0f;
    SW_REQUIRE_TRUE( model.syncSubject( &scene, groomID, center, radius ) );
    SW_EXPECT_NEAR( 1.5f, center._x, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, center._y, 1e-5f );
    SW_EXPECT_TRUE( radius > 1.8f );                                         // 반 대각선(1.80 m)에 여유를 곱한 값이다
    SW_EXPECT_FALSE( model.syncSubject( &scene, groomID, center, radius ) ); // 카메라는 한 번만 맞춘다

    MeshComponent* const pMesh = MeshPreviewViewModelTestAccess::findSubject( model, &scene );
    SW_REQUIRE_NOT_NULL( pMesh );
    SW_EXPECT_FALSE( pMesh->isVisible() );
    SW_EXPECT_NOT_NULL( pMesh->getOwner().getComponent<StrandHairComponent>() );

    MeshPreviewViewModel::GroomState state;
    model.gatherGroom( &scene, state );
    SW_EXPECT_TRUE( state._bGroom == SW_TRUE );
    SW_REQUIRE_TRUE( state._bRead == SW_TRUE );
    SW_EXPECT_EQUAL( 4u, state._strandCount );
    SW_EXPECT_EQUAL( 3u, state._pointCount );

    model.setGroomWidth( &scene, 0.002f );
    model.gatherGroom( &scene, state );
    SW_EXPECT_NEAR( 0.002f, state._width, 1e-7f );
    model.setGroomWidth( &scene, 0.0f ); // 0 굵기는 칸의 하한으로 올린다
    model.gatherGroom( &scene, state );
    SW_EXPECT_TRUE( state._width > 0.0f );
}

/** @brief [MeshPreviewViewModelTest] 읽지 못한 그룸은 상태 줄에 남기고 가닥 값이 없다고 답한다 — 앞 그룸의 가닥 수를 보이지 않는다 */
SW_TEST_CASE( MeshPreviewViewModelTest, MissingGroomReportsNoStrands )
{
    const test::ScopedScratchDomain domain;
    const string                    missingID = test::ScopedScratchDomain::makeID( "missing.groom" ).str();

    Scene                scene( "MeshPreviewMissingGroomTest" );
    MeshPreviewViewModel model;
    model.populateScene( scene );
    float3  center{};
    float32 radius = 0.0f;
    SW_EXPECT_LOG( "AssetIO.BinaryAssetUnreadable" );
    SW_EXPECT_FALSE( model.syncSubject( &scene, missingID, center, radius ) );
    const string loaded{ SW_LOCKEY( "EdStatus", "Loaded" ) };
    SW_EXPECT_FALSE( model.getStatus() == loaded );
    MeshPreviewViewModel::GroomState state;
    model.gatherGroom( &scene, state );
    SW_EXPECT_TRUE( state._bGroom == SW_TRUE );
    SW_EXPECT_TRUE( state._bRead == SW_FALSE );
}

SW_TEST_FILE_END()
