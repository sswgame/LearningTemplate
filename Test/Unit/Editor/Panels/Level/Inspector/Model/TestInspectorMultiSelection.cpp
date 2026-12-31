#include "pch.h"

#define SW_TEST_INTERNAL // `ScopedDeterministicRunPolicy` 가 엔진 서비스를 직접 쓴다

#include "Editor/Base/Commands/Scene/EditorMultiEditGroup.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Level/Inspector/Model/InspectorViewModel.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Significance/Component/SignificanceSourceComponent.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"

SW_TEST_FILE_BEGIN( TestInspectorMultiSelection )
using namespace sw;
using namespace sw::editor;

// InspectorMultiSelectionTest — 여러 오브젝트를 고른 인스펙터의 활성 칸 · 태그 · 공통 아닌 컴포넌트 수 · 혼합 판정. 씬 밖의 지역 매니저로 본다.

namespace
{
    struct InspectorMultiSelectionTestInternal
    {
        static sw::GameObject* spawn( sw::GameObjectManager& manager, const utf8* pName, bool bActive )
        {
            sw::GameObject* pObject = manager.createGameObject( sw::hashed_string( pName ) );
            if ( pObject != nullptr )
                pObject->setActive( bActive );
            return pObject;
        }

        /** @brief 처음 본 목록의 활성 칸입니다. */
        static sw::editor::InspectorMultiSelection::ActiveState readFreshActiveState( const sw::vector<sw::GameObject*>& listObject )
        {
            sw::editor::InspectorMixedScan scan;
            return scan.updateActiveState( listObject );
        }
    };

    /** @brief 카메라 우선순위로 채운 @p count 칸짜리 목록입니다. 1 번 칸과 마지막 칸만 제 카메라이고 나머지는 0 번과 같은 카메라라, 두 칸만 다르게 만들 수 있다. */
    struct InspectorMixedScanFixture
    {
        sw::GameObjectManager          _manager;
        sw::CameraComponent*           _pNear;
        sw::CameraComponent*           _pLast;
        const sw::PropertyInfo*        _pPriority;
        sw::vector<sw::Component*>     _listComponent;
        int32                          _basePriority;
        sw::editor::InspectorMixedScan _scan;

        explicit InspectorMixedScanFixture( uint32 count )
            : _manager{}
            , _pNear{ spawnCamera( "Near" ) }
            , _pLast{ spawnCamera( "Last" ) }
            , _pPriority{ sw::CameraComponent::StaticType()->findProperty( sw::hashed_string( "_priority" ) ) }
            , _listComponent{}
            , _basePriority{ _pNear->getPriority() }
            , _scan{}
        {
            _listComponent.assign( count, spawnCamera( "First" ) );
            _listComponent[1]         = _pNear;
            _listComponent[count - 1] = _pLast;
        }

        sw::CameraComponent* spawnCamera( const utf8* pName ) { return InspectorMultiSelectionTestInternal::spawn( _manager, pName, true )->addComponent<sw::CameraComponent>(); }
        void                 setDifferent( sw::CameraComponent* pCamera, bool bDifferent ) const { pCamera->setPriority( _basePriority + ( bDifferent ? 1 : 0 ) ); }
        bool                 step( uint32 valuesPerStep, uint32 firstScanLeft = sw::editor::InspectorMixedScan::kFirstScanValuesPerFrame ) { return _scan.updateMixedValues( *_pPriority, _listComponent, valuesPerStep, firstScanLeft ); }
    };
} // namespace

/**
 * @brief [InspectorMultiSelectionTest] 활성 칸은 주 선택의 값을 보이고, 값이 다르면 혼합이다 — 주 선택이 어느 쪽이든
 */
SW_TEST_CASE( InspectorMultiSelectionTest, ActiveStateFollowsPrimaryAndMarksMixed )
{
    using Internal = InspectorMultiSelectionTestInternal;
    using Multi    = sw::editor::InspectorMultiSelection;

    sw::GameObjectManager manager;
    sw::GameObject*       pOn      = Internal::spawn( manager, "On", true );
    sw::GameObject*       pOnOther = Internal::spawn( manager, "OnOther", true );
    sw::GameObject*       pOff     = Internal::spawn( manager, "Off", false );
    SW_REQUIRE_NOT_NULL( pOn );
    SW_REQUIRE_NOT_NULL( pOnOther );
    SW_REQUIRE_NOT_NULL( pOff );

    const Multi::ActiveState same = Internal::readFreshActiveState( { pOn, pOnOther } );
    SW_EXPECT_TRUE( same._bActive );
    SW_EXPECT_FALSE( same._bMixed );

    const Multi::ActiveState mixedOn = Internal::readFreshActiveState( { pOn, pOnOther, pOff } );
    SW_EXPECT_TRUE( mixedOn._bActive );
    SW_EXPECT_TRUE( mixedOn._bMixed );

    const Multi::ActiveState mixedOff = Internal::readFreshActiveState( { pOff, pOn } );
    SW_EXPECT_FALSE( mixedOff._bActive );
    SW_EXPECT_TRUE( mixedOff._bMixed );

    const Multi::ActiveState empty = Internal::readFreshActiveState( {} );
    SW_EXPECT_FALSE( empty._bActive );
    SW_EXPECT_FALSE( empty._bMixed );
}

/**
 * @brief [InspectorMultiSelectionTest] 활성 칸은 자기 비트다 — 꺼진 부모 아래의 켜진 자식과 켜진 오브젝트는 혼합이 아니다
 */
SW_TEST_CASE( InspectorMultiSelectionTest, ActiveStateReadsTheSelfBitNotTheHierarchy )
{
    using Internal = InspectorMultiSelectionTestInternal;
    using Multi    = sw::editor::InspectorMultiSelection;

    sw::GameObjectManager manager;
    sw::GameObject*       pParent = Internal::spawn( manager, "Parent", false );
    sw::GameObject*       pChild  = Internal::spawn( manager, "Child", true );
    sw::GameObject*       pOther  = Internal::spawn( manager, "Other", true );
    SW_REQUIRE_NOT_NULL( pParent );
    SW_REQUIRE_NOT_NULL( pChild );
    SW_REQUIRE_NOT_NULL( pOther );
    (void)pParent->addComponent<sw::SceneComponent>(); // 부모 붙이기는 장면 컴포넌트끼리의 일이다
    (void)pChild->addComponent<sw::SceneComponent>();
    SW_REQUIRE_TRUE( pChild->attachToParent( pParent ) );
    SW_REQUIRE_FALSE( pChild->isActiveInHierarchy() );

    const Multi::ActiveState state = Internal::readFreshActiveState( { pChild, pOther } );
    SW_EXPECT_TRUE( state._bActive );
    SW_EXPECT_FALSE( state._bMixed );
}

/**
 * @brief [InspectorMultiSelectionTest] 활성 적용은 모두에게 입히고 바뀐 것만 되돌리기 한 번으로 묶는다 — 이미 그 값이면 기록이 없다
 * @details 기록은 오브젝트가 든 씬의 스택에 남고, 씬 밖 오브젝트는 기록하지 않는다(`ObjectSnapshot.NoSceneKey`). 헤드리스 셸에는 활성 씬이 없어
 *          미리보기 씬을 만들어 선택을 그 씬과 지역 스택에 묶는다(미리보기 창과 같은 범위) — 메인 스택 · 메인 씬 dirty 로 새지 않는다.
 *          되돌리기 실행은 여기서 하지 않는다(스냅샷 복원은 시나리오 `editor/multi_edit` 의 길이다).
 */
SW_TEST_CASE( InspectorMultiSelectionTest, ApplyActiveGroupsTheChangedObjectsIntoOneUndo )
{
    using Internal = InspectorMultiSelectionTestInternal;
    using Multi    = sw::editor::InspectorMultiSelection;

    sw::test::EditorTestWorkspace::runWithPreviewSelection( "InspectorMultiPreview", []( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem&, sw::CommandStack& stack )
    {
        sw::GameObject* pFirst  = Internal::spawn( manager, "First", true );
        sw::GameObject* pSecond = Internal::spawn( manager, "Second", false );
        sw::GameObject* pThird  = Internal::spawn( manager, "Third", true );
        SW_REQUIRE_NOT_NULL( pFirst );
        SW_REQUIRE_NOT_NULL( pSecond );
        SW_REQUIRE_NOT_NULL( pThird );
        const sw::vector<sw::GameObject*> listObject{ pFirst, pSecond, pThird };

        // 이미 꺼진 Second 는 기록하지 않는다 — 안쪽 명령은 둘, 스택에는 하나
        Multi::applyActive( listObject, false );
        SW_EXPECT_FALSE( pFirst->isActiveSelf() );
        SW_EXPECT_FALSE( pSecond->isActiveSelf() );
        SW_EXPECT_FALSE( pThird->isActiveSelf() );
        SW_REQUIRE_EQUAL( stack.getCommandCount(), size_t{ 1 } );
        const sw::CommandStack::Command& group = stack.getCommand( 0 );
        SW_EXPECT_TRUE( group._label == "Set Active (multiple)" );
        SW_REQUIRE_NOT_NULL( group._listChild.get() );
        SW_EXPECT_EQUAL( group._listChild->size(), size_t{ 2 } );

        // 모두 이미 그 값이면 기록이 늘지 않는다
        Multi::applyActive( listObject, false );
        SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 1 } );

        // 하나만 바뀌어도 이름은 묶음의 것이다
        pSecond->setActive( true );
        Multi::applyActive( listObject, false );
        SW_EXPECT_FALSE( pSecond->isActiveSelf() );
        SW_REQUIRE_EQUAL( stack.getCommandCount(), size_t{ 2 } );
        SW_EXPECT_TRUE( stack.getCommand( 1 )._label == "Set Active (multiple)" );
    } );
}

/**
 * @brief [InspectorMultiSelectionTest] 태그 줄은 선택이 가진 태그를 이름순으로 한 번씩 보이고, 가진 오브젝트 수가 선택 수보다 적으면 혼합이다
 */
SW_TEST_CASE( InspectorMultiSelectionTest, CollectTagsCountsTheObjectsHoldingEachTag )
{
    using Internal = InspectorMultiSelectionTestInternal;
    using Multi    = sw::editor::InspectorMultiSelection;

    sw::GameObjectManager manager;
    sw::GameObject*       pFirst  = Internal::spawn( manager, "First", true );
    sw::GameObject*       pSecond = Internal::spawn( manager, "Second", true );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    pFirst->addTag( "Test.Bulk.Red"_tag );
    pFirst->addTag( "Test.Bulk.Blue"_tag );
    pSecond->addTag( "Test.Bulk.Red"_tag );

    sw::vector<Multi::TagRow> listRow{ Multi::TagRow{} }; // 먼저 비운다
    Multi::collectTags( { pFirst, pSecond }, listRow );
    SW_REQUIRE_EQUAL( listRow.size(), size_t{ 2 } );
    SW_EXPECT_TRUE( listRow[0]._tag == "Test.Bulk.Blue"_tag );
    SW_EXPECT_EQUAL( listRow[0]._objectCount, 1u );
    SW_EXPECT_TRUE( listRow[1]._tag == "Test.Bulk.Red"_tag );
    SW_EXPECT_EQUAL( listRow[1]._objectCount, 2u );
}

/**
 * @brief [InspectorMultiSelectionTest] 태그 붙이기 · 떼기는 선택 전부에 닿고 다른 태그는 남긴다 — 바뀐 것만 되돌리기 한 번으로 묶고, 되돌리면 오브젝트마다의 처음 태그다
 */
SW_TEST_CASE( InspectorMultiSelectionTest, ApplyTagChangesEveryObjectInOneUndo )
{
    using Internal = InspectorMultiSelectionTestInternal;
    using Multi    = sw::editor::InspectorMultiSelection;

    sw::test::EditorTestWorkspace::runWithPreviewSelection( "InspectorMultiTagPreview", []( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem&, sw::CommandStack& stack )
    {
        const sw::TagID red  = "Test.Bulk.Red"_tag;
        const sw::TagID blue = "Test.Bulk.Blue"_tag;

        sw::GameObject* pFirst  = Internal::spawn( manager, "First", true );
        sw::GameObject* pSecond = Internal::spawn( manager, "Second", true );
        sw::GameObject* pThird  = Internal::spawn( manager, "Third", true );
        SW_REQUIRE_NOT_NULL( pFirst );
        SW_REQUIRE_NOT_NULL( pSecond );
        SW_REQUIRE_NOT_NULL( pThird );
        pFirst->addTag( red );
        pSecond->addTag( blue );
        manager.mergePendingAdds();
        const sw::vector<sw::GameObject*> listObject{ pFirst, pSecond, pThird };
        const auto                        hasTag = []( const sw::GameObject* pObject, sw::TagID tag )
        { return pObject->getTags().hasTag( tag, sw::TagMatch::Exact ); };

        // 이미 가진 First 는 기록하지 않는다 — 안쪽 명령은 둘, 스택에는 하나
        Multi::applyTag( listObject, red, true );
        SW_EXPECT_TRUE( hasTag( pSecond, red ) );
        SW_EXPECT_TRUE( hasTag( pSecond, blue ) );
        SW_EXPECT_TRUE( hasTag( pThird, red ) );
        SW_REQUIRE_EQUAL( stack.getCommandCount(), size_t{ 1 } );
        SW_EXPECT_TRUE( stack.getCommand( 0 )._label == "Add Tag (multiple)" );
        SW_REQUIRE_NOT_NULL( stack.getCommand( 0 )._listChild.get() );
        SW_EXPECT_EQUAL( stack.getCommand( 0 )._listChild->size(), size_t{ 2 } );

        Multi::applyTag( listObject, red, false );
        SW_EXPECT_FALSE( hasTag( pFirst, red ) );
        SW_EXPECT_FALSE( hasTag( pSecond, red ) );
        SW_EXPECT_FALSE( hasTag( pThird, red ) );
        SW_EXPECT_TRUE( hasTag( pSecond, blue ) );
        SW_REQUIRE_EQUAL( stack.getCommandCount(), size_t{ 2 } );
        SW_EXPECT_TRUE( stack.getCommand( 1 )._label == "Remove Tag (multiple)" );

        // 되돌리기 한 번이 선택 전부를 돌린다
        SW_REQUIRE_TRUE( stack.undo() );
        SW_EXPECT_TRUE( hasTag( pFirst, red ) );
        SW_EXPECT_TRUE( hasTag( pSecond, red ) );
        SW_EXPECT_TRUE( hasTag( pThird, red ) );
        SW_REQUIRE_TRUE( stack.undo() );
        SW_EXPECT_TRUE( hasTag( pFirst, red ) );
        SW_EXPECT_FALSE( hasTag( pSecond, red ) );
        SW_EXPECT_FALSE( hasTag( pThird, red ) );
        SW_EXPECT_TRUE( hasTag( pSecond, blue ) );
    } );
}

/**
 * @brief [InspectorMultiSelectionTest] 공통 아닌 컴포넌트 수 — 결함: 공통 타입의 두 번째 컴포넌트까지 "모든 오브젝트에 있지 않다" 로 셌다
 */
SW_TEST_CASE( InspectorMultiSelectionTest, UnsharedCountIgnoresSecondComponentOfASharedType )
{
    using Internal = InspectorMultiSelectionTestInternal;
    using Multi    = sw::editor::InspectorMultiSelection;

    sw::GameObjectManager manager;
    sw::GameObject*       pFirst  = Internal::spawn( manager, "First", true );
    sw::GameObject*       pSecond = Internal::spawn( manager, "Second", true );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    const sw::vector<sw::GameObject*>            listObject{ pFirst, pSecond };
    sw::vector<sw::editor::EditorMultiEditGroup> listCommon;

    // 둘 다 같은 타입을 둘씩 가졌다 — 공통 하나, 공통 아닌 것 없음
    SW_REQUIRE_NOT_NULL( pFirst->addComponent<sw::SignificanceSourceComponent>() );
    SW_REQUIRE_NOT_NULL( pFirst->addComponent<sw::SignificanceSourceComponent>() );
    SW_REQUIRE_NOT_NULL( pSecond->addComponent<sw::SignificanceSourceComponent>() );
    SW_REQUIRE_NOT_NULL( pSecond->addComponent<sw::SignificanceSourceComponent>() );
    sw::editor::EditorMultiEditGroup::collectCommonComponents( listObject, listCommon );
    SW_REQUIRE_EQUAL( listCommon.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( Multi::countUnsharedComponents( *pFirst, listCommon ), size_t{ 0 } );

    // 주 선택에만 있는 타입은 센다. 주 선택에 없는 타입은 세지 않는다
    SW_REQUIRE_NOT_NULL( pFirst->addComponent<sw::CameraComponent>() );
    sw::editor::EditorMultiEditGroup::collectCommonComponents( listObject, listCommon );
    SW_REQUIRE_EQUAL( listCommon.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( Multi::countUnsharedComponents( *pFirst, listCommon ), size_t{ 1 } );
    SW_EXPECT_EQUAL( Multi::countUnsharedComponents( *pSecond, listCommon ), size_t{ 0 } );
}

/**
 * @brief [InspectorMultiSelectionTest] 혼합 판정 — 값이 같으면 아니고 하나라도 다르면 혼합이다. 컴포넌트가 하나면 혼합이 아니다
 */
SW_TEST_CASE( InspectorMultiSelectionTest, MixedValuesCompareTheComponentsProperty )
{
    using Internal = InspectorMultiSelectionTestInternal;

    const sw::TypeInfo* pType = sw::CameraComponent::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pPriority = pType->findProperty( sw::hashed_string( "_priority" ) );
    SW_REQUIRE_NOT_NULL( pPriority );

    sw::GameObjectManager manager;
    sw::GameObject*       pFirst  = Internal::spawn( manager, "First", true );
    sw::GameObject*       pSecond = Internal::spawn( manager, "Second", true );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    sw::CameraComponent* pFirstCamera  = pFirst->addComponent<sw::CameraComponent>();
    sw::CameraComponent* pSecondCamera = pSecond->addComponent<sw::CameraComponent>();
    SW_REQUIRE_NOT_NULL( pFirstCamera );
    SW_REQUIRE_NOT_NULL( pSecondCamera );

    const sw::vector<sw::Component*> listComponent{ pFirstCamera, pSecondCamera };
    sw::editor::InspectorMixedScan   scan;
    constexpr uint32                 kStep         = sw::editor::InspectorMixedScan::kMinValuesPerStep;
    uint32                           firstScanLeft = sw::editor::InspectorMixedScan::kFirstScanValuesPerFrame;
    SW_EXPECT_FALSE( scan.updateMixedValues( *pPriority, listComponent, kStep, firstScanLeft ) );
    pSecondCamera->setPriority( pFirstCamera->getPriority() + 1 );
    SW_EXPECT_TRUE( scan.updateMixedValues( *pPriority, listComponent, kStep, firstScanLeft ) );
    pSecondCamera->setPriority( pFirstCamera->getPriority() );
    SW_EXPECT_FALSE( scan.updateMixedValues( *pPriority, listComponent, kStep, firstScanLeft ) );
    sw::editor::InspectorMixedScan single;
    SW_EXPECT_FALSE( single.updateMixedValues( *pPriority, { pFirstCamera }, kStep, firstScanLeft ) );
}

/**
 * @brief [InspectorMultiSelectionTest] 혼합 판정의 첫 바퀴는 프레임 몫만큼만 견주고 다음 프레임이 이어 본다 — 결함: 8000 개를 고른 프레임이 프로퍼티마다 전부 견줘 3.8 ms 를 썼다
 */
SW_TEST_CASE( InspectorMultiSelectionTest, MixedFirstScanSpendsOnlyTheFrameShare )
{
    constexpr uint32          kStep  = 16;
    constexpr uint32          kShare = 64;
    InspectorMixedScanFixture fixture{ kShare * 2 + 1 }; // 0 번을 뺀 값이 두 몫이다
    SW_REQUIRE_NOT_NULL( fixture._pPriority );
    fixture.setDifferent( fixture._pLast, true );

    // 한 프레임의 몫을 두 프로퍼티(판정 둘)가 나눠 쓴다 — 앞이 다 쓰면 뒤는 다음 프레임에 시작한다
    sw::editor::InspectorMixedScan other;
    uint32                         firstScanLeft = kShare;
    SW_EXPECT_FALSE( fixture._scan.updateMixedValues( *fixture._pPriority, fixture._listComponent, kStep, firstScanLeft ) );
    SW_EXPECT_EQUAL( firstScanLeft, 0u );
    SW_EXPECT_FALSE( other.updateMixedValues( *fixture._pPriority, fixture._listComponent, kStep, firstScanLeft ) );
    SW_EXPECT_EQUAL( other._cursor, 1u );

    // 다음 프레임은 이어서 보아 마지막 값에서 혼합을 안다
    SW_EXPECT_TRUE( fixture.step( kStep, kShare ) );
    SW_EXPECT_FALSE( other._bScannedAll );
}

/**
 * @brief [InspectorMultiSelectionTest] 판정을 이어 가는 혼합 값 — 알림 없이 바뀐 값은 돌아가며 보는 한 바퀴 안에 드러나고, 되돌리면 곧바로 풀린다
 */
SW_TEST_CASE( InspectorMultiSelectionTest, MixedScanFindsALaterChangeWithinOneRound )
{
    constexpr uint32          kStep = 64;
    InspectorMixedScanFixture fixture{ kStep * 4 };
    SW_REQUIRE_NOT_NULL( fixture._pPriority );
    SW_EXPECT_FALSE( fixture.step( kStep ) );

    fixture.setDifferent( fixture._pLast, true );
    bool bMixed{ false };
    for ( uint32 stepIndex = 0; stepIndex < 4 && bMixed == false; ++stepIndex )
    {
        bMixed = fixture.step( kStep );
    }
    SW_EXPECT_TRUE( bMixed );

    // 달랐던 값이 같아져도 다른 값이 남아 있으면 혼합이다
    fixture.setDifferent( fixture._pNear, true );
    fixture.setDifferent( fixture._pLast, false );
    SW_EXPECT_TRUE( fixture.step( kStep ) );
    fixture.setDifferent( fixture._pNear, false );
    SW_EXPECT_FALSE( fixture.step( kStep ) );
}

/**
 * @brief [InspectorMultiSelectionTest] 프레임의 비교 수는 프로퍼티 수로 나눠 갖는다 — 결정적 실행도 같은 조각으로 돌아, 늦게 바뀐 값은 정해진 step 에 드러난다
 */
SW_TEST_CASE( InspectorMultiSelectionTest, MixedScanSharesTheFrameBudgetInDeterministicRuns )
{
    using Scan = sw::editor::InspectorMixedScan;
    const sw::test::ScopedDeterministicRunPolicy deterministic{ true };
    SW_EXPECT_EQUAL( Scan::kValuesPerFrame, Scan::computeValuesPerStep( 0 ) );
    SW_EXPECT_EQUAL( Scan::kValuesPerFrame / 8, Scan::computeValuesPerStep( 8 ) );
    SW_EXPECT_EQUAL( Scan::kMinValuesPerStep, Scan::computeValuesPerStep( Scan::kValuesPerFrame ) );

    const uint32              valuesPerStep = Scan::computeValuesPerStep( 8 );
    InspectorMixedScanFixture fixture{ valuesPerStep * 2 + 1 }; // 0 번을 뺀 값이 두 조각이다
    SW_REQUIRE_NOT_NULL( fixture._pPriority );
    SW_EXPECT_FALSE( fixture.step( valuesPerStep ) ); // 처음은 전부 본다
    fixture.setDifferent( fixture._pLast, true );
    SW_EXPECT_FALSE( fixture.step( valuesPerStep ) ); // 첫 조각에는 없다
    SW_EXPECT_TRUE( fixture.step( valuesPerStep ) );
}

SW_TEST_FILE_END()
