#include "pch.h"

#include "Dev/Tools/AssetReload/ContentFolderWatcher.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Dev/Tools/FileWatch/FileChangeWatcher.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/IAssetTypeSource.h"

namespace sw
{
    /** @struct ContentFolderWatcher::Watch @brief 감시 하나 — 디스크 폴더마다의 구독, 알릴 델리게이트, 이번 프레임에 바뀌었는지입니다. */
    struct ContentFolderWatcher::Watch
    {
        uint64               _id{ 0 };
        vector<Subscription> _listMatch{};
        ChangedDelegate      _onChanged{};
        bool                 _bChanged{ SW_FALSE };

        void onFileChanged( const vector<FileChangeEvent>& /*listEvent*/ ) { _bChanged = SW_TRUE; } // 확장자는 감시 창구가 거른다 — 바뀌었다는 사실만 쓴다
    };

    ContentFolderWatcher::ContentFolderWatcher( FileChangeWatcher& fileWatch )
        : _fileWatch{ fileWatch }
        , _listWatch{}
        , _watchIDAllocator{}
        , _bTypeSourceArmed{ SW_FALSE }
        , _bInBroadcast{ SW_FALSE }
    {
    }

    ContentFolderWatcher::~ContentFolderWatcher() = default;

    Subscription ContentFolderWatcher::watchAssetFolder( string_view folderID, const vector<string>& listExtension, const ChangedDelegate& onChanged )
    {
        vector<DiskPath> listDiskFolder;
        engine::EngineScopeUtil::getSubsystem<AssetPaths>().collectLooseFolders( folderID, listDiskFolder );
        if ( listDiskFolder.empty() )
        {
            SW_LOG_INFO_ID( "ContentFolderWatch.NotDiskLooseFiles", "'%#' is not on disk as loose files (packed data) - it is not watched", folderID );
            return {};
        }
        unique_ptr<Watch> watch = make_unique<Watch>();
        for ( const DiskPath& diskFolder : listDiskFolder )
        {
            Subscription match = _fileWatch.watch( diskFolder, ScanDepth::Recursive, listExtension, SW_DELEGATE_METHOD( FileChangeDelegate, &Watch::onFileChanged, watch.get() ) );
            if ( match.isActive() == false )
                return {}; // 감시 창구가 이유를 남겼다
            watch->_listMatch.push_back( std::move( match ) );
        }
        watch->_id        = _watchIDAllocator.allocate();
        watch->_onChanged = onChanged;
        const uint64 id   = watch->_id;
        _listWatch.push_back( std::move( watch ) );
        return _subscriptionTarget.makeSubscription( id );
    }

    void ContentFolderWatcher::update()
    {
        // 팩 매니페스트 종류 칸은 기동 중에 매니페스트 감시를 건다. 그때 이 창구 · 경로 표가 아직 서지 않았으면 감시가 걸리지 않고 남는다.
        // 창구가 도는 첫 프레임(게임 스레드)에 칸이 감시를 다시 걸게 한다 — 칸이 없는 호스트(도구)는 할 일이 없다.
        if ( _bTypeSourceArmed == SW_FALSE )
        {
            _bTypeSourceArmed = SW_TRUE;
            if ( IAssetTypeSource* const pTypes = engine::EngineScopeUtil::findSubsystem<IAssetTypeSource>() )
                pTypes->invalidate();
        }
        // 알림 안에서 구독을 놓거나(지금 감시 · 다른 감시) 새로 걸어도 된다. 풀린 감시는 표시만 하고 다 돈 뒤 지운다 —
        // 그 자리에서 지우면 부르는 중인 델리게이트가 사라지고 뒤 감시가 한 칸 당겨져 건너뛴다. 새 감시는 끝에 붙고 인덱스로 돌아 함께 본다.
        _bInBroadcast = SW_TRUE;
        // NOLINTNEXTLINE(modernize-loop-convert): 알림 안에서 새 감시가 끝에 붙을 수 있어 인덱스로 돈다(위 주석) — 범위 for 는 반복자가 무효가 된다
        for ( size_t index = 0; index < _listWatch.size(); ++index )
        {
            Watch& watch = *_listWatch[index];
            if ( watch._id == 0 || watch._bChanged == false )
                continue;
            watch._bChanged = SW_FALSE;
            if ( watch._onChanged.isBound() )
                watch._onChanged();
        }
        _bInBroadcast = SW_FALSE;
        (void)VectorUtil::removeIf( _listWatch, []( const unique_ptr<Watch>& pWatch )
        { return pWatch->_id == 0; } );
    }

    void ContentFolderWatcher::releaseWatch( uint64 id )
    {
        for ( size_t index = 0; index < _listWatch.size(); ++index )
        {
            if ( _listWatch[index]->_id != id )
                continue;
            if ( _bInBroadcast )
            {
                _listWatch[index]->_id = 0; // `update` 가 다 돈 뒤 지운다
                return;
            }
            VectorUtil::removeAt( _listWatch, index );
            return;
        }
    }
} // namespace sw
