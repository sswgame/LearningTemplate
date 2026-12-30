#include "pch.h"

#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"

#include "Core/Container/span.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditorUndoHistorySubsystem.h"
#include "Editor/Base/Workspace/Undo/UndoStep.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 창 제목 끝의 에디터 이름입니다. */
        constexpr const utf8* kEditorName = "SW Editor";
        /** @brief 제목 조각 사이의 구분입니다(UTF-8 em dash). */
        constexpr string_view kWindowTitleSeparator = " \xE2\x80\x94 ";
        /** @brief 씬이 없을 때 씬 이름 위치에 쓰는 글입니다. */
        constexpr string_view kNoScene = "(no scene)";
        /** @brief 맡김 칸(`IModuleStateTable`)에 둘 세션 상태의 키입니다. */
        constexpr string_view kEditSessionStoreKey = "editor.session";
        /** @brief 맡긴 세션의 형식 판입니다. */
        constexpr FormatDesc kEditSessionFormat{ "EDSE", 1 };
    } // namespace

    span<const utf8* const> EditorSceneSessionSubsystem::getSubsystemDependencies() const
    {
        // 플레이 세션 — 초기화가 이어받는 씬 로드 요청은 정지 중일 때만 편집 씬의 기준이다(`onSceneLoadRequested`). 리로드 너머로 이어진 플레이면 그쪽이 먼저 서 있어야 안다.
        static constexpr const utf8* kArrDependency[] = { EditorSelectionSubsystem::kSubsystemName, EditorPlaySessionSubsystem::kSubsystemName };
        return kArrDependency;
    }

    EditorSceneSessionSubsystem::EditorSceneSessionSubsystem( EditorSelectionSubsystem& selection, const UndoBufferLimit& undoLimit )
        : _selection{ selection }
        , _observedSceneGeneration{ 0 }
        , _sceneFileRequestQueue{}
        , _pendingSceneActionPath{}
        , _sceneDocument{ undoLimit }
        , _requestedSceneBaseline{}
        , _sceneLoadRequestedSubscription{}
        , _prefabApplyWriter{ AssetWriteBaseline::Captured }
        , _sceneEditSerial{ 0 }
        , _pendingSceneAction{ EditorPendingSceneAction::None }
    {
    }

    SubsystemInitResult EditorSceneSessionSubsystem::initializeSubsystem()
    {
        SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>(); // 씬 없는 호스트(도구 · 테스트)는 열 씬도 없다
        if ( pSceneManager != nullptr )
        {
            _sceneLoadRequestedSubscription = pSceneManager->onSceneLoadRequested().add( SW_DELEGATE_METHOD( SceneLoadRequestedHandler, &EditorSceneSessionSubsystem::onSceneLoadRequested, this ) );
            // 에디터가 서기 전에 시작한 로드는 읽는 도중일 수 있다. 지금 재는 것이 에디터가 볼 수 있는 가장 이른 내용이다.
            pSceneManager->replayPendingLoadRequests( SW_DELEGATE_METHOD( SceneLoadRequestedHandler, &EditorSceneSessionSubsystem::onSceneLoadRequested, this ) );
        }
        return SubsystemInitResult::Succeeded;
    }

    void EditorSceneSessionSubsystem::resetToFreshEditor()
    {
        // 씬 세대 · 편집 번호는 활성 씬을 따라가는 값이라 둔다(낮추면 지켜보는 쪽이 바뀜을 놓친다).
        clearPendingSceneAction();
        markSceneSaved();
        _prefabApplyWriter = AssetWriter{ AssetWriteBaseline::Captured };
        _sceneFileRequestQueue.clear();
    }

    bool EditorSceneSessionSubsystem::applySceneGeneration( uint64 generation )
    {
        if ( generation == _observedSceneGeneration )
            return false;
        _observedSceneGeneration = generation;
        _selection.clearAll();
        _sceneDocument.getStack().clear(); // 플레이 중이면 맡긴 편집 씬의 내역 · 저장 지점은 그대로다(`CommandStack::isAtSavePoint`)
        return true;
    }

    void EditorSceneSessionSubsystem::onSceneLoadRequested( const string& scenePath, SceneLoadType /*type*/, const TaskFuture<SceneHandle>& /*future*/ )
    {
        if ( EditorPlaySessionSubsystem::getLiveState().isStopped() == false )
            return;
        // 뒤 요청이 앞 요청을 밀어낸다(`SceneSubsystem::loadSceneAsync`) — 마지막 것 하나만 든다.
        const optional<DiskPath> path = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( scenePath );
        if ( path.has_value() )
            _requestedSceneBaseline.emplace( *path );
        else
            _requestedSceneBaseline.reset();
    }

    optional<DiskPath> EditorSceneSessionSubsystem::findActiveSceneFile()
    {
        const Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
        if ( pScene == nullptr || pScene->getSourcePath().empty() )
            return nullopt;
        return editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( pScene->getSourcePath() );
    }

    void EditorSceneSessionSubsystem::captureWrittenScene()
    {
        const optional<DiskPath> path = findActiveSceneFile();
        if ( path.has_value() )
            _sceneDocument.getWriter().captureWritten( *path );
    }

    void EditorSceneSessionSubsystem::acceptOpenedScene()
    {
        const optional<DiskPath> path = findActiveSceneFile();
        if ( path.has_value() == false )
            return; // 빈 새 씬이다 — 도는 로드가 있으면 그 기준은 남긴다
        const bool bRequested = _requestedSceneBaseline.has_value() && _requestedSceneBaseline->getPath().isSamePath( *path );
        if ( bRequested )
            _sceneDocument.getWriter().acceptRead( *_requestedSceneBaseline );
        else
            restoreSceneBaseline( 0 ); // 요청 없이 활성이 된 씬(에디터가 서기 전에 열린 씬)이다
        if ( bRequested )
            _requestedSceneBaseline.reset();
    }

    uint64 EditorSceneSessionSubsystem::getSceneBaselineHash() const
    {
        const optional<DiskPath> path = findActiveSceneFile();
        return path.has_value() ? _sceneDocument.getWriter().getBaselineHash( *path ) : 0;
    }

    void EditorSceneSessionSubsystem::restoreSceneBaseline( uint64 storedHash )
    {
        const optional<DiskPath> path = findActiveSceneFile();
        if ( path.has_value() )
            _sceneDocument.getWriter().acceptRead( storedHash != 0 ? AssetReadBaseline{ *path, storedHash } : AssetReadBaseline{ *path } );
    }

    void EditorSceneSessionSubsystem::storeEditSession() const
    {
        // 선택 조회(②): 종료 경로라 호스트가 서비스 결합을 먼저 풀었을 수 있다. 그때는 다음 인스턴스가 이어받을 상태가 없다.
        IModuleStateTable* const pStore = editor::EditorSubsystem::findSubsystem<IModuleStateTable>();
        if ( pStore == nullptr )
            return;
        vector<uint64> listSelectedObjectID;
        for ( const GameObjectHandle& handle : _selection.getSelectedHandles() )
        {
            listSelectedObjectID.push_back( handle.value() );
        }
        // 이 세션이 아직 이 세대를 보지 못했으면 선택 · 표시는 옛 씬의 것이다 — 세대를 그대로 적어 다음 인스턴스가 버리게 한다.
        Archive archive;
        archive.writeFormatHeader( kEditSessionFormat );
        archive << _observedSceneGeneration << isSceneUnsaved() << getSceneBaselineHash();
        UndoStep::writeUndoArgument( archive, listSelectedObjectID );
        UndoStep::writeUndoArgument( archive, _selection.getSelectedAssets() );
        pStore->store( kEditSessionStoreKey, archive.releaseBytes() );
    }

    bool EditorSceneSessionSubsystem::restoreEditSession()
    {
        const uint64 generation  = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration();
        _observedSceneGeneration = generation;
        // 선택 조회(②): 맡김 칸이 없는 호스트(테스트 · 도구)는 이어받을 것이 없다.
        IModuleStateTable* const pStore = editor::EditorSubsystem::findSubsystem<IModuleStateTable>();
        vector<uint8>            bytes;
        if ( pStore == nullptr || pStore->take( kEditSessionStoreKey, bytes ) == false )
        {
            acceptOpenedScene(); // 앞 인스턴스가 없다 — 이미 열린 씬이면 지금 디스크부터 본다
            return false;
        }
        Archive        archive( bytes.data(), bytes.size() );
        uint64         storedGeneration{ 0 };
        bool           bSceneDirty{ false };
        uint64         sceneBaselineHash{ 0 };
        vector<uint64> listSelectedObjectID;
        vector<string> listSelectedAsset;
        const bool     bRead = archive.validateFormatHeader( kEditSessionFormat ).has_value() && ( archive >> storedGeneration >> bSceneDirty >> sceneBaselineHash ).isOk() &&
                               UndoStep::readUndoArgument( archive, listSelectedObjectID ) && UndoStep::readUndoArgument( archive, listSelectedAsset );
        if ( bRead == false || storedGeneration != generation )
        {
            acceptOpenedScene();
            return true; // 앞선 인스턴스는 있었다 — 씬이 바뀌었거나 형식이 달라 값만 버린다
        }
        restoreSceneBaseline( sceneBaselineHash ); // 지금 디스크로 다시 재면 리로드 사이의 바깥 쓰기를 다음 저장이 말없이 덮는다
        // 되찾은 스택은 저장 지점을 잇지 않는다(`CommandStack::load`) — 맡긴 미저장 표시로 다시 찍는다.
        if ( bSceneDirty )
            markSceneUnsaved();
        else
            markSceneSaved();
        vector<GameObject*> listObject;
        for ( const uint64 objectID : listSelectedObjectID )
        {
            if ( GameObject* pObject = editor::EditorSceneUtil::findGameObject( GameObjectHandle::fromValue( objectID ) ) )
                listObject.push_back( pObject );
        }
        if ( listObject.empty() == false )
            _selection.selectObjects( listObject, SelectionMode::Replace );
        if ( listSelectedAsset.empty() == false )
            _selection.selectAssets( listSelectedAsset, SelectionMode::Replace );
        SW_LOG_INFO_ID( "EditorSceneSessionSubsystem.ResumedEditSessionSelected", "Resumed the edit session: %# selected object(s), %#", static_cast<uint32>( listObject.size() ),
                        bSceneDirty ? "unsaved changes" : "no unsaved changes" );
        return true;
    }

    void EditorSceneSessionSubsystem::requestLoadScene( string_view path )
    {
        _sceneFileRequestQueue.push( SceneFileRequest{ string{ path }, EditorSceneFileRequestType::Open } );
    }

    void EditorSceneSessionSubsystem::requestSaveSceneAs( string_view absPath )
    {
        _sceneFileRequestQueue.push( SceneFileRequest{ string{ absPath }, EditorSceneFileRequestType::SaveAs } );
    }

    void EditorSceneSessionSubsystem::requestUnsavedSceneChoice( EditorUnsavedChoice choice )
    {
        _sceneFileRequestQueue.push( SceneFileRequest{ string{}, EditorSceneFileRequestType::UnsavedChoice, choice } );
    }

    bool EditorSceneSessionSubsystem::takeSceneFileRequests( vector<SceneFileRequest>& outListRequest )
    {
        return _sceneFileRequestQueue.takeAll( outListRequest );
    }

    void EditorSceneSessionSubsystem::setPendingSceneAction( EditorPendingSceneAction action, string_view loadPath )
    {
        _pendingSceneAction     = action;
        _pendingSceneActionPath = string{ loadPath };
    }

    void EditorSceneSessionSubsystem::clearPendingSceneAction()
    {
        _pendingSceneAction = EditorPendingSceneAction::None;
        _pendingSceneActionPath.clear();
    }

    void EditorSceneSessionSubsystem::notifySceneEdited()
    {
        if ( EditorPlaySessionSubsystem::getLiveState()._bSceneEditsHeld == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "EditorSceneSessionSubsystem.SceneEditedWhileScene", "The scene was edited while scene edits are held (a light probe bake) - the edit path did not ask EditorPlaySessionSubsystem::validateSceneEdit" );
            editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().recordSceneEditWhileHeld(); // 막혀 있으니 세션이 있다
        }
        ++_sceneEditSerial;
    }

    void EditorSceneSessionSubsystem::markSceneUnsaved()
    {
        notifySceneEdited();
        _sceneDocument.markUnsaved();
    }

    string EditorSceneSessionSubsystem::makeWindowTitle( string_view gameName, string_view scenePath, bool bDirty, const utf8* pPlayState )
    {
        // 경로의 마지막 조각(`/` · `\` 뒤)에서 씬 접미사를 제거한다.
        string_view       sceneName = PathUtil::getFileNamePart( scenePath );
        const string_view stem      = SceneDocument::kAssetType.findStem( sceneName, { AssetSuffixRole::CookSource } );
        if ( stem.empty() == false )
            sceneName = stem;

        string title;
        title.append( gameName );
        title.append( kWindowTitleSeparator );
        if ( sceneName.empty() )
            title.append( kNoScene );
        else
            title.append( sceneName );
        if ( bDirty )
            title.append( "*" );
        title.append( kWindowTitleSeparator );
        title.append( kEditorName );
        if ( StringUtil::isNullOrEmpty( pPlayState ) == false )
        {
            title.append( " (" );
            title.append( pPlayState );
            title.append( ")" );
        }
        return title;
    }

    bool EditorSceneSessionSubsystem::isDirtyWindowTitle( string_view title )
    {
        // `*` 는 씬 이름 바로 뒤, 에디터 이름 앞의 구분 앞에만 붙는다.
        string marker{ "*" };
        marker.append( kWindowTitleSeparator );
        marker.append( kEditorName );
        return title.find( string_view{ marker } ) != string_view::npos;
    }

    SW_EDITOR_SUBSYSTEM( EditorSceneSessionSubsystem, []( SubsystemCollection& scope )
    {
        // 도구 기본값은 셸이 서브시스템보다 먼저 이 범위에 건다 — 아직 활성 범위가 아니라 `editor::EditorSubsystem::getSubsystem` 으로는 찾지 못한다.
        EditorSelectionSubsystem&    selection    = EditorSubsystemRegistration::getOrCreate<EditorSelectionSubsystem>( scope );
        EditorSceneSessionSubsystem& sceneSession = scope.emplaceSubsystem<EditorSceneSessionSubsystem>( selection, EditorUndoHistorySubsystem::makeConfiguredLimit( scope.get<EditorToolDefaults>() ) );
        [[maybe_unused]] const bool  bStackBound  = scope.exposeMember( sceneSession, sceneSession.getSceneDocument().getStack() ); // `findSubsystem<CommandStack>()` 이 찾는다 — 주인과 함께 지워진다
        SW_ASSERT( bStackBound );
    } );
} // namespace sw::editor
