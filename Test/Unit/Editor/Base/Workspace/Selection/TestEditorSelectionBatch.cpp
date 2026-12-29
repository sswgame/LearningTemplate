/**
 * @file TestEditorSelectionBatch.cpp
 * @brief 여러 개를 고르는 길(`EditorSelectionSubsystem::selectObjects` · `selectAssets`)이 알림을 한 번만 보내고, 순서 목록과 포함 색인이 함께 맞는지 미리보기 씬에 묶은 선택으로 봅니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/SceneTestObject.h"

namespace sw::editor
{
    /** @struct EditorSelectionSubsystemTestAccess @brief `EditorSelectionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorSelectionSubsystemTestAccess
    {
        static bool hasAsset( const EditorSelectionSubsystem& self, string_view assetPath )
        {
            return self._selectedAsset.contains( assetPath );
        }

        static void clearAssetSelection( EditorSelectionSubsystem& self )
        {
            if ( self._selectedAsset.empty() == false )
            {
                self._selectedAsset.clear();
                self.notifyChanged();
            }
        }
        static Delegate<void()>& onSelectionChanged( EditorSelectionSubsystem& self ) { return self._onSelectionChanged; }
    };
} // namespace sw::editor

SW_TEST_FILE_BEGIN( TestEditorSelectionBatch )

namespace
{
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
            sw::vector<sw::GameObject*> objects;
            for ( size_t index = 0; index < count; ++index )
            {
                objects.push_back( scene.getObjectManager()->createGameObject( sw::hashed_string( "BatchProbe" ) ) );
            }
            return objects;
        }

        /** @brief 선택의 순서 목록이 @p expectedList 와 같은지 봅니다. */
        static bool matchesInOrder( const sw::editor::EditorSelectionSubsystem& selection, const sw::vector<sw::GameObject*>& expectedList )
        {
            const sw::vector<sw::GameObjectHandle>& handles = selection.getSelectedHandles();
            if ( handles.size() != expectedList.size() )
                return false;
            for ( size_t index = 0; index < handles.size(); ++index )
            {
                if ( handles[index] != expectedList[index]->getHandle() || selection.hasObject( expectedList[index] ) == false )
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

    const sw::vector<sw::GameObject*> objects = Internal::spawn( scene, 64 );
    for ( const sw::GameObject* pObject : objects )
    {
        SW_REQUIRE_NOT_NULL( pObject );
    }
    uint32 notifyCount             = 0;
    sw::editor::EditorSelectionSubsystemTestAccess::onSelectionChanged( selection ) = sw::Delegate<void()>( [&notifyCount]()
    { ++notifyCount; } );

    sw::vector<sw::GameObject*> pickedList = objects;
    pickedList.push_back( objects[3] ); // 겹친 칸
    pickedList.push_back( nullptr );       // 빈 칸은 버린다
    selection.selectObjects( pickedList, sw::SelectionMode::Replace );
    SW_EXPECT_EQUAL( notifyCount, 1u );
    SW_EXPECT_TRUE( Internal::matchesInOrder( selection, objects ) );
    SW_EXPECT_TRUE( selection.getPrimaryObject() == objects[0] );

    // 이미 든 것을 더하면 그대로다
    selection.selectObjects( { objects[5], objects[6] }, sw::SelectionMode::Add );
    SW_EXPECT_EQUAL( notifyCount, 2u );
    SW_EXPECT_TRUE( Internal::matchesInOrder( selection, objects ) );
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

    const sw::vector<sw::GameObject*> objects = Internal::spawn( scene, 8 );
    for ( const sw::GameObject* pObject : objects )
    {
        SW_REQUIRE_NOT_NULL( pObject );
    }
    selection.selectObjects( objects, sw::SelectionMode::Replace );

    // 짝수 칸을 뺀다
    sw::vector<sw::GameObject*> evenList;
    sw::vector<sw::GameObject*> oddList;
    for ( size_t index = 0; index < objects.size(); ++index )
    {
        ( index % 2 == 0 ? evenList : oddList ).push_back( objects[index] );
    }
    selection.selectObjects( evenList, sw::SelectionMode::Remove );
    SW_EXPECT_TRUE( Internal::matchesInOrder( selection, oddList ) );
    SW_EXPECT_FALSE( selection.hasObject( objects[0] ) );

    // 뒤집기: 0 은 들어가 끝에 붙고, 1 은 빠진다. 3 을 두 번 뒤집으면 제자리다.
    selection.selectObjects( { objects[0], objects[1], objects[3], objects[3] }, sw::SelectionMode::Toggle );
    SW_EXPECT_TRUE( Internal::matchesInOrder( selection, { objects[3], objects[5], objects[7], objects[0] } ) );
    SW_EXPECT_FALSE( selection.hasObject( objects[1] ) );

    // 한 개 고르기도 같은 색인을 쓴다
    selection.selectObject( objects[7], sw::SelectionMode::Remove );
    SW_EXPECT_FALSE( selection.hasObject( objects[7] ) );
    selection.selectObject( objects[2], sw::SelectionMode::Replace );
    SW_EXPECT_TRUE( Internal::matchesInOrder( selection, { objects[2] } ) );
    SW_EXPECT_FALSE( selection.hasObject( objects[3] ) );

    selection.clearObjectSelection();
    SW_EXPECT_FALSE( selection.hasObject( objects[2] ) );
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

    const sw::vector<sw::GameObject*> parentOnlyList{ pParent };
    sw::vector<sw::GameObject*>       topList;
    selection.getTopLevelObjects( topList );
    SW_EXPECT_TRUE( topList == parentOnlyList );
    selection.getTopLevelObjects( topList ); // 지난 답
    SW_EXPECT_TRUE( topList == parentOnlyList );

    pChild->detachFromParent();
    selection.getTopLevelObjects( topList );
    SW_EXPECT_EQUAL( topList.size(), size_t{ 2 } );

    selection.selectObject( pChild, sw::SelectionMode::Replace );
    selection.getTopLevelObjects( topList );
    SW_EXPECT_TRUE( ( topList == sw::vector<sw::GameObject*>{ pChild } ) );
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

    const sw::vector<sw::GameObject*> objects = Internal::spawn( scene, 4 );
    for ( const sw::GameObject* pObject : objects )
    {
        SW_REQUIRE_NOT_NULL( pObject );
    }
    selection.selectObjects( objects, sw::SelectionMode::Replace );

    Internal::s_filterCount = 0;
    SW_EXPECT_TRUE( selection.findSelectedCandidate( &Internal::hasSceneComponent ) == nullptr );
    SW_EXPECT_TRUE( selection.findSelectedCandidate( &Internal::hasSceneComponent ) == nullptr );
    SW_EXPECT_EQUAL( Internal::s_filterCount, 4u );

    SW_REQUIRE_NOT_NULL( objects[2]->addComponent<sw::SceneComponent>() );
    SW_EXPECT_TRUE( selection.findSelectedCandidate( &Internal::hasSceneComponent ) == objects[2] );
    SW_EXPECT_EQUAL( Internal::s_filterCount, 9u ); // 다시 거른 4 번 + 돌려주기 전 확인 1 번

    selection.selectObject( objects[0], sw::SelectionMode::Replace );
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

    sw::vector<sw::string> paths;
    for ( size_t index = 0; index < 64; ++index )
    {
        sw::StringBuilder<sw::constant::buffer::kMax64> pathText;
        pathText.appendFormat( "Assets/Probe%#.xml", static_cast<uint64>( index ) );
        paths.push_back( pathText.toString() );
    }
    uint32 notifyCount             = 0;
    sw::editor::EditorSelectionSubsystemTestAccess::onSelectionChanged( selection ) = sw::Delegate<void()>( [&notifyCount]()
    { ++notifyCount; } );

    sw::vector<sw::string> pickedList = paths;
    pickedList.push_back( paths[3] ); // 겹친 칸
    pickedList.push_back( "" );          // 빈 칸은 버린다
    selection.selectAssets( pickedList, sw::SelectionMode::Replace );
    SW_EXPECT_EQUAL( notifyCount, 1u );
    SW_EXPECT_TRUE( selection.getSelectedAssets() == paths );
    SW_EXPECT_TRUE( selection.getPrimaryAsset() == paths[0] );
    SW_EXPECT_TRUE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, paths[63] ) );

    // 뒤집기: 0 은 빠지고 3 은 두 번 뒤집어 제자리, 뺐다 다시 넣은 칸은 원래 자리다
    selection.selectAssets( { paths[0], paths[3], paths[3] }, sw::SelectionMode::Toggle );
    SW_EXPECT_FALSE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, paths[0] ) );
    SW_EXPECT_TRUE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, paths[3] ) );
    SW_EXPECT_EQUAL( selection.getSelectedAssets().size(), size_t{ 63 } );
    SW_EXPECT_TRUE( selection.getSelectedAssets()[2] == paths[3] );

    selection.selectAsset( paths[1], sw::SelectionMode::Remove );
    SW_EXPECT_FALSE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, paths[1] ) );
    selection.selectAsset( paths[5], sw::SelectionMode::Replace );
    SW_EXPECT_TRUE( selection.getSelectedAssets() == sw::vector<sw::string>{ paths[5] } );
    SW_EXPECT_FALSE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, paths[3] ) );

    sw::editor::EditorSelectionSubsystemTestAccess::clearAssetSelection( selection );
    SW_EXPECT_FALSE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, paths[5] ) );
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
    uint32 notifyCount             = 0;
    sw::editor::EditorSelectionSubsystemTestAccess::onSelectionChanged( selection ) = sw::Delegate<void()>( [&notifyCount]()
    { ++notifyCount; } );

    sw::unordered_map<sw::string, sw::string> unrelatedMap;
    unrelatedMap.insert_or_assign( sw::string( "X" ), sw::string( "Y" ) );
    selection.remapAssets( unrelatedMap );
    SW_EXPECT_EQUAL( notifyCount, 0u ); // 바뀐 것이 없으면 알리지 않는다

    sw::unordered_map<sw::string, sw::string> moveMap;
    moveMap.insert_or_assign( sw::string( "A" ), sw::string( "B" ) );
    moveMap.insert_or_assign( sw::string( "B" ), sw::string( "C" ) );
    moveMap.insert_or_assign( sw::string( "E" ), sw::string( "D" ) );
    selection.remapAssets( moveMap );
    SW_EXPECT_EQUAL( notifyCount, 1u );
    SW_EXPECT_TRUE( ( selection.getSelectedAssets() == sw::vector<sw::string>{ "B", "C", "D" } ) );
    SW_EXPECT_TRUE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, "B" ) );
    SW_EXPECT_TRUE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, "C" ) );
    SW_EXPECT_FALSE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, "A" ) );
    SW_EXPECT_FALSE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, "E" ) );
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

    sw::editor::EditorSelectionSubsystem mainSelection;
    sw::editor::EditorWorkspaceSubsystem workspace{
        mainSelection, sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorAssetMoveEvent event;
    event._moves.push_back( sw::editor::EditorAssetIDMove{ "scratch/p04/old.material", "scratch/p04/new.material" } );
    workspace.notifyAssetsMoved( event );

    SW_EXPECT_TRUE( ( selection.getSelectedAssets() == sw::vector<sw::string>{ "scratch/p04/new.material", "scratch/p04/keep.material" } ) );
    SW_EXPECT_FALSE( sw::editor::EditorSelectionSubsystemTestAccess::hasAsset( selection, "scratch/p04/old.material" ) );
    selection.unlinkPreviewScope();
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
