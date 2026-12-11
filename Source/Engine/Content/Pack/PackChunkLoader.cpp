#include "pch.h"

#include "Engine/Content/Pack/PackChunkLoader.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Time/IClock.h"

#include "Engine/Content/Pack/PackChunkManifest.h"
#include "Engine/Content/Pack/PackManager.h"

#include "Foundation/File/IContentFileSource.h"

#if defined( SW_PLATFORM_WEB )
    #include "Engine/Content/Pack/Web/WebPackChunkSource.h"
#endif

namespace sw
{
    unique_ptr<IPackChunkSource> IPackChunkSource::createPlatformSource()
    {
#if defined( SW_PLATFORM_WEB )
        return makeWebPackChunkSource();
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        return nullptr; // 데스크톱 · Android 는 패키지가 모든 청크를 팩 폴더에 싣는다
#else
    #error "Unsupported platform"
#endif
    }

    PackChunkLoader::PackChunkLoader( PackManager& packs, unique_ptr<IPackChunkSource> pSource, const IClock& clock )
        : _packs{ packs }
        , _pSource{ std::move( pSource ) }
        , _clock{ clock }
        , _pShared{ make_shared<SharedState>() }
    {
    }

    AsyncLoadState PackChunkLoader::prepareScene( string_view sceneID, vector<string>& outListToMount )
    {
        vector<PackChunkPackFile> listPack;
        if ( _packs.getChunkManifest().appendScenePackFiles( sceneID, listPack ) == false )
            return AsyncLoadState::Failed;
        if ( listPack.empty() )
            return AsyncLoadState::Ready;

        const AbsolutePath&                          packsFolder = _packs.getPacksFolder();
        const MonotonicNanoseconds                   now         = _clock.now();
        vector<std::pair<PackChunkPackFile, uint32>> listToFetch; // 팩 · 받기 번호
        bool                                         bAllMounted = true;
        bool                                         bFailed     = false;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _pShared->_mutex };
            for ( const PackChunkPackFile& pack : listPack )
            {
                const string& packName = pack._fileName;
                PackEntry&    entry    = _pShared->_mapEntry[packName];
                if ( entry._state == FileState::Fetching && now >= entry._fetchDeadline )
                {
                    SW_LOG_ERROR_ID( "PackChunkLoader.FetchTimedOut", "Scene '%#' needs pack '%#' but fetch %# of %# did not finish in time", sceneID, packName, entry._fetchCount, kMaxFetchCount );
                    entry._state = FileState::Failed;
                }
                if ( entry._state == FileState::Unknown )
                {
                    if ( IContentFileSource::getCurrent().isFile( _packs.makePackPath( packName ) ) )
                    {
                        entry._state = FileState::Local;
                    }
                    else if ( _pSource == nullptr )
                    {
                        SW_LOG_ERROR_ID( "PackChunkLoader.PackMissing", "Scene '%#' needs pack '%#' but it is not in %# - the package left out a chunk", sceneID, packName, packsFolder.str() );
                        entry._state = FileState::Failed;
                    }
                    else if ( entry._fetchCount >= kMaxFetchCount )
                    {
                        SW_LOG_ERROR_ID( "PackChunkLoader.FetchGaveUp", "Scene '%#' needs pack '%#' but all %# fetches failed", sceneID, packName, kMaxFetchCount );
                        entry._state = FileState::Failed;
                    }
                    else if ( now >= entry._retryAt )
                    {
                        entry._state         = FileState::Fetching;
                        entry._fetchDeadline = now + kFetchTimeout;
                        ++entry._fetchCount;
                        listToFetch.emplace_back( pack, entry._fetchCount );
                    }
                }
                if ( entry._state == FileState::Local )
                {
                    entry._state = FileState::MountQueued;
                    outListToMount.push_back( packName );
                }
                bAllMounted = bAllMounted && entry._state == FileState::Mounted;
                if ( entry._state == FileState::Failed )
                {
                    // 이번 요청에 진 것을 알렸다. 다음 요청은 간격이 지난 뒤 다시 받는다(끊긴 망이 돌아오면 그 씬을 열 수 있다).
                    bFailed        = true;
                    entry._state   = FileState::Unknown;
                    entry._retryAt = now + kRetryDelay * static_cast<int64>( entry._fetchCount );
                }
            }
        }
        // 받기는 잠금 밖에서 건다 — 받기가 콜백을 바로 부를 수 있다.
        for ( const auto& [pack, fetchNumber] : listToFetch )
        {
            const shared_ptr<SharedState> pShared = _pShared;
            _pSource->fetch( pack, _packs.makePackPath( pack._fileName ), SW_DELEGATE_LAMBDA( PackChunkFetchDoneDelegate, [pShared, packName = pack._fileName, fetchNumber = fetchNumber]( bool bFetched )
            {
                ScopedLock<mutex> lock{ pShared->_mutex };
                PackEntry&        entry = pShared->_mapEntry[packName];
                if ( entry._state == FileState::Fetching && entry._fetchCount == fetchNumber )
                    entry._state = bFetched ? FileState::Local : FileState::Failed;
            } ) );
        }
        if ( bFailed )
            return AsyncLoadState::Failed;
        return bAllMounted ? AsyncLoadState::Ready : AsyncLoadState::Pending;
    }

    void PackChunkLoader::mountPacks( const vector<string>& listPackFileName )
    {
        for ( const string& packName : listPackFileName )
        {
            // 서명 채널은 청크 목록의 색인 요약으로 연다(`PackManager::mountChunkPack`).
            const bool bMounted = _packs.mountChunkPack( packName );
            if ( bMounted == false )
                SW_LOG_ERROR_ID( "PackChunkLoader.MountFailed", "Chunk pack '%#' could not be mounted - the scenes that need it cannot open", _packs.makePackPath( packName ).str() );
            ScopedLock<mutex> lock{ _pShared->_mutex };
            _pShared->_mapEntry[packName]._state = bMounted ? FileState::Mounted : FileState::Failed;
        }
    }
} // namespace sw
