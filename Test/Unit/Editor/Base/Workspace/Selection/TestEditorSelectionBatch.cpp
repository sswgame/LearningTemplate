/**
 * @file TestEditorSelectionBatch.cpp
 * @brief 여러 개를 고르는 길(`EditorSelectionSubsystem::selectObjects` · `selectAssets`)이 알림을 한 번만 보내고, 순서 목록과 포함 색인이 함께 맞는지 미리보기 씬에 묶은 선택으로 봅니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/SceneTestObject.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorSelectionBatch )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorSelectionSubsystemTestAccess @brief `EditorSelectionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorSelectionSubsystemTestAccess
    {
        static constexpr const utf8* kListSelectedAssetField = "_listSelectedAsset";
        static constexpr const utf8* kNotifyChanged = "notifyChanged";
        static constexpr const utf8* kOnSelectionChangedField = "_onSelectionChanged";

        static bool hasAsset( const EditorSelectionSubsystem& self, string_view assetPath )
        {
            return VectorUtil::contains( self.getSelectedAssets(), assetPath );
        }

        static void clearAssetSelection( EditorSelectionSubsystem& self )
        {
            if ( self.getSelectedAssets().empty() == false )
            {
                test::ReflectedFieldRead::edit<vector<string>>( self, kListSelectedAssetField ).clear();
                test::ReflectedMethod<void()>::call( self, kNotifyChanged );
            }
        }
        static Delegate<void()>& onSelectionChanged( EditorSelectionSubsystem& self ) { return test::ReflectedFieldRead::edit<Delegate<void()>>( self, kOnSelectionChangedField ); }
    };

    struct EditorSelectionBatchTestInternal
    {
        inline static uint32 s_filterCount{ 0 }; ///< `hasSceneComponent` 가 불린 수

        /** @brief `findSelectedCandidate` 의 거르기입니다. 불린 수를 셉니다. */
        static bool hasSceneComponent( const sw::GameObject& object )
        {
            ++s_filterCount;
            return object.getComponent<sw::SceneComponent>() != nullptr;
        }

        /** @brief @p scene 에 오브젝트 @p count 개를 만들어 만든 순서로 돌려줍니다. */
        static sw::vector<sw::GameObject*> spawn( sw::Scene& scene, size_t count )
        {
            sw::vector<sw::GameObject*> listObject;
            for ( size_t index = 0; index < count; ++index )
            {
                listObject.push_back( scene.getObjectManager()->createGameObject( sw::hashed_string( "BatchProbe" ) ) );
            }
            return listObject;
        }

        /** @brief 선택의 순서 목록이 @p listExpected 와 같은지 봅니다. */
        static bool matchesInOrder( const sw::editor::EditorSelectionSubsystem& selection, const sw::vector<sw::GameObject*>& listExpected )
        {
            const sw::vector<sw::GameObjectHandle>& listHandle = selection.getSelectedHandles();
            if ( listHandle.size() != listExpected.size() )
                return false;
            for ( size_t index = 0; index < listHandle.size(); ++index )
            {
                if ( listHandle[index] != listExpected[index]->getHandle() || selection.hasObject( listExpected[index] ) == false )
                    return false;
            }
            return true;
        }
    };
} // namespace

/**
 * @brief [EditorSelectionSubsystemTest] 많이 골라도 알림은 한 번이고 선택한 순서를 지킨다. 같은 오브젝트를 두 번 넣어도 한 칸이다(감사 E-5 — 전체 선택 제곱)
 */
SW_TEST_CASE( EditorSelectionSubsystemTest, SelectManyNotifiesOnce )
{
    using Internal = EditorSelectionBatchTestInternal;

    sw::Scene        scene( "SelectionBatchProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );

    const sw::vector<sw::GameObject*> listObject = Internal::spawn( scene, 64 );
    for ( const sw::GameObject* pObject : listObject )
    {
        SW_REQUIRE_NOT_NULL( pObject );
    }
    uint32 notifyCount                                                              = 0;
    EditorSelectionSubsystemTestAccess::onSelectionChanged( selection ) = sw::Delegate<void()>( [&notifyCount]()
    { ++notifyCount; } );

    sw::vector<sw::GameObject*> listPicked = listObject;
    listPicked.push_back( listObject[3] ); // 겹친 칸
    listPicked.push_back( nullptr );       // 빈 칸은 버린다
    selection.selectObjects( listPicked, sw::SelectionMode::Replace );
    SW_EXPECT_EQUAL( notifyCount, 1u );
    SW_EXPECT_TRUE( Internal::matchesInOrder( selection, listObject ) );
    SW_EXPECT_TRUE( selection.getPrimaryObject() == listObject[0] );

    // 이미 든 것을 더하면 그대로다
    selection.selectObjects( { listObject[5], listObject[6] }, sw::SelectionMode::Add );
    SW_EXPECT_EQUAL( notifyCount, 2u );
    SW_EXPECT_TRUE( Internal::matchesInOrder( selection, listObject ) );
}

/**
 * @brief [EditorSelectionSubsystemTest] 빼기 · 뒤집기는 남은 순서를 지키고 포함 색인이 목록과 같이 움직인다 — 한 호출에서 뺐다가 다시 넣어도 칸이 겹치지 않는다
 */
SW_TEST_CASE( EditorSelectionSubsystemTest, RemoveAndToggleKeepIndexInSync )
{
    using Internal = EditorSelectionBatchTestInternal;

    sw::Scene        scene( "SelectionToggleProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );

    const sw::vector<sw::GameObject*> listObject = Internal::spawn( scene, 8 );
    for ( const sw::GameObject* pObject : listObject )
    {
        SW_REQUIRE_NOT_NULL( pObject );
    }
    selection.selectObjects( listObject, sw::SelectionMode::Replace );

    // 짝수 칸을 뺀다
    sw::vector<sw::GameObject*> listEven;
    sw::vector<sw::GameObject*> listOdd;
    for ( size_t index = 0; index < listObject.size(); ++index )
    {
        ( index % 2 == 0 ? listEven : listOdd ).push_back( listObject[index] );
    }
    selection.selectObjects( listEven, sw::SelectionMode::Remove );
    SW_EXPECT_TRUE( Internal::matchesInOrder( selection, listOdd ) );
    SW_EXPECT_FALSE( selection.hasObject( listObject[0] ) );

    // 뒤집기: 0 은 들어가 끝에 붙고, 1 은 빠진다. 3 을 두 번 뒤집으면 제자리다.
    selection.selectObjects( { listObject[0], listObject[1], listObject[3], listObject[3] }, sw::SelectionMode::Toggle );
    SW_EXPECT_TRUE( Internal::matchesInOrder( selection, { listObject[3], listObject[5], listObject[7], listObject[0] } ) );
    SW_EXPECT_FALSE( selection.hasObject( listObject[1] ) );

    // 한 개 고르기도 같은 색인을 쓴다
    selection.selectObject( listObject[7], sw::SelectionMode::Remove );
    SW_EXPECT_FALSE( selection.hasObject( listObject[7] ) );
    selection.selectObject( listObject[2], sw::SelectionMode::Replace );
    SW_EXPECT_TRUE( Internal::matchesInOrder( selection, { listObject[2] } ) );
    SW_EXPECT_FALSE( selection.hasObject( listObject[3] ) );

    selection.clearObjectSelection();
    SW_EXPECT_FALSE( selection.hasObject( listObject[2] ) );

    // 미리보기 범위를 푸는 것은 알리지 않고 비운다 — 포함 색인도 같이 비어야 한다
    selection.selectObject( listObject[4], sw::SelectionMode::Replace );
    SW_EXPECT_TRUE( selection.hasObject( listObject[4] ) );
    selection.unlinkPreviewScope();
    SW_EXPECT_FALSE( selection.hasObject( listObject[4] ) );
}

/**
 * @brief [EditorSelectionSubsystemTest] 최상위 집합은 지난 답을 다시 쓰되 부모가 바뀌면(구조 세대) 다시 거른다. 선택이 바뀌어도 다시 거른다
 */
SW_TEST_CASE( EditorSelectionSubsystemTest, TopLevelFollowsReparent )
{
    sw::Scene        scene( "SelectionTopLevelProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );

    sw::GameObject* pParent = sw::test::SceneTestObject::spawn( *scene.getObjectManager(), "TopParent" );
    sw::GameObject* pChild  = sw::test::SceneTestObject::spawn( *scene.getObjectManager(), "TopChild" );
    SW_REQUIRE_NOT_NULL( pParent );
    SW_REQUIRE_NOT_NULL( pChild );
    SW_REQUIRE_TRUE( pChild->attachToParent( pParent ) );
    selection.selectObjects( { pParent, pChild }, sw::SelectionMode::Replace );

    const sw::vector<sw::GameObject*> listParentOnly{ pParent };
    sw::vector<sw::GameObject*>       listTop;
    selection.getTopLevelObjects( listTop );
    SW_EXPECT_TRUE( listTop == listParentOnly );
    selection.getTopLevelObjects( listTop ); // 지난 답
    SW_EXPECT_TRUE( listTop == listParentOnly );

    pChild->detachFromParent();
    selection.getTopLevelObjects( listTop );
    SW_EXPECT_EQUAL( listTop.size(), size_t{ 2 } );

    selection.selectObject( pChild, sw::SelectionMode::Replace );
    selection.getTopLevelObjects( listTop );
    SW_EXPECT_TRUE( ( listTop == sw::vector<sw::GameObject*>{ pChild } ) );
}

/**
 * @brief [EditorSelectionSubsystemTest] 컴포넌트로 찾는 대상은 "없음" 도 다시 쓴다 — 바뀐 것이 없으면 선택을 다시 거르지 않고, 컴포넌트를 붙이거나 선택이 바뀌면 다시 거른다
 */
SW_TEST_CASE( EditorSelectionSubsystemTest, CandidateAnswerIsReusedUntilStructureOrSelectionChanges )
{
    using Internal = EditorSelectionBatchTestInternal;

    sw::Scene        scene( "SelectionCandidateProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );

    const sw::vector<sw::GameObject*> listObject = Internal::spawn( scene, 4 );
    for ( const sw::GameObject* pObject : listObject )
    {
        SW_REQUIRE_NOT_NULL( pObject );
    }
    selection.selectObjects( listObject, sw::SelectionMode::Replace );

    Internal::s_filterCount = 0;
    SW_EXPECT_TRUE( selection.findSelectedCandidate( &Internal::hasSceneComponent ) == nullptr );
    SW_EXPECT_TRUE( selection.findSelectedCandidate( &Internal::hasSceneComponent ) == nullptr );
    SW_EXPECT_EQUAL( Internal::s_filterCount, 4u );

    SW_REQUIRE_NOT_NULL( listObject[2]->addComponent<sw::SceneComponent>() );
    SW_EXPECT_TRUE( selection.findSelectedCandidate( &Internal::hasSceneComponent ) == listObject[2] );
    SW_EXPECT_EQUAL( Internal::s_filterCount, 9u ); // 다시 거른 4 번 + 돌려주기 전 확인 1 번

    selection.selectObject( listObject[0], sw::SelectionMode::Replace );
    SW_EXPECT_TRUE( selection.findSelectedCandidate( &Internal::hasSceneComponent ) == nullptr );
    SW_EXPECT_EQUAL( Internal::s_filterCount, 10u );
}

/**
 * @brief [EditorSelectionSubsystemTest] 에셋도 오브젝트와 같은 모양이다 — 한 번 대입에 알림 한 번, 겹친 · 빈 경로는 버리고, 빼기 · 뒤집기 뒤에도 색인이 목록과 맞는다
 */
SW_TEST_CASE( EditorSelectionSubsystemTest, SelectAssetsKeepsIndexInSync )
{
    sw::Scene        scene( "SelectionAssetProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );

    sw::vector<sw::string> listPath;
    for ( size_t index = 0; index < 64; ++index )
    {
        sw::StringBuilder<sw::constant::buffer::kMax64> pathText;
        pathText.appendFormat( "Assets/Probe%#.xml", static_cast<uint64>( index ) );
        listPath.push_back( pathText.toString() );
    }
    uint32 notifyCount                                                              = 0;
    EditorSelectionSubsystemTestAccess::onSelectionChanged( selection ) = sw::Delegate<void()>( [&notifyCount]()
    { ++notifyCount; } );

    sw::vector<sw::string> listPicked = listPath;
    listPicked.push_back( listPath[3] ); // 겹친 칸
    listPicked.push_back( "" );          // 빈 칸은 버린다
    selection.selectAssets( listPicked, sw::SelectionMode::Replace );
    SW_EXPECT_EQUAL( notifyCount, 1u );
    SW_EXPECT_TRUE( selection.getSelectedAssets() == listPath );
    SW_EXPECT_TRUE( selection.getPrimaryAsset() == listPath[0] );
    SW_EXPECT_TRUE( EditorSelectionSubsystemTestAccess::hasAsset( selection, listPath[63] ) );

    // 뒤집기: 0 은 빠지고 3 은 두 번 뒤집어 제자리, 뺐다 다시 넣은 칸은 원래 자리다
    selection.selectAssets( { listPath[0], listPath[3], listPath[3] }, sw::SelectionMode::Toggle );
    SW_EXPECT_FALSE( EditorSelectionSubsystemTestAccess::hasAsset( selection, listPath[0] ) );
    SW_EXPECT_TRUE( EditorSelectionSubsystemTestAccess::hasAsset( selection, listPath[3] ) );
    SW_EXPECT_EQUAL( selection.getSelectedAssets().size(), size_t{ 63 } );
    SW_EXPECT_TRUE( selection.getSelectedAssets()[2] == listPath[3] );

    selection.selectAsset( listPath[1], sw::SelectionMode::Remove );
    SW_EXPECT_FALSE( EditorSelectionSubsystemTestAccess::hasAsset( selection, listPath[1] ) );
    selection.selectAsset( listPath[5], sw::SelectionMode::Replace );
    SW_EXPECT_TRUE( selection.getSelectedAssets() == sw::vector<sw::string>{ listPath[5] } );
    SW_EXPECT_FALSE( EditorSelectionSubsystemTestAccess::hasAsset( selection, listPath[3] ) );

    EditorSelectionSubsystemTestAccess::clearAssetSelection( selection );
    SW_EXPECT_FALSE( EditorSelectionSubsystemTestAccess::hasAsset( selection, listPath[5] ) );
}

/**
 * @brief [EditorSelectionSubsystemTest] 옮김 맵으로 고른 에셋 id 를 한 번에 바꾼다 — 이어 옮기기(A→B · B→C)를 잘못 겹쳐 보지 않고, 한 id 로 모이면 앞 칸 하나만 남는다(P0-4 옮김 방송)
 */
SW_TEST_CASE( EditorSelectionSubsystemTest, RemapAssetsByMap )
{
    sw::Scene        scene( "SelectionRemapProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );

    selection.selectAssets( { "A", "B", "D", "E" }, sw::SelectionMode::Replace );
    uint32 notifyCount                                                              = 0;
    EditorSelectionSubsystemTestAccess::onSelectionChanged( selection ) = sw::Delegate<void()>( [&notifyCount]()
    { ++notifyCount; } );

    sw::unordered_map<sw::string, sw::string> mapUnrelated;
    mapUnrelated.insert_or_assign( sw::string( "X" ), sw::string( "Y" ) );
    selection.remapAssets( mapUnrelated );
    SW_EXPECT_EQUAL( notifyCount, 0u ); // 바뀐 것이 없으면 알리지 않는다

    sw::unordered_map<sw::string, sw::string> mapMove;
    mapMove.insert_or_assign( sw::string( "A" ), sw::string( "B" ) );
    mapMove.insert_or_assign( sw::string( "B" ), sw::string( "C" ) );
    mapMove.insert_or_assign( sw::string( "E" ), sw::string( "D" ) );
    selection.remapAssets( mapMove );
    SW_EXPECT_EQUAL( notifyCount, 1u );
    SW_EXPECT_TRUE( ( selection.getSelectedAssets() == sw::vector<sw::string>{ "B", "C", "D" } ) );
    SW_EXPECT_TRUE( EditorSelectionSubsystemTestAccess::hasAsset( selection, "B" ) );
    SW_EXPECT_TRUE( EditorSelectionSubsystemTestAccess::hasAsset( selection, "C" ) );
    SW_EXPECT_FALSE( EditorSelectionSubsystemTestAccess::hasAsset( selection, "A" ) );
    SW_EXPECT_FALSE( EditorSelectionSubsystemTestAccess::hasAsset( selection, "E" ) );
}

/**
 * @brief [EditorSelectionSubsystemTest] 옮김 방송이 미리보기 창의 선택이 든 에셋 id 도 고친다 — 창마다 선택이 따로라 메인 선택만 고치면 창의 인스펙터가 없는 파일을 가리켰다(감사 P0-4)
 * @details 미리보기 선택은 묶을 때 에디터 범위의 목록에 오른다(`linkPreviewScope` → `EditorFocusUtil::registerPreviewSelection`) — 에디터 안에서 도는 단위 테스트라 그 목록이 있다.
 */
SW_TEST_CASE( EditorSelectionSubsystemTest, AssetMoveRemapsPreviewSelection )
{
    sw::Scene        scene( "SelectionMoveProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );
    selection.selectAssets( { "scratch/p04/old.material", "scratch/p04/keep.material" }, sw::SelectionMode::Replace );

    sw::editor::EditorSelectionSubsystem    mainSelection;
    sw::editor::EditorSceneSessionSubsystem sceneSession{
        mainSelection, sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorAssetPathSubsystem assetPath{ mainSelection, sceneSession };
    sw::editor::EditorAssetMoveEvent     event;
    event._listMove.push_back( sw::editor::EditorAssetMoveEvent::IDMove{ "scratch/p04/old.material", "scratch/p04/new.material" } );
    assetPath.notifyAssetsMoved( event );

    SW_EXPECT_TRUE( ( selection.getSelectedAssets() == sw::vector<sw::string>{ "scratch/p04/new.material", "scratch/p04/keep.material" } ) );
    SW_EXPECT_FALSE( EditorSelectionSubsystemTestAccess::hasAsset( selection, "scratch/p04/old.material" ) );
    selection.unlinkPreviewScope();
}

/**
 * @brief [EditorSelectionSubsystemTest] 고른 컴포넌트는 주 선택의 것이다 — 주 선택이 남으면 다른 오브젝트를 빼도 남고, 주 선택이 바뀌거나 다시 고르면 풀린다
 * @details 고르는 길(뷰포트 · 계층 · 되돌리기)마다 풀지 않고 선택이 스스로 푼다 — 한 길이 빠뜨리면 인스펙터가 앞 오브젝트의 컴포넌트를 고른 채로 남는다.
 */
SW_TEST_CASE( EditorSelectionSubsystemTest, SelectedComponentBelongsToThePrimary )
{
    sw::Scene        scene( "SelectionComponentProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );
    sw::GameObject* const pFirst  = sw::test::SceneTestObject::spawn( *scene.getObjectManager(), "First" );
    sw::GameObject* const pSecond = sw::test::SceneTestObject::spawn( *scene.getObjectManager(), "Second" );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    const sw::Component* const pComp = pFirst->getComponent<sw::SceneComponent>();
    SW_REQUIRE_NOT_NULL( pComp );

    selection.selectComponent( pFirst, pComp );
    SW_EXPECT_EQUAL( pComp->getComponentID(), selection.getSelectedComponentID() );
    selection.selectObject( pSecond, sw::SelectionMode::Remove ); // 고르지 않은 것을 뺀다
    SW_EXPECT_EQUAL( pComp->getComponentID(), selection.getSelectedComponentID() );
    selection.refreshAfterRestore(); // 키로 다시 찾는다
    SW_EXPECT_EQUAL( pComp->getComponentID(), selection.getSelectedComponentID() );

    selection.selectObject( pSecond, sw::SelectionMode::Replace );
    SW_EXPECT_EQUAL( uint64{ 0 }, selection.getSelectedComponentID() );
    selection.selectComponent( pFirst, pComp );
    selection.selectObject( pFirst, sw::SelectionMode::Remove );
    SW_EXPECT_EQUAL( uint64{ 0 }, selection.getSelectedComponentID() );
}

/**
 * @brief [EditorSelectionSubsystemTest] 미리보기 선택의 등록은 선택과 수명이 같다 — 묶인 채 사라지면 목록 · 대상 선택에서 빠져 메인으로 돌아온다(맨 포인터가 남지 않는다)
 */
SW_TEST_CASE( EditorSelectionSubsystemTest, PreviewRegistrationEndsWithTheSelection )
{
    sw::Scene        scene( "SelectionRegistrationProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem* const pMain = sw::editor::EditorFocusUtil::getFocusedSelection();
    {
        sw::editor::EditorSelectionSubsystem selection;
        selection.linkPreviewScope( scene, stack );
        SW_EXPECT_TRUE( sw::VectorUtil::contains( sw::editor::EditorFocusUtil::getPreviewSelections(), &selection ) );
        sw::editor::EditorFocusUtil::setFocusedSelection( &selection );
        SW_EXPECT_TRUE( sw::editor::EditorFocusUtil::getFocusedSelection() == &selection );
    } // 풀지 않고 사라진다 — 소멸자의 `unlinkPreviewScope` 가 구독을 놓는다
    SW_EXPECT_TRUE( sw::editor::EditorFocusUtil::getFocusedSelection() == pMain );

    sw::editor::EditorSelectionSubsystem unregistered; // 목록에 없는 선택은 대상이 되지 않는다
    sw::editor::EditorFocusUtil::setFocusedSelection( &unregistered );
    SW_EXPECT_TRUE( sw::editor::EditorFocusUtil::getFocusedSelection() == pMain );
}

SW_TEST_FILE_END()
