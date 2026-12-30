#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/StreamingCellsViewModel.h"

#include "Dev/Tools/World/StreamingCellPreview.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSettings.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"
#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 게임 카메라 @p pCamera 에서 본 셀 @p cell 의 상태입니다. 카메라가 없으면 `NoCamera` 입니다. */
        StreamingCellPreviewState computeState( const StreamingCellGrid& grid, const SceneSettings& sceneSettings, const StreamingCellCoord& cell, const CameraComponent* pCamera )
        {
            if ( pCamera == nullptr )
                return StreamingCellPreviewState::NoCamera;
            const float32 distanceSquared = grid.computeCellDistanceSquared( cell, pCamera->getWorldPosition() );
            if ( StreamingCellGrid::isWithinRadius( distanceSquared, grid.getLoadingRadius() ) )
                return StreamingCellPreviewState::Load;
            return StreamingCellGrid::isWithinRadius( distanceSquared, grid.getLoadingRadius(), sceneSettings._unloadMargin ) ? StreamingCellPreviewState::Keep : StreamingCellPreviewState::Unload;
        }
    } // namespace

    StreamingCellsViewModel::StreamingCellsViewModel()
        : _pPreview{ sw::make_unique<StreamingCellPreview>() }
        , _previewSceneGeneration{ 0 }
        , _previewSerial{ 0 }
        , _gatheredViolationSerial{ 0 }
        , _gatheredViolationEditSerial{ 0 }
        , _rejectedCellSize{ 0.0f }
        , _rejectedLoadingRadius{ 0.0f }
        , _bHasPreview{ SW_FALSE }
        , _bLastFailed{ SW_FALSE }
        , _bGridRejected{ SW_FALSE }
        , _reservedFlag{ 0 }
    {
    }

    StreamingCellsViewModel::~StreamingCellsViewModel() = default;

    void StreamingCellsViewModel::gather( State& outState )
    {
        // 위반 줄의 오브젝트 이름 글은 (미리보기, 씬 편집) 번호가 같은 동안 그대로다 — 프레임마다 다시 만들지 않게 쥐었다가 돌려준다(이름을 고치거나 오브젝트를 지우면 편집 번호가 올라 다시 만든다). 위반 상태를 벗어나면 버린다.
        // 창 상태는 패널 멤버 하나다 — 이 모델의 `gather` 는 한 상태 객체에만 부른다.
        const EditorSceneSessionSubsystem* pSceneSession     = editor::EditorSubsystem::findSubsystem<EditorSceneSessionSubsystem>(); // 선택: 셸 없는 테스트 호스트에는 없다
        const uint32                       editSerial        = pSceneSession != nullptr ? pSceneSession->getSceneEditSerial() : 0;
        vector<State::CellViolationRow>    listKeptViolation = std::move( outState._listViolation );
        const bool                         bViolationCached  = _gatheredViolationSerial == _previewSerial && _gatheredViolationEditSerial == editSerial;
        _gatheredViolationSerial                             = 0;
        outState._listViolation.clear();
        outState._listCell.clear();
        outState._content          = StreamingCellsContent::NoActiveScene;
        outState._bLastSplitFailed = _bLastFailed;
        outState._bHasGameCamera   = SW_FALSE;

        Scene* pScene = editor::EditorSceneUtil::getActiveScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        const SceneSettings& sceneSettings = pScene->getSceneSettings();
        outState._cellSize                 = sceneSettings._cellGrid._cellSize;
        outState._loadingRadius            = sceneSettings._cellGrid._loadingRadius;
        outState._unloadMargin             = sceneSettings._unloadMargin;
        outState._maxCellLoadsPerFrame     = static_cast<uint32>( sceneSettings._maxCellLoadsPerFrame );
        if ( sceneSettings._bStreaming == false )
        {
            outState._content = StreamingCellsContent::NotStreaming;
            return;
        }
        // 쿠킹본으로 지은 씬은 이미 셀로 나뉘어 있고 문서로 쓰지 않는다 — 나눠 보지 않고 올라 있는 셀 수만 보인다.
        const SceneStreamingSubsystem::Grid& streaming = pScene->getObjectManager()->getSubsystem<SceneStreamingSubsystem>().getHostGrid();
        if ( streaming.isStreaming() )
        {
            outState._content         = StreamingCellsContent::CookedScene;
            outState._loadedCellCount = streaming.getLoadedCellCount();
            outState._cellCount       = streaming.getCellCount();
            return;
        }
        // 다른 씬의 결과는 그 씬의 오브젝트 id 라 버린다.
        if ( _bHasPreview != SW_FALSE && _previewSceneGeneration != editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration() )
        {
            *_pPreview   = StreamingCellPreview{};
            _bHasPreview = SW_FALSE;
        }
        if ( _bHasPreview == SW_FALSE )
        {
            outState._content = StreamingCellsContent::NoPreview;
            return;
        }

        const StreamingCellPreview& preview = *_pPreview;
        if ( preview._listViolation.empty() == false )
        {
            outState._content = StreamingCellsContent::Violations;
            if ( bViolationCached )
            {
                outState._listViolation = std::move( listKeptViolation );
            }
            else
            {
                outState._listViolation.reserve( preview._listViolation.size() );
                for ( const StreamingCellReference& violation : preview._listViolation )
                {
                    outState._listViolation.push_back( State::CellViolationRow{ findObjectName( *pScene, violation._fromObjectID ), findObjectName( *pScene, violation._toObjectID ) } );
                }
            }
            _gatheredViolationSerial     = _previewSerial;
            _gatheredViolationEditSerial = editSerial;
            return;
        }

        // 한 번 거절된 설정은 다시 만들어 보지 않는다 — `tryCreate` 는 부를 때마다 오류를 남겨 창이 열린 동안 프레임마다 로그가 쌓였다.
        const StreamingCellGridDef& gridDef       = sceneSettings._cellGrid;
        const bool                  bKnownInvalid = _bGridRejected != SW_FALSE && gridDef._cellSize == _rejectedCellSize && gridDef._loadingRadius == _rejectedLoadingRadius;
        StreamingCellGrid           grid;
        if ( bKnownInvalid || StreamingCellGrid::tryCreate( gridDef, grid ) == false )
        {
            _bGridRejected         = SW_TRUE;
            _rejectedCellSize      = gridDef._cellSize;
            _rejectedLoadingRadius = gridDef._loadingRadius;
            outState._content      = StreamingCellsContent::GridInvalid; // 미리보기가 섰다면 격자는 쓸 수 있었다 — 그 사이 설정을 고쳤다(오류는 로그에)
            return;
        }
        _bGridRejected                 = SW_FALSE;
        const CameraComponent* pCamera = pScene->getActiveGameCamera();
        outState._content              = StreamingCellsContent::Cells;
        outState._bHasGameCamera       = pCamera != nullptr ? SW_TRUE : SW_FALSE;
        outState._alwaysLoadedCount    = static_cast<uint32>( preview._listAlwaysLoadedID.size() );
        outState._listCell.reserve( preview._listCell.size() );
        for ( const StreamingCellPreview::Cell& cell : preview._listCell )
        {
            outState._listCell.push_back( State::CellRow{ cell._cell._x, cell._cell._z, static_cast<uint32>( cell._listObjectID.size() ),
                                                          computeState( grid, sceneSettings, cell._cell, pCamera ) } );
        }
    }

    bool StreamingCellsViewModel::refreshPreview()
    {
        *_pPreview                   = StreamingCellPreview{};
        _bHasPreview                 = SW_FALSE;
        Scene*          pScene       = editor::EditorSceneUtil::getActiveScene();
        SceneSubsystem& sceneManager = editor::EditorSubsystem::getSubsystem<SceneSubsystem>();
        if ( pScene == nullptr )
            return false; // 활성 씬이 없을 수 있다 — 패널이 빈 안내를 그린다
        const bool bSplit = StreamingCellPreview::rebuild( *pScene, *_pPreview );
        _bLastFailed      = bSplit ? SW_FALSE : SW_TRUE;
        if ( bSplit == false )
            return false;
        _previewSceneGeneration = sceneManager.getSceneGeneration();
        ++_previewSerial;
        _bHasPreview = SW_TRUE;
        return true;
    }

    void StreamingCellsViewModel::selectViolationObjects( uint32 rowIndex )
    {
        if ( _bHasPreview == SW_FALSE || rowIndex >= _pPreview->_listViolation.size() )
            return;
        const StreamingCellReference& violation = _pPreview->_listViolation[rowIndex];
        selectObjects( vector<uint64>{ violation._fromObjectID, violation._toObjectID } );
    }

    void StreamingCellsViewModel::selectCellObjects( uint32 rowIndex )
    {
        if ( _bHasPreview == SW_FALSE || rowIndex >= _pPreview->_listCell.size() )
            return;
        selectObjects( _pPreview->_listCell[rowIndex]._listObjectID );
    }

    void StreamingCellsViewModel::selectAlwaysLoadedObjects()
    {
        if ( _bHasPreview == SW_FALSE )
            return;
        selectObjects( _pPreview->_listAlwaysLoadedID );
    }

    void StreamingCellsViewModel::selectObjects( const vector<uint64>& listObjectID )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr )
            return;
        vector<GameObject*> listObject;
        editor::EditorSceneUtil::collectObjectsByID( *pManager, listObjectID, listObject );
        editor::EditorFocusUtil::getMainSceneSelection().selectObjects( listObject );
    }

    string StreamingCellsViewModel::findObjectName( const Scene& scene, uint64 objectID )
    {
        const GameObject* pObject = editor::EditorSceneUtil::findObjectInScene( &scene, objectID );
        return pObject != nullptr ? string( pObject->getName().c_str() ) : string( "?" );
    }
} // namespace sw::editor
