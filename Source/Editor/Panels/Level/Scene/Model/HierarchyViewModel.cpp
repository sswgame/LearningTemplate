#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/HierarchyViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/Scene/EditorGameObjectCommands.h"
#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/Commands/Scene/EditorSiblingOrder.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Base/Workspace/View/EditorCamera.h"
#include "Editor/Base/Workspace/View/EditorViewStateSubsystem.h"
#include "Editor/Shell/GUI/Theme/Model/EditorComponentIconRow.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHierarchySceneField{};
        template <>
        constexpr PrivateField<&Scene::_assembly> kHierarchySceneField<struct SceneAssembly>{};

        struct HierarchyViewModelInternal
        {
            /** @brief 행 라벨(`<보이는 글>###<id>`)을 짓습니다. 이름이 길어도 `###` 뒤 id 가 잘리지 않는다 — 잘리면 두 행의 ImGui id 가 겹친다. */
            template <typename... Args>
            static void formatRowLabel( string& outLabel, string_view format, const Args&... args )
            {
                StringBuilder<constant::buffer::kMax256> labelBuilder;
                labelBuilder.appendFormat( format, args... );
                outLabel.clear(); // 앞 프레임 글의 저장 공간을 다시 쓴다
                outLabel.append( labelBuilder.c_str() );
            }

            /** @brief @p inoutListEntry 의 다음 항목을 처음 값으로 되돌려 내줍니다. 목록 끝이면 하나 늘립니다. */
            static HierarchyRowEntry& takeEntry( vector<HierarchyRowEntry>& inoutListEntry, size_t& inoutEntryCount )
            {
                if ( inoutEntryCount == inoutListEntry.size() )
                    inoutListEntry.emplace_back();
                HierarchyRowEntry& entry = inoutListEntry[inoutEntryCount++];
                entry.reset();
                return entry;
            }

            /**
             * @brief 계층 라벨에 붙일 `[Category]` 뱃지를 덧붙입니다.
             * @param category 컴포넌트 타입의 리플렉션 Category (`TypeInfo::getCategory`).
             * @param inoutBadge 누적 중인 뱃지 문자열. 비어 있지 않으면 앞에 공백이 붙습니다. 줄마다 프레임마다 만들어 힙을 쓰지 않는 고정 버퍼다(넘치면 자른다).
             * @details 타입 이름이 아니라 Category 로 고르므로 게임이 넣은 컴포넌트도 뱃지가 붙고, 엔진이 컴포넌트를 늘려도 패널을
             *          고칠 필요가 없습니다("컴포넌트 추가" 메뉴와 같은 기준). 같은 Category 는 한 번만 넣습니다.
             */
            static void appendCategoryBadge( string_view category, fixed_string<constant::buffer::kMax256>& inoutBadge )
            {
                if ( category.empty() )
                    return;

                // 같은 Category 의 컴포넌트가 여럿 붙어 있으면 뱃지도 여럿이 된다. 그래서 한 번만 넣는다.
                fixed_string<constant::buffer::kMax256> token{ "[" };
                token.append( category );
                token.append( "]" );
                if ( inoutBadge.view().find( token.view() ) != string_view::npos )
                    return;

                if ( inoutBadge.empty() == false )
                    inoutBadge.appendTruncated( " " );
                inoutBadge.appendTruncated( token.view() );
            }

            /**
             * @brief 오브젝트 행의 글(아이콘 · 이름 · ID)과 범주 배지를 따로 만듭니다. 배지는 행 글에 넣지 않고 창이 그린 뒤 회색으로 얹는다 — 이름과 같은 색 · 같은 글에 붙여
             *        좁은 하이어라키에서 이름 뒤가 "[Rendering 3" 처럼 잘리고 이름과 구분되지 않았다(ui_audit 00, 언리얼 Outliner 는 종류를 회색 열로 둔다).
             */
            static void populateObjectLabel( const GameObject& object, HierarchyRowEntry& outEntry )
            {
                // 배지는 리플렉션 Category 에서 가져온다. 컴포넌트 추가 메뉴가 이미 쓰는 데이터다. 타입 이름을 비교하면 게임이 추가한 컴포넌트는 배지가 없다.
                for ( const Component* pComp : object.getComponents() )
                {
                    const TypeInfo* pTypeInfo = pComp != nullptr ? pComp->getTypeInfo() : nullptr;
                    if ( pTypeInfo != nullptr )
                        appendCategoryBadge( pTypeInfo->getCategory(), outEntry._badge );
                }
                // 오브젝트 아이콘은 빌보드 종류 컴포넌트(라이트, 카메라, 오디오)가 있으면 그 아이콘이고, 없으면 기본 오브젝트 아이콘이다.
                const utf8* pIcon = EditorSiblingOrder::isFolder( object ) ? SW_EDITOR_ICON( "Folder" ) : EditorComponentIconRow::findObjectRow( object )._pGlyph;
                formatRowLabel( outEntry._label, "%# %###go%#", pIcon, object.getName().c_str(), object.getObjectID() );
            }

            // 단축키는 대상이 없다 — 빈 대상은 주 선택을 옮긴다
            static void runMoveUp( EditorTransaction& /*transaction*/ ) { EditorGameObjectCommands::moveTargetStep( EditorCommandTarget{}, StepDirection::Previous ); }
            static void runMoveDown( EditorTransaction& /*transaction*/ ) { EditorGameObjectCommands::moveTargetStep( EditorCommandTarget{}, StepDirection::Next ); }
            static void runCreateFolder( EditorTransaction& /*transaction*/ ) { HierarchyViewModelInternal::createFolder(); }

            /** @brief 이름 바꾸기를 요청합니다(맥락 메뉴 · F2). 계층 창이 다음 프레임에 그 행의 입력 칸을 엽니다. */
            static void runRename( const EditorCommandTarget& target )
            {
                const uint64 objectID = HierarchyCommands::findTargetObjectID( target );
                if ( objectID != 0 )
                    HierarchyViewModel::requestRename( objectID );
            }

            static void runToggleIsolateSelection( const EditorCommandTarget& /*target*/ ) { HierarchyViewModel::toggleIsolateSelection(); }

            /** @brief 주 선택이 폴더면 그 안에, 아니면 루트에 정리용 폴더를 만듭니다(언리얼 아웃라이너의 새 폴더). */
            static void createFolder()
            {
                GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                if ( pManager == nullptr )
                    return;
                GameObject* pSelected = editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject();
                GameObject* pParent   = pSelected != nullptr && EditorSiblingOrder::isFolder( *pSelected ) ? pSelected : nullptr;
                (void)EditorSiblingOrder::createFolder( *pManager, pParent ); // 편집이 막혔으면 nullptr 이고 아무것도 바뀌지 않는다
            }
        };
    } // namespace

    void HierarchyRequestSubsystem::resetToFreshEditor()
    {
        _pendingRenameID = 0;
        _listIsolatedID.clear();
    }

    HierarchyViewModel::HierarchyViewModel()
        : _rowModel{}
        , _rebuildBudget{}
        , _listDetailRow{}
        , _listRowIDScratch{}
        , _anchorObjectID{ 0 }
        , _revealObjectID{ 0 }
        , _lastPrimaryID{ 0 }
        , _renamingObjectID{ 0 }
        , _addComponentSearch{}
        , _bClickedThisFrame{ SW_FALSE }
    {
    }

    bool HierarchyViewModel::hasActiveScene()
    {
        return editor::EditorSceneUtil::getActiveObjectManager() != nullptr;
    }

    HierarchyDropZone HierarchyViewModel::computeDropZone( float32 cursorY, float32 rowMinY, float32 rowMaxY )
    {
        const float32 height = rowMaxY - rowMinY;
        if ( height <= 0.0f )
            return HierarchyDropZone::Onto;
        const float32 fraction = ( cursorY - rowMinY ) / height;
        if ( fraction < kDropEdgeFraction )
            return HierarchyDropZone::Before;
        if ( fraction > 1.0f - kDropEdgeFraction )
            return HierarchyDropZone::After;
        return HierarchyDropZone::Onto;
    }

    bool HierarchyViewModel::isBareGameCamera( const GameObject& root, const CameraComponent* pGameCamera )
    {
        return pGameCamera != nullptr && &pGameCamera->getOwner() == &root && root.hasChildren() == false && root.getComponents().size() == 1;
    }

    void HierarchyViewModel::gather( string_view filterText, const RowVisibleRange& window, HierarchyViewState& outState )
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.hierarchy.gather" );
        outState._renameStartText.clear();
        outState._selectedComponentID = 0;
        outState._visibleRootCount    = 0;
        outState._bHasScene           = SW_FALSE;
        outState._bFilterActive       = SW_FALSE;
        outState._bEmptyScene         = SW_FALSE;
        outState._bRenameStarted      = SW_FALSE;
        GameObjectManager* pManager   = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr )
        {
            outState._listEntry.clear();
            outState._listSelectedObjectID.clear();
            outState._selectionStructureGeneration = 0;
            return;
        }
        outState._bHasScene = SW_TRUE;

        revealExternalSelection(); // 조상을 펼친다 — 아래 refresh 가 따라갈 행까지 편다
        const GameObject* pEditorCamera   = EditorGameObjectCommands::findEditorCameraObject();
        uint64&           pendingRenameID = editor::EditorSubsystem::getSubsystem<HierarchyRequestSubsystem>()._pendingRenameID;
        // 이름 칸을 열 행과 따라갈 행은 이번 프레임에 있어야 한다(방금 만든 오브젝트일 수 있다) — 그때는 예산 없이 짓는다.
        FrameTimeBudget unlimitedBudget;
        const bool      bNeedsCurrentRows = pendingRenameID != 0 || _revealObjectID != 0;
        _rowModel.refresh( *pManager, filterText, pEditorCamera != nullptr ? pEditorCamera->getObjectID() : 0, bNeedsCurrentRows ? unlimitedBudget : _rebuildBudget.refill() );

        // 이름 바꾸기 명령(맥락 메뉴 · F2)이 남긴 요청을 그 행의 입력 칸으로 연다.
        if ( pendingRenameID != 0 )
        {
            const GameObject* pRenamed = pManager->findGameObjectByID( pendingRenameID );
            if ( pRenamed != nullptr )
            {
                _renamingObjectID         = pendingRenameID;
                outState._renameStartText = pRenamed->getName().view();
                outState._bRenameStarted  = SW_TRUE;
            }
            pendingRenameID = 0;
        }
        // 이름 칸은 행이 그려질 때만 확정 · 취소를 받는다. 필터 · 접힘 · 지움으로 행이 없어지면 끝내야 나중에 행이 돌아올 때 옛 칸이 다시 열리지 않는다.
        if ( _renamingObjectID != 0 && _rowModel.findRowOfObject( _renamingObjectID ).has_value() == false )
            endRename();

        // 선택이 크면(8000 개) 매 프레임 복사하지 않는다 — 선택과 구조가 그대로면 지난 목록이다
        const EditorSelectionSubsystem& selection = editor::EditorFocusUtil::getMainSceneSelection();
        if ( outState._selectionRevision != selection.getRevision() || outState._selectionStructureGeneration != pManager->getStructureGeneration() )
        {
            selection.getSelectedObjectIDs( outState._listSelectedObjectID );
            outState._selectionRevision            = selection.getRevision();
            outState._selectionStructureGeneration = pManager->getStructureGeneration();
        }
        const Scene* pScene           = editor::EditorSceneUtil::getActiveScene();
        outState._selectedComponentID = selection.getSelectedComponentID();
        outState._visibleRootCount    = _rowModel.getVisibleRootCount();
        outState._bFilterActive       = _rowModel.isFilterActive();
        if ( outState._bFilterActive == false && outState._visibleRootCount <= 1 )
        {
            const GameObject* const pOnlyRoot = _rowModel.getRows().empty() ? nullptr : pManager->findGameObjectByID( _rowModel.getRows()[0]._objectID );
            outState._bEmptyScene             = _rowModel.getRows().empty() || ( pScene != nullptr && pOnlyRoot != nullptr && isBareGameCamera( *pOnlyRoot, pScene->getActiveGameCamera() ) );
        }

        collectDetailRows( window, _listDetailRow );
        uint32 nextRow    = 0;
        size_t entryCount = 0; // 앞 프레임의 항목(라벨 글 저장 공간)을 다시 쓴다
        for ( const uint32 row : _listDetailRow )
        {
            appendSkippedRun( nextRow, row, outState._listEntry, entryCount );
            HierarchyRowEntry& entry = HierarchyViewModelInternal::takeEntry( outState._listEntry, entryCount );
            // 다시 짓기를 미룬 사이에 지워진 행 — 같은 높이의 빈 줄로 둬 아래 행이 밀리지 않는다(다음 다시 짓기에 빠진다).
            if ( fillRowDetail( row, *pManager, selection, pScene, entry ) == false )
            {
                uint32& skippedRows = _rowModel.getRows()[row]._type == HierarchyRowType::Object ? entry._skippedObjectRows : entry._skippedComponentRows;
                skippedRows         = 1;
            }
            nextRow = row + 1;
        }
        appendSkippedRun( nextRow, static_cast<uint32>( _rowModel.getRows().size() ), outState._listEntry, entryCount );
        outState._listEntry.resize( entryCount );
        _revealObjectID = 0; // 따라갈 행을 넘겼다. 필터 밖이라 행이 없으면 따라갈 것도 없다
    }

    void HierarchyViewModel::revealExternalSelection()
    {
        const GameObject* pPrimary             = editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject();
        const uint64      primaryID            = pPrimary != nullptr ? pPrimary->getObjectID() : 0;
        const bool        bRevealPrimaryObject = primaryID != _lastPrimaryID && _bClickedThisFrame == false && primaryID != 0;
        if ( bRevealPrimaryObject )
        {
            _revealObjectID = primaryID;
            _rowModel.expandAncestors( *pPrimary );
        }
        _lastPrimaryID     = primaryID;
        _bClickedThisFrame = SW_FALSE;
    }

    void HierarchyViewModel::collectDetailRows( const RowVisibleRange& window, vector<uint32>& outListRow ) const
    {
        outListRow.clear();
        const vector<HierarchyRowTree::TreeRow>& listRow  = _rowModel.getRows();
        const uint32                             rowCount = static_cast<uint32>( listRow.size() );
        if ( rowCount == 0 )
            return;
        if ( window._bSkipOffscreenRows == false )
        {
            outListRow.reserve( rowCount );
            for ( uint32 row = 0; row < rowCount; ++row )
            {
                outListRow.push_back( row );
            }
            return;
        }

        // 화면 범위의 앞뒤 한 행씩 더 둔다 — 창의 안쪽 여백만큼 걸친 행을 놓치지 않는다.
        const uint32 firstVisible = _rowModel.findRowAtOffset( window._scrollY, window._stride );
        const uint32 lastVisible  = _rowModel.findRowAtOffset( window._scrollY + window._viewHeight, window._stride );
        const uint32 firstRow     = firstVisible > 0 ? firstVisible - 1 : 0;
        const uint32 lastRow      = MathUtil::min( lastVisible + 1, rowCount - 1 );
        // 행의 조상도 세부가 있어야 창이 트리를 그 깊이까지 연다. 범위 안 행의 조상은 범위 안에 있거나 첫 행의 조상이다(행이 미리 순회 순서라 서브트리가 이어져 있다).
        auto pushWithAncestors = [&listRow, &outListRow]( uint32 row )
        {
            for ( uint32 cursor = row; cursor != HierarchyRowTree::kNoRow; cursor = listRow[cursor]._parentRow )
            {
                outListRow.push_back( cursor );
            }
        };
        pushWithAncestors( firstRow );
        for ( uint32 row = firstRow + 1; row <= lastRow; ++row )
        {
            outListRow.push_back( row );
        }
        // 이름 바꾸는 행은 화면 밖이어도 입력 칸이 살아 있어야 확정 · 취소가 닿고, 따라갈 행은 창이 그 자리로 스크롤한다.
        // 행 찾기는 행 수에 비례하므로 그 일이 있을 때만 한다(이름 바꾸는 동안 · 따라가는 한 프레임).
        for ( const uint64 forcedObjectID : { _renamingObjectID, _revealObjectID } )
        {
            if ( forcedObjectID == 0 )
                continue;
            const optional<uint32> forcedRow = _rowModel.findRowOfObject( forcedObjectID );
            if ( forcedRow.has_value() )
                pushWithAncestors( *forcedRow );
        }
        VectorUtil::sortUnique( outListRow );
    }

    void HierarchyViewModel::appendSkippedRun( uint32 firstRow, uint32 endRow, vector<HierarchyRowEntry>& inoutListEntry, size_t& inoutEntryCount ) const
    {
        if ( endRow <= firstRow )
            return;
        const uint32       objectRows = _rowModel.countObjectRowsBefore( endRow ) - _rowModel.countObjectRowsBefore( firstRow );
        HierarchyRowEntry& entry      = HierarchyViewModelInternal::takeEntry( inoutListEntry, inoutEntryCount );
        entry._skippedObjectRows      = objectRows;
        entry._skippedComponentRows   = ( endRow - firstRow ) - objectRows;
    }

    bool HierarchyViewModel::fillRowDetail( uint32 row, GameObjectManager& manager, const EditorSelectionSubsystem& selection, const Scene* pScene,
                                            HierarchyRowEntry& outEntry ) const
    {
        const HierarchyRowTree::TreeRow& treeRow    = _rowModel.getRows()[row];
        const bool                       bObjectRow = treeRow._type == HierarchyRowType::Object;
        // 행은 id 만 든다. 세부를 채우는 행(화면에 보이는 수십 개)마다 찾고, 찾기는 잠금 · 해시 없는 칸 읽기다(`GameObjectManager::findGameObjectByID` 의 빠른 길).
        GameObject* const pObject    = manager.findGameObjectByID( treeRow._objectID );
        Component* const  pComponent = pObject != nullptr && bObjectRow == false ? pObject->findComponentByID( treeRow._id ) : nullptr;
        const bool        bRowGone   = pObject == nullptr || ( bObjectRow == false && pComponent == nullptr );
        if ( bRowGone )
            return false;
        GameObject& object  = *pObject;
        outEntry._id        = treeRow._id;
        outEntry._objectID  = treeRow._objectID;
        outEntry._depth     = treeRow._depth;
        outEntry._type      = treeRow._type;
        outEntry._bExpanded = treeRow._bExpanded;
        outEntry._bLeaf     = treeRow._bLeaf;
        outEntry._name.assignTruncated( object.getName().view() );
        // 글(아이콘 · 라벨 · 배지)은 입력이 바뀐 행만 짓는다. 선택 · 잠금 · 숨김 같은 상태는 아래에서 매 프레임 읽어 누른 프레임에 보인다(언리얼 아웃라이너도 바뀐 항목만 다시 만든다).
        // 컴포넌트 · 태그 붙이기는 행 트리 재구성 횟수가, 모듈 다시 읽기(아이콘 · 범주 메타)는 형식 테이블 세대가 잡는다.
        // shortcut: 아이콘 표 데이터만 다시 읽으면 행 트리가 다시 지어질 때까지 옛 글리프다. 표를 실행 중에 고쳐 쓰게 되면 표 세대를 키에 더한다.
        const string_view compName   = bObjectRow ? string_view{} : pComponent->getComponentName().view();
        const uint64      textKey    = Hasher{}
                                           .add( treeRow._id )
                                           .add( treeRow._type )
                                           .add( _rowModel.getRebuildCount() )
                                           .add( editor::EditorSubsystem::getSubsystem<TypeRegistry>().getGeneration() )
                                           .add( object.getName().view(), TextCase::Exact )
                                           .add( compName, TextCase::Exact )
                                           .finish();
        const bool        bBuildText = outEntry._textKey != textKey;
        outEntry._textKey            = textKey;

        if ( bObjectRow )
        {
            if ( bBuildText )
            {
                outEntry._badge.clear(); // 배지는 덧붙여 짓는다
                HierarchyViewModelInternal::populateObjectLabel( object, outEntry );
            }
            outEntry._bSelected = selection.hasObject( &object );
            // 프리팹 인스턴스는 이름을 파랗게 표시한다(유니티 Hierarchy). 씬 인스턴스의 앵커와 멤버도 같다 — 저장이 차이로 쓰는 오브젝트다.
            const bool bSceneInstance = pScene != nullptr && ( pScene->getSceneInstancePath( treeRow._id ).empty() == false ||
                                                               ContainerUtil::contains( kHierarchySceneField<SceneAssembly>.read( *pScene )._mapInstanceMember, treeRow._id ) );
            outEntry._bPrefabInstance = bSceneInstance || EditorSceneUtil::findPrefabPath( &object ).empty() == false;
            outEntry._bHiddenInEditor = object.isRenderHidden();
            outEntry._bLocked         = editor::EditorSubsystem::getSubsystem<EditorViewStateSubsystem>().isObjectLocked( treeRow._id );
            outEntry._bRenaming       = treeRow._id == _renamingObjectID;
            outEntry._bScrollTo       = treeRow._id == _revealObjectID;
            return true;
        }

        Component& component = *pComponent;
        outEntry._bSelected  = selection.getPrimaryObjectID() == treeRow._objectID && selection.getSelectedComponentID() == treeRow._id;
        if ( bBuildText == false )
            return true;
        outEntry._badge.clear(); // 앞 프레임에 오브젝트 행이던 칸일 수 있다
        if ( treeRow._type == HierarchyRowType::SceneComponent )
        {
            // 행 앞에 컴포넌트 아이콘을 그린다. 언리얼의 Outliner 나 Godot 의 씬 트리처럼 종류를 한눈에 알 수 있다.
            const utf8* pName = component.getComponentName().empty() == false ? component.getComponentName().c_str() : "SceneComponent";
            const utf8* pIcon = EditorComponentIconRow::findRow( component.getTypeInfo() )._pGlyph;
            HierarchyViewModelInternal::formatRowLabel( outEntry._label, "%# %###sc%#", pIcon, pName, treeRow._id );
            return true;
        }
        const utf8* pName = component.getComponentName().empty() == false ? component.getComponentName().c_str() : "Component";
        HierarchyViewModelInternal::formatRowLabel( outEntry._label, "%###c%#", pName, treeRow._id );
        return true;
    }

    void HierarchyViewModel::requestRename( uint64 objectID )
    {
        editor::EditorSubsystem::getSubsystem<HierarchyRequestSubsystem>()._pendingRenameID = objectID;
    }

    void HierarchyViewModel::endRename()
    {
        _renamingObjectID = 0;
        requestRename( 0 );
    }

    void HierarchyViewModel::focusMainSelection()
    {
        editor::EditorFocusUtil::setFocusedSelection( nullptr );
    }

    void HierarchyViewModel::setHiddenInEditor( uint64 objectID, bool bHidden )
    {
        GameObject* pFound = editor::EditorSceneUtil::findActiveObject( objectID );
        if ( pFound != nullptr )
            EditorSceneCommands::setHiddenInEditor( pFound, bHidden, EditorHiddenScope::WithChildren );
    }

    void HierarchyViewModel::toggleIsolateSelection()
    {
        GameObjectManager* const pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr )
            return;
        vector<uint64>& listIsolatedID = editor::EditorSubsystem::getSubsystem<HierarchyRequestSubsystem>()._listIsolatedID;
        if ( listIsolatedID.empty() == false )
        {
            for ( const uint64 objectID : listIsolatedID )
            {
                EditorSceneCommands::setHiddenInEditor( editor::EditorSceneUtil::findActiveObject( objectID ), false, EditorHiddenScope::ObjectOnly );
            }
            listIsolatedID.clear();
            return;
        }
        vector<uint64> listSelectedID;
        editor::EditorFocusUtil::getMainSceneSelection().getSelectedObjectIDs( listSelectedID );
        if ( listSelectedID.empty() )
            return;
        const GameObject* const pEditorCamera = EditorGameObjectCommands::findEditorCameraObject();
        vector<GameObject*>     listObject;
        pManager->getAllGameObjects( DevSceneIterationAccess::getKey(), listObject );
        for ( GameObject* pObject : listObject )
        {
            bool bKept = pObject == pEditorCamera || pObject->isRenderHidden();
            for ( const GameObject* pAncestor = pObject; pAncestor != nullptr && bKept == false; pAncestor = pAncestor->getParent() )
            {
                bKept = VectorUtil::contains( listSelectedID, pAncestor->getObjectID() );
            }
            if ( bKept )
                continue;
            EditorSceneCommands::setHiddenInEditor( pObject, true, EditorHiddenScope::ObjectOnly );
            listIsolatedID.push_back( pObject->getObjectID() );
        }
    }

    void HierarchyViewModel::setObjectLocked( uint64 objectID, bool bLocked )
    {
        editor::EditorSubsystem::getSubsystem<EditorViewStateSubsystem>().setObjectLocked( objectID, bLocked );
    }

    void HierarchyViewModel::clickRow( uint64 objectID, SelectionMode mode )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        GameObject*        pFound   = editor::EditorSceneUtil::findActiveObject( objectID );
        if ( pFound == nullptr )
            return;
        EditorSelectionSubsystem& selection = editor::EditorFocusUtil::getMainSceneSelection();
        _bClickedThisFrame                  = SW_TRUE;
        const SelectionModeInfo& info       = SelectionModeInfo::get( mode );
        const SelectionMode      setMode    = info._bReplace ? SelectionMode::Replace : SelectionMode::Add; // 범위를 푼 오브젝트 묶음을 놓는 모드
        const bool               bNoRange   = info._bRange == false || _anchorObjectID == 0;
        if ( bNoRange )
        {
            // 기준 행이 없으면 범위도 없다 — 범위 모드는 그 행 하나를 놓는다.
            selection.selectObject( pFound, info._bRange ? setMode : mode );
            _anchorObjectID = objectID;
            return;
        }

        // 범위는 시작 행부터 이 행까지(행 순서) 모두 선택한다. 유니티, 언리얼, 윈도 탐색기와 같다.
        vector<uint64>& listRow = _listRowIDScratch;
        _rowModel.collectObjectRowIDs( listRow );
        const optional<size_t> anchorIndex = VectorUtil::findIndex( listRow, _anchorObjectID );
        const optional<size_t> clickIndex  = VectorUtil::findIndex( listRow, objectID );
        if ( anchorIndex.has_value() == false || clickIndex.has_value() == false )
        {
            selection.selectObject( pFound, SelectionMode::Add );
            return;
        }

        const size_t        first = MathUtil::min( *anchorIndex, *clickIndex );
        const size_t        last  = MathUtil::max( *anchorIndex, *clickIndex );
        vector<GameObject*> listRange;
        editor::EditorSceneUtil::collectObjectsByID( *pManager, span<const uint64>( listRow.data() + first, last - first + 1 ), listRange );
        selection.selectObjects( listRange, setMode ); // 범위를 한 번에 고른다(알림 한 번)
    }

    void HierarchyViewModel::selectComponent( uint64 objectID, uint64 componentID )
    {
        GameObject* pFound = editor::EditorSceneUtil::findActiveObject( objectID );
        if ( pFound == nullptr )
            return;
        Component* pComp = pFound->findComponentByID( componentID );
        if ( pComp == nullptr )
            return;
        _bClickedThisFrame = SW_TRUE; // 이 창에서 고른 것이라 따라가기 대상이 아니다
        editor::EditorFocusUtil::getMainSceneSelection().selectComponent( pFound, pComp );
    }

    void HierarchyViewModel::selectAllRows()
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr )
            return;
        _rowModel.collectObjectRowIDs( _listRowIDScratch );
        vector<GameObject*> listRow;
        editor::EditorSceneUtil::collectObjectsByID( *pManager, _listRowIDScratch, listRow );
        editor::EditorFocusUtil::getMainSceneSelection().selectObjects( listRow, SelectionMode::Replace ); // 한 번 대입이다 — 행마다 고르면 제곱이다
    }

    void HierarchyViewModel::selectStep( StepDirection direction )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr )
            return;
        vector<uint64>& listRow = _listRowIDScratch;
        _rowModel.collectObjectRowIDs( listRow );
        if ( listRow.empty() )
            return;
        const uint64 primaryID = editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObjectID();
        const size_t current   = primaryID != 0 ? VectorUtil::findIndex( listRow, primaryID ).value_or( listRow.size() ) : listRow.size();
        size_t       next      = 0; // 주 선택이 행에 없으면 첫 행
        if ( current < listRow.size() && direction == StepDirection::Next )
            next = MathUtil::min( current + 1, listRow.size() - 1 );
        else if ( current < listRow.size() && current > 0 )
            next = current - 1;
        GameObject* pNext = pManager->findGameObjectByID( listRow[next] );
        if ( pNext == nullptr )
            return;
        editor::EditorFocusUtil::getMainSceneSelection().selectObject( pNext, SelectionMode::Replace );
        _anchorObjectID    = pNext->getObjectID();
        _bClickedThisFrame = SW_TRUE; // 키로 선택한 것이므로 따라가기 대상이 아니다
    }

    // 아래 씬 쓰기는 게임 스레드에 넘긴다(`EditorCommandSubsystem::requestSceneEdit`) — 이 UI 프레임 뒤 게임 단계가 거래 하나로 실행한다. 람다는 id · 문자열 사본만 붙잡는다.
    void HierarchyViewModel::createObject()
    {
        EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( []( EditorTransaction& transaction )
        {
            GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
            if ( pManager != nullptr )
                (void)EditorSceneCommands::create( transaction, pManager, nullptr ); // 편집이 막혔으면 nullptr 이고 아무것도 바뀌지 않는다
        } );
    }

    void HierarchyViewModel::renameObject( uint64 objectID, const utf8* pName )
    {
        // 글은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다.
        EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [objectID, pNameText = make_shared<const string>( pName != nullptr ? pName : "" )]( EditorTransaction& transaction )
        {
            GameObject* pFound = editor::EditorSceneUtil::findActiveObject( objectID );
            if ( pFound != nullptr )
                (void)EditorSceneCommands::rename( transaction, pFound, pNameText->c_str() ); // 빈 이름은 거절하므로 이름이 그대로 남는다
        } );
    }

    void HierarchyViewModel::dropObject( uint64 draggedID, uint64 targetID, HierarchyDropZone zone )
    {
        EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [draggedID, targetID, zone]( EditorTransaction& transaction )
        {
            GameObjectManager* pManager  = editor::EditorSceneUtil::getActiveObjectManager();
            GameObject*        pDragged  = editor::EditorSceneUtil::findActiveObject( draggedID );
            GameObject*        pTarget   = editor::EditorSceneUtil::findActiveObject( targetID );
            const bool         bAllFound = pManager != nullptr && pDragged != nullptr && pTarget != nullptr;
            if ( bAllFound == false )
                return;
            if ( zone == HierarchyDropZone::Onto )
                (void)EditorSceneCommands::reparent( transaction, pDragged, pTarget ); // 순환 · 편집 잠금이면 아무것도 바꾸지 않는다
            else
                (void)EditorSiblingOrder::moveBeside( *pManager, pDragged, pTarget, zone == HierarchyDropZone::After ? StepDirection::Next : StepDirection::Previous, EditorGameObjectCommands::findEditorCameraObject() ); // 실패는 아무것도 바꾸지 않는다
        } );
    }

    void HierarchyViewModel::detachToRoot( uint64 draggedID )
    {
        EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [draggedID]( EditorTransaction& transaction )
        {
            GameObject* pDragged = editor::EditorSceneUtil::findActiveObject( draggedID );
            if ( pDragged != nullptr && pDragged->getParent() != nullptr )
                (void)EditorSceneCommands::unparent( transaction, pDragged, "Detach GameObject to Root" ); // 편집 잠금이면 아무것도 바꾸지 않는다
        } );
    }

    void HierarchyViewModel::spawnPrefab( const utf8* pPath, uint64 parentID )
    {
        EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [pPathText = make_shared<const string>( pPath != nullptr ? pPath : "" ), parentID]( EditorTransaction& /*transaction*/ )
        {
            GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
            if ( pManager != nullptr )
                (void)EditorAssetCommands::spawnPrefab( pManager, pPathText->c_str(), { editor::EditorSceneUtil::findActiveObject( parentID ) } ); // 실패는 명령이 알린다
        } );
    }

    void HierarchyViewModel::addComponent( uint64 objectID, const hashed_string& typeName )
    {
        EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [objectID, typeName]( EditorTransaction& transaction )
        {
            GameObject* pFound = editor::EditorSceneUtil::findActiveObject( objectID );
            if ( pFound != nullptr )
                (void)EditorSceneCommands::addComponent( transaction, pFound, typeName ); // 더했는지는 되돌리기가 기록하고 실패는 명령이 알린다
        } );
    }

    void HierarchyViewModel::selectAllWith( const SelectSameItem& item )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr )
            return;
        vector<GameObject*> listMatch;
        if ( item._typeName.empty() )
        {
            EditorSceneCommands::collectObjectsWithTag( *pManager, item._tag, listMatch );
        }
        else
        {
            const TypeInfo* pType = editor::EditorSubsystem::getSubsystem<TypeRegistry>().findType( item._typeName );
            if ( pType == nullptr )
                return; // 메뉴를 그린 뒤 모듈이 내려 형식이 사라졌다
            EditorSceneCommands::collectObjectsWithComponent( *pManager, pType, listMatch );
        }
        (void)EditorSceneCommands::selectObjects( listMatch ); // 0 이면 고를 것이 없다(메뉴를 그린 뒤 오브젝트가 지워졌다)
    }

    void HierarchyViewModel::collectTypeFilterNames( vector<string>& outListName ) const
    {
        outListName.clear();
        const GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager != nullptr )
            HierarchyFilter::collectComponentTypeNames( *pManager, outListName );
    }

    void HierarchyViewModel::collectSelectSameMenu( uint64 objectID, SelectSameMenu& outMenu )
    {
        outMenu._listItem.clear();
        outMenu._typeCount       = 0;
        const GameObject* pFound = editor::EditorSceneUtil::findActiveObject( objectID );
        if ( pFound == nullptr )
            return;
        for ( const Component* pComponent : pFound->getComponents() )
        {
            const TypeInfo* pType = pComponent != nullptr ? pComponent->getTypeInfo() : nullptr;
            if ( pType != nullptr )
                outMenu._listItem.push_back( SelectSameItem{ string( pType->_name.c_str() ), pType->_name, TagID{} } );
        }
        outMenu._typeCount = static_cast<uint32>( outMenu._listItem.size() );
        for ( const TagID tag : pFound->getTags().getTags() )
        {
            fixed_string<constant::buffer::kMax128> label;
            formatstring( label, "Tag %#", tag.getString() );
            outMenu._listItem.push_back( SelectSameItem{ label.toString(), hashed_string{}, tag } );
        }
    }

    optional<uint32> HierarchyViewModel::findObjectRowIndexByName( string_view objectName ) const
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        const string       name{ objectName };
        const GameObject*  pObject = pManager != nullptr ? pManager->findGameObjectByName( hashed_string( name.c_str() ) ) : nullptr;
        if ( pObject == nullptr )
            return nullopt;
        return _rowModel.findObjectRowIndex( pObject->getObjectID() );
    }

    void HierarchyCommands::selectOnlyObject( uint64 objectID )
    {
        GameObject* pFound = editor::EditorSceneUtil::findActiveObject( objectID );
        if ( pFound != nullptr )
            editor::EditorFocusUtil::getMainSceneSelection().selectObject( pFound, SelectionMode::Replace );
    }

    uint64 HierarchyCommands::findTargetObjectID( const EditorCommandTarget& target )
    {
        const GameObject* pFound = EditorGameObjectCommands::findTargetObject( target );
        return pFound != nullptr ? pFound->getObjectID() : 0;
    }

    SW_EDITOR_COMMAND( SceneMoveSiblingUp, "scene.moveSiblingUp", "Move Up in Hierarchy", "Moves the selected object up one place among its siblings",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "GameObject" ) ).inMenu( EditorMenuType::Edit, 2420 ),
                       &HierarchyViewModelInternal::runMoveUp, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( SceneMoveSiblingDown, "scene.moveSiblingDown", "Move Down in Hierarchy", "Moves the selected object down one place among its siblings",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "GameObject" ) ).inMenu( EditorMenuType::Edit, 2421 ),
                       &HierarchyViewModelInternal::runMoveDown, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( SceneCreateFolder, "scene.createFolder", "Create Folder", "Creates an organizing folder under the selected object (or the root)",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Folder" ) ).inMenu( EditorMenuType::Edit, 2422 ),
                       &HierarchyViewModelInternal::runCreateFolder, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( SceneViewIsolateSelection, "scene.view.isolateSelection", "Show Only Selected", "Hides everything but the selection; run again to restore",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Eye" ) ).inMenu( EditorMenuType::Edit, 2423 ).inContextMenu( EditorCommandTargetType::GameObject, 420 ).alsoInPalette(),
                       &HierarchyViewModelInternal::runToggleIsolateSelection, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( ObjectRename, "scene.object.rename", "Rename", "Edits the name of this object in the hierarchy",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "GameObject" ) ).inContextMenu( EditorCommandTargetType::GameObject, 330 ).inScope( EditorKeyScope::panel( editorpanel::kHierarchy ) ).withKey( Key::F2 ),
                       &HierarchyViewModelInternal::runRename, &HierarchyCommands::hasSingleTargetObject, SceneUnrecorded, nullptr ); // 이름 칸을 열고 확정할 때 기록한다

    SW_EDITOR_SUBSYSTEM( HierarchyRequestSubsystem );
} // namespace sw::editor
