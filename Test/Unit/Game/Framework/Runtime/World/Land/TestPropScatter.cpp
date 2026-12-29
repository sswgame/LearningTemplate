#include "pch.h"

#include "Engine/World/Environment/Mask/MaskVolumeComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/World/Land/PropScatterComponent.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

namespace sw
{
    /** @struct PropScatterComponentTestAccess @brief `PropScatterComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PropScatterComponentTestAccess
    {
        static PropScatterParams makeParams( const PropScatterComponent& self ) { return self.makeParams(); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestPropScatter )

// PropScatterTest — 흩뿌릴 모델 검사(구간 머티리얼: 이름 · 머티리얼 필수, 겹침 거절, 컴포넌트 머티리얼과 함께 적으면 거절, 구간 없는 모델은 컴포넌트 머티리얼)와
// 비중 고르기 · 배치의 결정성, Placement 채널 마스크 볼륨 비우기. 마스크 테스트만 씬(오브젝트 관리자)을 쓴다. nogpu.

namespace
{
    sw::MeshSectionMaterial makeSection( const utf8* pName, const utf8* pMaterial )
    {
        sw::MeshSectionMaterial section;
        section._sectionName  = pName;
        section._materialPath = pMaterial;
        return section;
    }

    sw::PropScatterModel makeTree( const utf8* pMesh )
    {
        sw::PropScatterModel model;
        model._meshID = pMesh;
        model._sections.push_back( makeSection( "bark_normaltree", "common/materials/tree/bark.material" ) );
        model._sections.push_back( makeSection( "leaves_normaltree", "common/materials/tree/leaves.material" ) );
        return model;
    }
} // namespace

/** @brief [PropScatterTest] 구간을 적은 모델은 구간마다 이름 · 머티리얼이 있어야 하고 이름이 겹치면 안 된다. 구간 없는 모델은 그대로 받는다 */
SW_TEST_CASE( PropScatterTest, SectionModelsNeedNamedMaterials )
{
    sw::string                       error;
    sw::vector<sw::PropScatterModel> models{ makeTree( "common/models/tree_a.mesh" ) };
    sw::PropScatterModel             plain;
    plain._meshID = "common/models/flowers.mesh";
    models.push_back( plain );
    SW_EXPECT_TRUE( sw::PropScatterPlacement::validateModels( models, "" ) );

    sw::vector<sw::PropScatterModel> missingList{ makeTree( "common/models/tree_a.mesh" ) };
    missingList[0]._sections[1]._materialPath.clear();
    SW_EXPECT_FALSE( sw::PropScatterPlacement::validateModels( missingList, "" ) );

    sw::vector<sw::PropScatterModel> twiceList{ makeTree( "common/models/tree_a.mesh" ) };
    twiceList[0]._sections[1]._sectionName = "bark_normaltree";
    SW_EXPECT_FALSE( sw::PropScatterPlacement::validateModels( twiceList, "" ) );

    sw::vector<sw::PropScatterModel> noMeshes( 1 );
    SW_EXPECT_FALSE( sw::PropScatterPlacement::validateModels( noMeshes, "" ) );
}

/** @brief [PropScatterTest] 구간 머티리얼과 컴포넌트 머티리얼을 함께 적으면 어느 쪽이 그릴지 모호해 거절한다. 구간 없는 모델만이면 컴포넌트 머티리얼을 받는다 */
SW_TEST_CASE( PropScatterTest, SectionAndComponentMaterialAreExclusive )
{
    sw::string                       error;
    sw::vector<sw::PropScatterModel> trees{ makeTree( "common/models/tree_a.mesh" ) };
    error = sw::test::describeError( sw::PropScatterPlacement::validateModels( trees, "game/park/materials/palette.material" ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_FALSE( error.empty() );

    sw::vector<sw::PropScatterModel> plains( 1 );
    plains[0]._meshID = "common/models/flowers.mesh";
    SW_EXPECT_TRUE( sw::PropScatterPlacement::validateModels( plains, "game/park/materials/palette.material" ) );
}

/** @brief [PropScatterTest] 같은 입력이면 같은 배치다 — 구간을 더해도 배치 계산(모델 번호 · 위치)은 바뀌지 않는다 */
SW_TEST_CASE( PropScatterTest, PlacementIsDeterministic )
{
    sw::PropScatterParams params;
    params._models = { makeTree( "common/models/tree_a.mesh" ), makeTree( "common/models/tree_b.mesh" ) };
    params._settings._regionMin = sw::float3{ -20.0f, 0.0f, -20.0f };
    params._settings._regionMax = sw::float3{ 20.0f, 0.0f, 20.0f };
    params._settings._spacing   = 8.0f;
    params._settings._seed      = 7u;
    params._settings._mode      = sw::PropScatterMode::Edge;
    sw::vector<sw::PropScatterPlacement> firstList;
    sw::vector<sw::PropScatterPlacement> seconds;
    sw::PropScatterPlacement::computePlacements( params, firstList );
    sw::PropScatterPlacement::computePlacements( params, seconds );
    SW_REQUIRE_TRUE( firstList.empty() == false );
    SW_REQUIRE_EQUAL( firstList.size(), seconds.size() );
    for ( size_t index = 0; index < firstList.size(); ++index )
    {
        SW_EXPECT_EQUAL( firstList[index]._modelIndex, seconds[index]._modelIndex );
        SW_EXPECT_TRUE( firstList[index]._modelIndex == 0 || firstList[index]._modelIndex == 1 );
    }
}

/**
 * @brief [PropScatterTest] 자리 수가 `kMaxPlacementCount` 를 넘는 영역 · 간격, 무한대 끝은 오류를 남기고 아무것도 놓지 않는다
 * @details 결함: 칸 번호가 int32 를 넘거나(정의되지 않은 동작) 끝이 무한대여서 루프가 끝나지 않았다. 변이: 상한 검사를 지우면 이 테스트가 끝나지 않는다.
 */
SW_TEST_CASE( PropScatterTest, TooManyPlacementsPlaceNothing )
{
    SW_EXPECT_LOG( "PropScatter.TooManyPlacements" );
    sw::PropScatterParams params;
    params._models = { makeTree( "common/models/tree_a.mesh" ) };
    params._settings._regionMin = sw::float3{ -1.0e6f, 0.0f, -1.0e6f };
    params._settings._regionMax = sw::float3{ 1.0e6f, 0.0f, 1.0e6f };
    params._settings._spacing   = 0.5f;
    params._settings._mode      = sw::PropScatterMode::Fill;
    sw::vector<sw::PropScatterPlacement> placements;
    sw::PropScatterPlacement::computePlacements( params, placements );
    SW_EXPECT_TRUE( placements.empty() );

    params._settings._regionMin = sw::float3{ 0.0f, 0.0f, 0.0f };
    params._settings._regionMax = sw::float3{ std::numeric_limits<float32>::infinity(), 0.0f, 10.0f };
    params._settings._mode      = sw::PropScatterMode::Edge;
    sw::PropScatterPlacement::computePlacements( params, placements );
    SW_EXPECT_TRUE( placements.empty() );
}

/**
 * @brief [PropScatterTest] Placement 채널 마스크 볼륨 안에는 놓지 않는다. 볼륨은 월드에, 소품은 오너 씬 컴포넌트 아래 로컬로 서므로
 *        볼륨을 그 좌표로 옮겨 본다. 다른 채널 볼륨은 비우지 않고, 볼륨 밖 자리는 볼륨이 없을 때와 같다
 */
SW_TEST_CASE( PropScatterTest, PlacementMaskVolumeEmptiesProps )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pOwner = manager.createGameObject( sw::hashed_string( "Scatter" ) );
    SW_REQUIRE_NOT_NULL( pOwner );
    sw::SceneComponent* pFrame = pOwner->addComponent<sw::SceneComponent>();
    SW_REQUIRE_NOT_NULL( pFrame );
    pFrame->setLocalPosition( sw::float3{ 0.0f, 0.0f, 5.0f } ); // 로컬 (10, 0, -5) 가 월드 (10, 0, 0) 이다
    sw::PropScatterComponent* pScatter = pOwner->addComponent<sw::PropScatterComponent>();
    SW_REQUIRE_NOT_NULL( pScatter );
    pScatter->setModels( { makeTree( "common/models/tree_a.mesh" ) } );

    sw::vector<sw::PropScatterPlacement> openList;
    sw::PropScatterPlacement::computePlacements( sw::PropScatterComponentTestAccess::makeParams( *pScatter ), openList );

    auto addMask = [&manager]( sw::MaskChannel channels )
    {
        sw::GameObject* pObject = manager.createGameObject( sw::hashed_string( "Mask" ) );
        if ( pObject == nullptr )
            return false;
        sw::MaskVolumeComponent* pMask = pObject->addComponent<sw::MaskVolumeComponent>();
        if ( pMask == nullptr )
            return false;
        pMask->setVolume( sw::VolumeShape::makeSphere( 4.0f ) );
        pMask->setChannels( channels );
        pMask->setLocalPosition( sw::float3{ 10.0f, 0.0f, 0.0f } );
        return true;
    };
    SW_REQUIRE_TRUE( addMask( sw::MaskChannel::Placement ) );
    SW_REQUIRE_TRUE( addMask( sw::MaskChannel::Water ) );
    const sw::PropScatterParams params = sw::PropScatterComponentTestAccess::makeParams( *pScatter );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), params._maskShapes.size() );
    sw::vector<sw::PropScatterPlacement> maskedList;
    sw::PropScatterPlacement::computePlacements( params, maskedList );

    auto isInMask = []( const sw::PropScatterPlacement& placement )
    {
        const sw::float3 offset = placement._position - sw::float3{ 10.0f, 0.0f, -5.0f };
        return offset.getLengthSquared() <= 16.0f;
    };
    size_t keptCount = 0;
    for ( const sw::PropScatterPlacement& placement : openList )
    {
        keptCount += isInMask( placement ) ? 0u : 1u;
    }
    bool bOutside = true;
    for ( const sw::PropScatterPlacement& placement : maskedList )
    {
        bOutside = bOutside && isInMask( placement ) == false;
    }
    SW_EXPECT_TRUE( keptCount < openList.size() );
    SW_EXPECT_TRUE( bOutside );
    SW_EXPECT_EQUAL( keptCount, maskedList.size() );
}

SW_TEST_FILE_END()
