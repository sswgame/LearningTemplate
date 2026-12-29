#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/HierarchyRowTree.h"
#include "Editor/Panels/Level/Scene/Model/HierarchyViewModel.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/World/Object/GameObject/SceneTestObject.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestHierarchyRowTree )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct HierarchyViewModelTestAccess @brief `HierarchyViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HierarchyViewModelTestAccess
    {
        static constexpr const utf8* kIsBareGameCamera = "isBareGameCamera";

        static bool isBareGameCamera( const GameObject& root, const CameraComponent* pGameCamera ) { return test::ReflectedMethod<bool( const GameObject&, const CameraComponent* )>::callStatic<HierarchyViewModel>( kIsBareGameCamera, root, pGameCamera ); }
    };

    /** @struct HierarchyRowTreeTestAccess @brief `HierarchyRowTree` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HierarchyRowTreeTestAccess
    {
        static constexpr const utf8* kComputeRowOffset = "computeRowOffset";

        static float32 computeRowOffset( const HierarchyRowTree& self, uint32 row, const HierarchyRowMetrics& stride ) { return test::ReflectedMethod<float32( uint32, const HierarchyRowMetrics& )>::call( self, kComputeRowOffset, row, stride ); }
    };
} // namespace

// HierarchyRowTreeTest — 계층 창의 행 트리. 펼침을 ImGui 저장소가 아니라 모델이 들고, 접힌 행의 자식은 행 목록에 없으며, 행 높이 위치와 행 번호가 서로 맞는지 씬 밖의 지역 매니저로 본다.

/**
 * @brief [HierarchyRowTreeTest] 접힌 루트의 자식은 행에 없고, 펼치면 부모 바로 뒤에 들어온다 — 펼침은 루트 · 필터를 다시 짓지 않고 행만 다시 편다
 */
SW_TEST_CASE( HierarchyRowTreeTest, ExpansionAddsChildRowsWithoutRebuildingRoots )
{
    using Internal = sw::test::SceneTestObject;
    using Type     = sw::editor::HierarchyRowType;

    sw::GameObjectManager manager;
    sw::GameObject*       pParent = Internal::spawn( manager, "RowParent" );
    sw::GameObject*       pOther  = Internal::spawn( manager, "RowOther" );
    sw::GameObject*       pChild  = Internal::spawn( manager, "RowChild" );
    SW_REQUIRE_NOT_NULL( pParent );
    SW_REQUIRE_NOT_NULL( pOther );
    SW_REQUIRE_NOT_NULL( pChild );
    SW_REQUIRE_TRUE( pChild->attachToParent( pParent ) );

    sw::editor::HierarchyRowTree rows;
    sw::FrameTimeBudget          unlimited; // 예산 없이 늘 바로 짓는다
    rows.refresh( manager, "", 0, unlimited );
    SW_EXPECT_TRUE( rows.getVisibleRootCount() == 2u );
    SW_EXPECT_TRUE( rows.getRebuildCount() == 1u );
    SW_EXPECT_FALSE( rows.findObjectRowIndex( pChild->getObjectID() ).has_value() );
    SW_EXPECT_TRUE( rows.findObjectRowIndex( pOther->getObjectID() ).value_or( 99u ) == 1u );

    rows.setExpanded( Type::Object, pParent->getObjectID(), true );
    rows.refresh( manager, "", 0, unlimited );
    SW_EXPECT_TRUE( rows.getRebuildCount() == 1u );
    SW_EXPECT_TRUE( rows.findObjectRowIndex( pChild->getObjectID() ).value_or( 99u ) == 1u );
    SW_EXPECT_TRUE( rows.findObjectRowIndex( pOther->getObjectID() ).value_or( 99u ) == 2u );
    const sw::optional<uint32> childRow = rows.findRowOfObject( pChild->getObjectID() );
    SW_REQUIRE_TRUE( childRow.has_value() );
    SW_EXPECT_TRUE( rows.getRows()[*childRow]._depth == 1u );
    SW_EXPECT_TRUE( rows.getRows()[*childRow]._parentRow == 0u );

    rows.setExpanded( Type::Object, pParent->getObjectID(), false );
    rows.refresh( manager, "", 0, unlimited );
    SW_EXPECT_FALSE( rows.findObjectRowIndex( pChild->getObjectID() ).has_value() );
}

/**
 * @brief [HierarchyRowTreeTest] 행 높이 위치(오브젝트 행 · 컴포넌트 행 높이가 다르다)와 그 위치의 행 번호가 서로 맞는다 — 창이 화면 밖 행을 묶음으로 건너뛰는 근거다
 */
SW_TEST_CASE( HierarchyRowTreeTest, RowOffsetAndRowAtOffsetAgree )
{
    using Internal = sw::test::SceneTestObject;
    using Type     = sw::editor::HierarchyRowType;

    sw::GameObjectManager manager;
    sw::GameObject*       pParent = Internal::spawn( manager, "OffsetParent" );
    sw::GameObject*       pLast   = Internal::spawn( manager, "OffsetLast" );
    SW_REQUIRE_NOT_NULL( pParent );
    SW_REQUIRE_NOT_NULL( pLast );

    sw::editor::HierarchyRowTree rows;
    sw::FrameTimeBudget          unlimited; // 예산 없이 늘 바로 짓는다
    rows.refresh( manager, "", 0, unlimited );                                 // 처음 보는 매니저는 펼침을 비우므로 먼저 매니저를 잡는다
    rows.setExpanded( Type::Object, pParent->getObjectID(), true ); // 컴포넌트 행이 오브젝트 행 사이에 든다
    rows.refresh( manager, "", 0, unlimited );
    const sw::optional<uint32> lastRow = rows.findRowOfObject( pLast->getObjectID() );
    SW_REQUIRE_TRUE( lastRow.has_value() );
    SW_REQUIRE_TRUE( *lastRow >= 2u ); // 부모 · 그 장면 컴포넌트 · 마지막 루트

    const sw::editor::HierarchyRowMetrics stride{ 10.0f, 4.0f };
    const float32                         lastOffset    = HierarchyRowTreeTestAccess::computeRowOffset( rows, *lastRow, stride );
    const uint32                          componentRows = *lastRow - rows.countObjectRowsBefore( *lastRow );
    SW_EXPECT_TRUE( componentRows >= 1u );
    SW_EXPECT_TRUE( lastOffset == static_cast<float32>( rows.countObjectRowsBefore( *lastRow ) ) * 10.0f + static_cast<float32>( componentRows ) * 4.0f );
    SW_EXPECT_TRUE( rows.findRowAtOffset( lastOffset, stride ) == *lastRow );
    SW_EXPECT_TRUE( rows.findRowAtOffset( lastOffset - 0.5f, stride ) == *lastRow - 1u );
    SW_EXPECT_TRUE( rows.findRowAtOffset( -100.0f, stride ) == 0u );
    SW_EXPECT_TRUE( rows.findRowAtOffset( 1.0e6f, stride ) == *lastRow );
}

/**
 * @brief [HierarchyRowTreeTest] 필터는 걸린 자식의 조상 루트를 남기고, 숨길 루트(에디터 카메라)는 루트 수에서 빠진다
 */
SW_TEST_CASE( HierarchyRowTreeTest, FilterKeepsAncestorsAndHiddenRootIsLeftOut )
{
    using Internal = sw::test::SceneTestObject;

    sw::GameObjectManager manager;
    sw::GameObject*       pParent = Internal::spawn( manager, "FilterParent" );
    sw::GameObject*       pOther  = Internal::spawn( manager, "FilterOther" );
    sw::GameObject*       pChild  = Internal::spawn( manager, "FilterNeedle" );
    SW_REQUIRE_NOT_NULL( pParent );
    SW_REQUIRE_NOT_NULL( pOther );
    SW_REQUIRE_NOT_NULL( pChild );
    SW_REQUIRE_TRUE( pChild->attachToParent( pParent ) );

    sw::editor::HierarchyRowTree rows;
    sw::FrameTimeBudget          unlimited; // 예산 없이 늘 바로 짓는다
    rows.refresh( manager, "Needle", 0, unlimited );
    SW_EXPECT_TRUE( rows.isFilterActive() );
    SW_EXPECT_TRUE( rows.getVisibleRootCount() == 1u );
    SW_EXPECT_TRUE( rows.findObjectRowIndex( pParent->getObjectID() ).has_value() );
    SW_EXPECT_FALSE( rows.findObjectRowIndex( pOther->getObjectID() ).has_value() );

    rows.refresh( manager, "", pOther->getObjectID(), unlimited );
    SW_EXPECT_FALSE( rows.isFilterActive() );
    SW_EXPECT_TRUE( rows.getVisibleRootCount() == 1u );
    SW_EXPECT_FALSE( rows.findObjectRowIndex( pOther->getObjectID() ).has_value() );
}

/**
 * @brief [HierarchyRowTreeTest] 구조만 바뀐 다시 짓기는 예산이 찬 동안 미뤄 앞 행이 남고, 예산이 다시 차면 밀린 변화를 한 번에 따라잡는다. 펼침 · 필터가 바뀌면 찬 예산이어도 바로 짓는다
 */
SW_TEST_CASE( HierarchyRowTreeTest, StructureOnlyRebuildWaitsForBudgetAndThenCatchesUp )
{
    using Internal = sw::test::SceneTestObject;
    using Type     = sw::editor::HierarchyRowType;
    const sw::test::ScopedDeterministicRunPolicy wallClock{ false };

    sw::GameObjectManager manager;
    sw::GameObject*       pFirst = Internal::spawn( manager, "BudgetFirst" );
    SW_REQUIRE_NOT_NULL( pFirst );
    const uint64 firstID = pFirst->getObjectID();

    sw::editor::HierarchyRowTree rows;
    sw::FrameTimeBudget          spent = sw::FrameTimeBudget::fromDuration( sw::Duration::fromNanoseconds( 1 ) );
    rows.refresh( manager, "", 0, spent ); // 처음 보는 매니저는 예산과 무관하게 짓고, 그 시간이 예산을 채운다
    SW_EXPECT_TRUE( rows.getRebuildCount() == 1u );
    SW_REQUIRE_TRUE( spent.isExhausted() );

    // 미룬 동안: 새 오브젝트는 행에 없고, 지운 오브젝트의 행은 id 로 남는다(읽는 쪽이 id 로 찾아 건너뛴다)
    sw::GameObject* pLate = Internal::spawn( manager, "BudgetLate" );
    SW_REQUIRE_NOT_NULL( pLate );
    const uint64 lateID = pLate->getObjectID();
    manager.destroyGameObject( pFirst->getHandle() );
    rows.refresh( manager, "", 0, spent );
    SW_EXPECT_TRUE( rows.getRebuildCount() == 1u );
    SW_EXPECT_FALSE( rows.findRowOfObject( lateID ).has_value() );
    SW_EXPECT_TRUE( rows.findRowOfObject( firstID ).has_value() );

    // 다음 창 — 예산이 다시 찼다
    sw::FrameTimeBudget refilled = sw::FrameTimeBudget::fromDuration( sw::Duration::fromNanoseconds( 1 ) );
    rows.refresh( manager, "", 0, refilled );
    SW_EXPECT_TRUE( rows.getRebuildCount() == 2u );
    SW_EXPECT_TRUE( rows.findRowOfObject( lateID ).has_value() );
    SW_EXPECT_FALSE( rows.findRowOfObject( firstID ).has_value() );

    // 찬 예산이어도 펼침 · 필터가 바뀌면 바로 짓는다(낡은 루트 주소로 행을 펴지 않는다)
    sw::GameObject* pChild = Internal::spawn( manager, "BudgetChild" );
    SW_REQUIRE_NOT_NULL( pChild );
    SW_REQUIRE_TRUE( pChild->attachToParent( pLate ) );
    SW_REQUIRE_TRUE( refilled.isExhausted() );
    rows.refresh( manager, "", 0, refilled );
    SW_EXPECT_TRUE( rows.getRebuildCount() == 2u );
    rows.setExpanded( Type::Object, lateID, true );
    rows.refresh( manager, "", 0, refilled );
    SW_EXPECT_TRUE( rows.getRebuildCount() == 3u );
    SW_EXPECT_TRUE( rows.findRowOfObject( pChild->getObjectID() ).has_value() );

    sw::GameObject* pFiltered = Internal::spawn( manager, "BudgetNeedle" );
    SW_REQUIRE_NOT_NULL( pFiltered );
    rows.refresh( manager, "Needle", 0, refilled );
    SW_EXPECT_TRUE( rows.getRebuildCount() == 4u );
    SW_EXPECT_TRUE( rows.findRowOfObject( pFiltered->getObjectID() ).has_value() );
}

/**
 * @brief [HierarchyRowTreeTest] 결정적 실행은 예산이 무제한이라 구조가 바뀔 때마다 그 프레임에 다시 짓는다 — 시나리오 단언이 벽시계에 달리지 않는다
 */
SW_TEST_CASE( HierarchyRowTreeTest, DeterministicRunRebuildsOnEveryStructureChange )
{
    using Internal = sw::test::SceneTestObject;
    const sw::test::ScopedDeterministicRunPolicy deterministic{ true };

    sw::GameObjectManager        manager;
    sw::editor::HierarchyRowTree rows;
    sw::FrameTimeBudget          budget = sw::FrameTimeBudget::fromDuration( sw::Duration::fromNanoseconds( 1 ) );
    for ( uint32 spawned = 1; spawned <= 3u; ++spawned )
    {
        sw::GameObject* pObject = Internal::spawn( manager, "DeterministicRow" );
        SW_REQUIRE_NOT_NULL( pObject );
        rows.refresh( manager, "", 0, budget );
        SW_EXPECT_TRUE( rows.getRebuildCount() == spawned );
        SW_EXPECT_TRUE( rows.findRowOfObject( pObject->getObjectID() ).has_value() );
    }
}

/**
 * @brief [HierarchyRowTreeTest] 씬이 세운 기본 게임 카메라뿐인 루트만 빈 씬이다 — 활성 게임 카메라가 아니거나, 자식 · 다른 컴포넌트가 있으면 사람이 놓은 것이다
 */
SW_TEST_CASE( HierarchyRowTreeTest, OnlyABareActiveGameCameraIsAnEmptyScene )
{
    using sw::editor::HierarchyViewModel;
    using Internal = sw::test::SceneTestObject;

    sw::GameObjectManager manager;
    sw::GameObject*       pCameraObject = manager.createGameObject( sw::hashed_string( "GameCamera" ) );
    sw::GameObject*       pOther        = Internal::spawn( manager, "Prop" );
    SW_REQUIRE_NOT_NULL( pCameraObject );
    SW_REQUIRE_NOT_NULL( pOther );
    const sw::CameraComponent* pCamera = pCameraObject->addComponent<sw::CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );

    SW_EXPECT_TRUE( HierarchyViewModelTestAccess::isBareGameCamera( *pCameraObject, pCamera ) );
    SW_EXPECT_FALSE( HierarchyViewModelTestAccess::isBareGameCamera( *pCameraObject, nullptr ) );
    SW_EXPECT_FALSE( HierarchyViewModelTestAccess::isBareGameCamera( *pOther, pCamera ) );

    SW_REQUIRE_TRUE( pOther->attachToParent( pCameraObject ) );
    SW_EXPECT_FALSE( HierarchyViewModelTestAccess::isBareGameCamera( *pCameraObject, pCamera ) );
}

SW_TEST_FILE_END()
