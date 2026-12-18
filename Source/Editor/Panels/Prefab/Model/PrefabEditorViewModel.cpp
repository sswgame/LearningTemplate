#include "pch.h"

#include "Editor/Panels/Prefab/Model/PrefabEditorViewModel.h"

#include "Core/Log/Logger.h"

#include "Editor/Common/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Common/Commands/Scene/EditorInspectorCommands.h"
#include "Editor/Common/Commands/Scene/EditorPrefabIsolation.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        struct PrefabEditorViewModelInternal
        {
            /** @brief @p pScene 의 매니저입니다. 씬이 없으면 nullptr 입니다. */
            static GameObjectManager* findManager( Scene* pScene ) { return pScene != nullptr ? pScene->getObjectManager() : nullptr; }

            /** @brief @p object 와 그 자손을 깊이 우선으로 줄에 담습니다(지우는 중인 오브젝트는 뺀다). */
            static void collectRows( const GameObject& object, int32 depth, const EditorSelectionSubsystem& selection, vector<PrefabEditorChildRow>& outListRow )
            {
                PrefabEditorChildRow row{};
                row._name      = object.getName().c_str();
                row._objectID  = object.getObjectID();
                row._depth     = depth;
                row._bSelected = selection.hasObject( &object ) ? SW_TRUE : SW_FALSE;
                outListRow.push_back( std::move( row ) );
                vector<GameObject*> listChild;
                object.getChildren( listChild );
                for ( const GameObject* pChild : listChild )
                {
                    if ( pChild != nullptr && pChild->isPendingDestroy() == false )
                        collectRows( *pChild, depth + 1, selection, outListRow );
                }
            }
        };
    } // namespace

    PrefabEditorViewModel::PrefabEditorViewModel()
        : _pIsolation{ make_unique<EditorPrefabIsolation>() }
        , _pendingNestedPath{}
        , _gatheredRootID{ 0 }
        , _gatheredGeneration{ 0 }
        , _gatheredSelectionRevision{ 0 }
        , _bRootSpawned{ SW_FALSE }
    {
    }

    ToolAssetLoadResult PrefabEditorViewModel::readDocument( string_view path, shared_ptr<const PrefabAsset>& outStaged, string& outStatus ) const
    {
        if ( path.empty() )
            return ToolAssetLoadResult::Missing;
        outStaged = editor::getSubsystem<AssetManager>().getAssetCache<PrefabCache>().loadPrefab( path );
        if ( outStaged != nullptr )
            return ToolAssetLoadResult::Loaded;
        outStatus = SW_LOCKEY( "EdStatus", "PrefabReadFailed" ); // 열린 루트 · 고름은 그대로다
        return ToolAssetLoadResult::Malformed;
    }

    PrefabEditorViewModel::~PrefabEditorViewModel() = default;

    EditorAssetType PrefabEditorViewModel::getDocumentType()
    {
        return EditorAssetType{ PrefabAsset::kAssetType };
    }

    bool PrefabEditorViewModel::requestOpenWindow( string_view prefabPath, string_view panelID )
    {
        if ( prefabPath.empty() || EditorPlaySessionSubsystem::getUIState().isStopped() == false )
            return false;
        EditorWorkspaceSubsystem& workspace = editor::getSubsystem<EditorWorkspaceSubsystem>();
        workspace.setFocusedAssetPath( string{ prefabPath }.c_str() ); // 문서 패널이 다음 그리기에서 문서를 바꾼다
        workspace.requestOpenPanelByID( panelID );
        editor::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyPrefabTitle" ), SW_LOCKEY( "EdCommon", "NotifyPrefabIsolated" ),
                                                                    NotificationKind::Info } );
        return true;
    }

    void PrefabEditorViewModel::notifyExited()
    {
        editor::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyPrefabTitle" ), SW_LOCKEY( "EdCommon", "NotifyPrefabIsolationExited" ),
                                                                    NotificationKind::Info } );
    }

    void PrefabEditorViewModel::gather( Scene* pScene, const EditorSelectionSubsystem& selection, PrefabEditorViewState& outState )
    {
        outState._prefabPath        = getPrefabPath();
        outState._status            = _status;
        outState._bIsolating        = _pIsolation->isActive() ? SW_TRUE : SW_FALSE;
        outState._bNested           = _pIsolation->getDepth() > 1 ? SW_TRUE : SW_FALSE;
        GameObjectManager* pManager = PrefabEditorViewModelInternal::findManager( pScene );
        const uint64       rootID   = _pIsolation->getRootObjectID();
        const GameObject*  pTop     = pManager != nullptr ? pManager->findGameObjectByID( rootID ) : nullptr;
        // 줄은 단계 루트 · 구조 세대(이름 · 부모 · 생성 · 파괴) · 선택 차례가 같으면 그대로다. 창이 열린 동안 프레임마다 하위 전체를 다시 펴지 않는다(BoneHierarchyViewModel 과 같은 열쇠).
        const uint64 generation = pManager != nullptr ? pManager->getStructureGeneration() : 0;
        const bool   bUnchanged = pTop != nullptr && outState._listChildRow.empty() == false && _gatheredRootID == rootID && _gatheredGeneration == generation &&
                                _gatheredSelectionRevision == selection.getRevision();
        if ( bUnchanged )
            return;
        outState._listChildRow.clear();
        _gatheredRootID            = 0;
        _gatheredGeneration        = 0;
        _gatheredSelectionRevision = 0;
        if ( pTop == nullptr )
            return;
        PrefabEditorViewModelInternal::collectRows( *pTop, 0, selection, outState._listChildRow );
        _gatheredRootID            = rootID;
        _gatheredGeneration        = generation;
        _gatheredSelectionRevision = selection.getRevision();
    }

    bool PrefabEditorViewModel::isIsolating() const
    {
        return _pIsolation->isActive();
    }

    string_view PrefabEditorViewModel::getPrefabPath() const
    {
        return _pIsolation->getPrefabPath();
    }

    void PrefabEditorViewModel::resetForNewScene()
    {
        _bRootSpawned = SW_FALSE; // 새 씬에는 문서 루트가 아직 없다
        _pIsolation->clear();
    }

    bool PrefabEditorViewModel::rebuildRoot( Scene* pScene, EditorSelectionSubsystem& selection, string_view documentPath )
    {
        GameObjectManager* pManager = PrefabEditorViewModelInternal::findManager( pScene );
        if ( pManager == nullptr )
            return false;
        // 옛 문서 — 루트를 지우면 중첩 단계의 루트 · 숨긴 오브젝트도 함께 사라진다(모두 문서 루트의 자손이다).
        GameObject* pOldRoot = _pIsolation->isActive() ? pManager->findGameObjectByID( _pIsolation->getDocumentRootObjectID() ) : nullptr;
        selection.clearObjectSelection();
        _pIsolation->clear();
        if ( pOldRoot != nullptr )
            pManager->destroyGameObject( pOldRoot );
        _bRootSpawned = SW_TRUE;

        const string path{ documentPath };
        GameObject*  pRoot = EditorAssetCommands::spawnPrefab( pManager, path.c_str(), { nullptr, nullptr, EditorSpawnUndo::Skip } );
        if ( pRoot == nullptr )
        {
            _status = SW_LOCKEY( "EdStatus", "PrefabSpawnFailed" );
            return false;
        }
        _status.clear();
        _pIsolation->push( *pManager, documentPath, *pRoot, true );
        selection.selectObject( pRoot );
        return true;
    }

    void PrefabEditorViewModel::remapPath( string_view oldPath, string_view newPath )
    {
        _pIsolation->remapPath( oldPath, newPath );
        if ( string_view{ _pendingNestedPath } == oldPath )
            _pendingNestedPath = string{ newPath };
    }

    void PrefabEditorViewModel::refusePendingNested()
    {
        if ( _pendingNestedPath.empty() )
            return;
        _pendingNestedPath.clear();
        _status = SW_LOCKEY( "EdStatus", "PrefabSaveBeforeNested" );
    }

    void PrefabEditorViewModel::enterPendingNested( Scene* pScene, EditorSelectionSubsystem& selection )
    {
        if ( _pendingNestedPath.empty() )
            return;
        const string path = std::move( _pendingNestedPath );
        _pendingNestedPath.clear();
        if ( enterNested( pScene, selection, path ) == false )
            _status = SW_LOCKEY( "EdStatus", "PrefabNestedOpenFailed" );
    }

    bool PrefabEditorViewModel::enterNested( Scene* pScene, EditorSelectionSubsystem& selection, string_view prefabPath )
    {
        GameObjectManager* pManager     = PrefabEditorViewModelInternal::findManager( pScene );
        const bool         bCannotEnter = pManager == nullptr || prefabPath.empty() || _pIsolation->isActive() == false;
        if ( bCannotEnter )
            return false;

        GameObject* pUnderRoot = pManager->findGameObjectByID( _pIsolation->getRootObjectID() );
        GameObject* pRoot =
            EditorPrefabIsolation::findInstance( *pManager, editor::getSubsystem<EditorWorkspaceSubsystem>(), prefabPath, selection.getPrimaryObject(), pUnderRoot );
        bool bSpawned{ false };
        if ( pRoot == nullptr )
        {
            const string path{ prefabPath };
            pRoot = EditorAssetCommands::spawnPrefab( pManager, path.c_str(), { pUnderRoot, nullptr, EditorSpawnUndo::Skip } );
            if ( pRoot == nullptr )
                return false;
            bSpawned = true;
        }
        _pIsolation->push( *pManager, prefabPath, *pRoot, bSpawned );
        selection.selectObject( pRoot );
        return true;
    }

    PrefabFrameExit PrefabEditorViewModel::exitFrame( AssetWriter& writer, Scene* pScene, EditorSelectionSubsystem& selection, bool bSaveToPrefab )
    {
        GameObjectManager*          pManager = PrefabEditorViewModelInternal::findManager( pScene );
        const PrefabIsolationFrame* pFrame   = _pIsolation->getFrame();
        if ( pManager == nullptr || pFrame == nullptr )
            return PrefabFrameExit::Failed;

        const PrefabIsolationFrame frame = *pFrame;
        GameObject*                pRoot = pManager->findGameObjectByID( frame._rootObjectID );

        // 저장하지 못하면(루트를 잃은 것도) 나가지 않는다. 나가면 편집한 프리팹 내용이 저장 없이 사라진다.
        if ( bSaveToPrefab && saveFrame( writer, pScene ) == false )
        {
            SW_LOG_ERROR_ID( "PrefabEditorPanel.PrefabWindowCouldNot", "Prefab window could not save '%#' - still editing it", frame._prefabPath.c_str() );
            return PrefabFrameExit::Failed;
        }
        if ( _pIsolation->getDepth() <= 1 )
            return PrefabFrameExit::DocumentStep;

        PrefabIsolationFrame popped;
        (void)_pIsolation->pop( pManager, popped );
        const bool bDiscardSpawnedRoot = popped._bSpawnedRoot == SW_TRUE && bSaveToPrefab == false && pRoot != nullptr;
        if ( bDiscardSpawnedRoot )
        {
            selection.selectObject( pRoot, SelectionMode::Remove );
            pManager->destroyGameObject( pRoot );
        }
        selection.selectObject( pManager->findGameObjectByID( _pIsolation->getRootObjectID() ) );
        return PrefabFrameExit::PoppedNested;
    }

    bool PrefabEditorViewModel::saveFrame( AssetWriter& writer, Scene* pScene )
    {
        GameObjectManager*          pManager = PrefabEditorViewModelInternal::findManager( pScene );
        const PrefabIsolationFrame* pFrame   = _pIsolation->getFrame();
        GameObject*                 pRoot    = ( pManager != nullptr && pFrame != nullptr ) ? pManager->findGameObjectByID( pFrame->_rootObjectID ) : nullptr;
        if ( pRoot == nullptr || EditorInspectorCommands::applyToPrefab( writer, pRoot, AssetID{ pFrame->_prefabPath } ) == false )
        {
            _status = SW_LOCKEY( "EdStatus", "PrefabSaveFailed" );
            return false;
        }
        _status = SW_LOCKEY( "EdStatus", "Saved" );
        return true;
    }

    void PrefabEditorViewModel::selectObject( Scene* pScene, EditorSelectionSubsystem& selection, const uint64 objectID ) const
    {
        GameObjectManager* pManager = PrefabEditorViewModelInternal::findManager( pScene );
        GameObject*        pObject  = pManager != nullptr ? pManager->findGameObjectByID( objectID ) : nullptr;
        if ( pObject != nullptr )
            selection.selectObject( pObject );
    }
} // namespace sw::editor
