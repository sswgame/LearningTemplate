#include "pch.h"

#include "DevTools/AssetReload/ContentFolderWatchService.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "DevTools/FileWatch/FileWatchService.h"

#include "Engine/Content/AssetPaths.h"
#include "Engine/Foundation/EngineSubsystems.h"

namespace sw
{
    /** @struct ContentFolderWatchService::Watch @brief 감시 하나 — 디스크 폴더마다의 구독, 알릴 델리게이트, 이번 프레임에 바뀌었는지입니다. */
    struct ContentFolderWatchService::Watch
    {
        uint64               _id{ 0 };
        vector<Subscription> _listMatch{};
        ChangedDelegate      _onChanged{};
        bool                 _bChanged{ SW_FALSE };

        void onFileChanged( const vector<FileChangeEvent>& /*listEvent*/ ) { _bChanged = SW_TRUE; } // 확장자는 감시 창구가 거른다 — 바뀌었다는 사실만 쓴다
    };

    ContentFolderWatchService::ContentFolderWatchService( FileWatchService& fileWatch )
        : _fileWatch{ fileWatch }
        , _listWatch{}
        , _watchIDAllocator{}
        , _bInBroadcast{ SW_FALSE }
    {
    }

    ContentFolderWatchService::~ContentFolderWatchService() = default;

    Subscription ContentFolderWatchService::watchAssetFolder( string_view folderID, const vector<string>& listExtension, const ChangedDelegate& onChanged )
    {
        vector<DiskPath> listDiskFolder;
        engine::getSubsystem<AssetPaths>().collectLooseFolders( folderID, listDiskFolder );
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
        return _subscriptions.issue( id );
    }

    void ContentFolderWatchService::update()
    {
        // 알림 안에서 구독을 놓거나(지금 감시 · 다른 감시) 새로 걸어도 된다. 풀린 감시는 표시만 하고 다 돈 뒤 지운다 —
        // 그 자리에서 지우면 부르는 중인 델리게이트가 사라지고 뒤 감시가 한 칸 당겨져 건너뛴다. 새 감시는 끝에 붙고 인덱스로 돌아 함께 본다.
        _bInBroadcast = SW_TRUE;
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

    void ContentFolderWatchService::releaseWatch( uint64 id )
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
            _listWatch.erase( _listWatch.begin() + static_cast<ptrdiff_t>( index ) );
            return;
        }
    }
} // namespace sw
