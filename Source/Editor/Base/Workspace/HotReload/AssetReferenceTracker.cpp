#include "pch.h"

#include "Editor/Base/Workspace/HotReload/AssetReferenceTracker.h"

#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Task/TaskSubsystem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Engine/Data/Content/AssetPaths.h"

namespace sw::editor
{
    AssetReferenceTracker::AssetReferenceTracker()
        : _index{}
        , _job{}
        , _changeJob{}
        , _scanSerial{ 0 }
        , _changeSerial{ 0 }
        , _bScanRequested{ SW_FALSE }
        , _bScanInFlight{ SW_FALSE }
        , _bChangeInFlight{ SW_FALSE }
        , _bDiscardChange{ SW_FALSE }
        , _reservedFlags{ 0 }
    {
    }

    void AssetReferenceTracker::update( uint64 contentChangeSerial, AssetHotReloadSubsystem& changeSource )
    {
        EditorAssetIndexData data{};
        const AsyncLoadState poll = _job.take( data );
        if ( poll == AsyncLoadState::Ready )
        {
            SW_LOG_INFO_ID( "AssetReferenceTracker.ReferenceIndexReady", "Asset index ready: %# file(s), %# text asset(s), %# referenced target(s) in %# ms", data._mapEntry.size(), data._scannedFileCount,
                            data._mapReferrer.size(), data._scanTime.toMilliseconds() );
            _index.assign( std::move( data ) );
            _bScanInFlight = SW_FALSE;
        }
        // 바뀐 파일은 워커가 읽었다 — 여기서는 읽은 줄을 넣기만 한다(파일을 열지 않는다).
        vector<EditorAssetIndexChange> listChange;
        const AsyncLoadState           changePoll = _changeJob.take( listChange );
        if ( changePoll == AsyncLoadState::Ready && _bDiscardChange == SW_FALSE )
        {
            _index.applyReadChanges( std::move( listChange ) );
            _scanSerial = _changeSerial;
        }
        if ( changePoll != AsyncLoadState::Pending )
        {
            _bChangeInFlight = SW_FALSE; // 결과 없이 끝났으면(Idle) 번호가 앞서 있어 아래에서 전체를 다시 스캔한다
            _bDiscardChange  = SW_FALSE;
        }
        // 스캔하는 동안 바뀐 것은 스캔이 끝난 뒤 번호가 달라지므로 다시 스캔한다. 저장이 몰려도 스캔 · 읽기는 하나씩 실행한다.
        if ( poll == AsyncLoadState::Pending || changePoll == AsyncLoadState::Pending )
            return;
        if ( _bScanRequested == SW_TRUE && contentChangeSerial == _scanSerial )
            return;
        // 색인이 있고 스캔이 돌지 않으면 바뀐 파일만 워커가 다시 읽는다. 목록은 여기서만 꺼낸다 — 스캔이 도는 동안은 쌓아 두었다가 끝난 뒤 쓴다.
        if ( _index.isReady() && _bScanInFlight == SW_FALSE )
        {
            vector<string> listChangedPath;
            if ( changeSource.takeChangedPaths( listChangedPath ) )
            {
                vector<EditorAssetIndexChangeRequest> listRequest;
                _index.makeChangeRequests( listChangedPath, listRequest );
                _changeSerial    = contentChangeSerial;
                _bChangeInFlight = SW_TRUE;
                _changeJob.start<&EditorAssetIndexChangeInput::read>( "EditorAssetIndexChange", EditorAssetIndexChangeInput{ editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath(), std::move( listRequest ) } );
                return;
            }
        }
        requestScan( contentChangeSerial, changeSource );
    }

    void AssetReferenceTracker::refreshFile( string_view assetID )
    {
        if ( _index.isReady() )
            _index.applyChanges( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath(), { string( assetID ) } );
    }

    void AssetReferenceTracker::restartPendingScan( uint64 contentChangeSerial, AssetHotReloadSubsystem& changeSource )
    {
        // 대기 여부를 따로 읽지 않고 꺼내 본다 — 막 끝난 낡은 결과는 여기서 버려지고, 아직 도는 스캔은 새 요청이 그 세대를 버린다.
        // 도는 바뀐 파일 읽기도 이동 앞의 디스크를 읽었을 수 있다 — 같이 버리고 새 스캔이 담는다.
        EditorAssetIndexData staleData{};
        if ( _job.take( staleData ) != AsyncLoadState::Idle || _bChangeInFlight )
            requestScan( contentChangeSerial, changeSource );
    }

    bool AssetReferenceTracker::isCurrent( uint64 contentChangeSerial ) const
    {
        const bool bNoScanSinceChange = _bScanInFlight == SW_FALSE && _bChangeInFlight == SW_FALSE && _scanSerial == contentChangeSerial;
        return _index.isReady() && bNoScanSinceChange;
    }

    void AssetReferenceTracker::requestScan( uint64 contentChangeSerial, AssetHotReloadSubsystem& changeSource )
    {
        if ( _bChangeInFlight )
            _bDiscardChange = SW_TRUE; // 이 스캔이 그 읽기의 몫까지 담는다
        _scanSerial     = contentChangeSerial;
        _bScanRequested = SW_TRUE;
        _bScanInFlight  = SW_TRUE;
        // 이 스캔이 지금까지의 변경을 모두 담는다 — 그 뒤에 오는 변경만 기억한다.
        changeSource.discardChangedPaths();
        // 워커는 에디터 범위를 찾지 않는다 — 여기서 찾아 넘긴다. 작업 관리자는 엔진 기동이 늘 올리므로 없으면 버그다.
        _job.start<&EditorAssetIndexScanInput::scan>( "EditorAssetIndexScan", EditorAssetIndexScanInput{ editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath(), &editor::EditorSubsystem::getSubsystem<TaskSubsystem>() } );
    }
} // namespace sw::editor
