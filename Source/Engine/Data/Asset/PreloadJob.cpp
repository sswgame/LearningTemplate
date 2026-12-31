#include "pch.h"

#include "Engine/Data/Asset/PreloadJob.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"

namespace sw
{
    PreloadJob::PreloadJob( vector<string> listAssetPath, Priority priority, uint32 maxInFlight )
        : _listAssetPath{ std::move( listAssetPath ) }
        , _listRequest{}
        , _listPendingPin{}
        , _uniquePath{}
        , _state{ make_shared<State>() }
        , _nextIndex{ 0 }
        , _maxInFlight{ maxInFlight }
        , _priority{ priority }
    {
        SW_ASSERT( _maxInFlight >= 1 );
    }

    PreloadJob::~PreloadJob()
    {
        // 늦게 온 콜백이 공유 상태에 다시 붙들지 않게 막고, 붙든 것을 지금 놓는다.
        _state->_bCancelled = SW_TRUE;
        _state->_pPins.reset();
        _state->_pWeakPins.reset();
    }

    void PreloadJob::enablePinning( AssetManager& manager, uint64 budgetBytes )
    {
        SW_ASSERT( _nextIndex == 0 );
        _state->_pPinManager = &manager;
        _state->_pPins       = make_unique<AssetPinSet>( budgetBytes );
        _state->_pWeakPins   = make_unique<AssetPinSet>( budgetBytes );
        for ( const string& path : _listAssetPath )
        {
            string key;
            PathUtil::normalizePathInto( path, key );
            _uniquePath.insert( std::move( key ) );
        }
    }

    unique_ptr<AssetPinSet> PreloadJob::takeWeakPins()
    {
        return std::move( _state->_pWeakPins );
    }

    void PreloadJob::onAssetRead( State& state, string_view path, bool bSuccess )
    {
        state._inFlightCount = state._inFlightCount > 0 ? state._inFlightCount - 1 : 0;
        ++state._completedCount;
        if ( bSuccess == false )
            state._listFailed.emplace_back( path );
    }

    bool PreloadJob::tryRequestPin( const string& path )
    {
        State& state = *_state;
        // 고정하는 종류는 캐시의 로드가 곧 읽기다 — 큐로 바이트를 읽고 버린 뒤 캐시가 다시 읽지 않는다(언리얼 `FStreamableHandle` 이 로드한 객체를 핸들이 쥔다).
        AssetPin pin = state._pPinManager->getCacheRegistry().pinAsset( path );
        if ( pin._token == nullptr )
            return false;
        if ( pin._pLoad == nullptr )
        {
            ++state._completedCount; // 읽기는 그 종류의 다른 단계가 한다(머티리얼 초기화) — 있는지만 보고 지금 붙든다
            finishPin( path, std::move( pin ), true );
            return true;
        }
        ++state._inFlightCount;
        _listPendingPin.push_back( PendingPin{ path, std::move( pin ) } );
        return true;
    }

    void PreloadJob::finishPin( const string& path, AssetPin pin, bool bLoaded )
    {
        State& state = *_state;
        // 크기는 읽기와 같은 순서로 찾는다(파일을 열기만 한다) — 없으면 예전 큐 읽기도 실패했던 경로다.
        const optional<uint64> byteCount = bLoaded ? AssetIO::findAssetSize( AssetID{ path } ) : nullopt;
        if ( byteCount.has_value() == false )
        {
            state._listFailed.push_back( path );
            return;
        }
        AssetPinSet* const pPins = pin._bWeak ? state._pWeakPins.get() : state._pPins.get();
        if ( pPins != nullptr )                                            // 약한 쪽은 넘긴 뒤일 수 있다(`takeWeakPins`)
            (void)pPins->add( path, std::move( pin._token ), *byteCount ); // 예산보다 큰 것은 읽기만 한 것으로 남는다
    }

    void PreloadJob::appendReferencedPaths( const AssetLoadOperation& load )
    {
        vector<string> listPath;
        load.collectReferencedAssetPaths( listPath );
        for ( string& path : listPath )
        {
            string key;
            PathUtil::normalizePathInto( path, key );
            if ( _uniquePath.insert( std::move( key ) ).second )
                _listAssetPath.push_back( std::move( path ) );
        }
    }

    void PreloadJob::pollPendingPins()
    {
        State& state = *_state;
        for ( size_t index = 0; index < _listPendingPin.size(); )
        {
            PendingPin&          pending   = _listPendingPin[index];
            const AsyncLoadState loadState = pending._pin._pLoad->getState();
            if ( loadState == AsyncLoadState::Pending )
            {
                ++index;
                continue;
            }
            --state._inFlightCount;
            ++state._completedCount;
            if ( loadState == AsyncLoadState::Ready )
                appendReferencedPaths( *pending._pin._pLoad );
            finishPin( pending._path, std::move( pending._pin ), loadState == AsyncLoadState::Ready );
            VectorUtil::removeAtSwap( _listPendingPin, index );
        }
    }

    void PreloadJob::update( AssetStreamingQueueSubsystem& queue )
    {
        State& state = *_state;
        if ( state._bCancelled == SW_TRUE )
            return;
        pollPendingPins();
        // 한 번에 낼 수도 상한이다 — 곧바로 끝나는 고정(머티리얼)이 자리를 차지하지 않아도 한 프레임에 파일 열기를 몰지 않는다.
        for ( uint32 startedCount = 0; startedCount < _maxInFlight && _nextIndex < _listAssetPath.size() && state._inFlightCount < _maxInFlight; ++startedCount )
        {
            const string& path = _listAssetPath[_nextIndex++];
            if ( state._pPins != nullptr && tryRequestPin( path ) )
                continue;
            shared_ptr<State> shared = _state;
            // 바이트까지 읽는다(있는지만 보는 요청은 디스크 · 팩을 데우지 않는다). 바이트는 버린다 — 고정하지 않는 종류라 객체는 그 에셋을 쓰는 쪽이 만든다.
            const auto onDone = [shared]( string_view donePath, bool bSuccess, const vector<uint8>& )
            {
                onAssetRead( *shared, donePath, bSuccess );
            };
            ++state._inFlightCount;
            StreamingRequest request   = queue.requestAssetData( path, _priority, SW_DELEGATE_LAMBDA( OnStreamingDataCompleteDelegate, onDone ) );
            const bool       bAccepted = request.isValid();
            _listRequest.push_back( std::move( request ) );
            if ( bAccepted == false )
            {
                // 큐가 받지 않았다(빈 경로) — 실패로 센다. 콜백은 오지 않는다.
                --state._inFlightCount;
                ++state._completedCount;
                state._listFailed.push_back( path );
                SW_LOG_WARNING_ID( "PreloadJob.PreloadNotAcceptedStreaming", "Preload of '%#' was not accepted by the streaming queue", path );
            }
        }
    }

    float32 PreloadJob::getProgress() const
    {
        if ( _listAssetPath.empty() )
            return 1.0f;
        return static_cast<float32>( _state->_completedCount ) / static_cast<float32>( _listAssetPath.size() );
    }

    bool PreloadJob::isComplete() const
    {
        return _state->_completedCount >= _listAssetPath.size();
    }

    AssetPinSet::AssetPinSet( uint64 budgetBytes )
        : _mapEntry{}
        , _keyScratch{}
        , _budgetBytes{ budgetBytes }
        , _pinnedBytes{ 0 }
    {
    }

    AssetPinSet::~AssetPinSet() = default;

    bool AssetPinSet::add( string_view path, shared_ptr<const void> pin, uint64 costBytes )
    {
        if ( pin == nullptr )
            return false;
        PathUtil::normalizePathInto( path, _keyScratch );
        if ( _mapEntry.touch( _keyScratch ) != nullptr )
            return true;
        if ( costBytes > _budgetBytes )
        {
            SW_LOG_WARNING_ID( "AssetPinSet.AssetBytesLargerPin", "Asset '%#' (%# bytes) is larger than the pin budget (%# bytes) - it is not pinned", path, costBytes, _budgetBytes );
            return false;
        }
        Entry entry{};
        entry._pin       = std::move( pin );
        entry._costBytes = costBytes;
        _mapEntry.insertOrAssign( _keyScratch, std::move( entry ) );
        _pinnedBytes += costBytes;
        evictOverBudget();
        return true;
    }

    void AssetPinSet::touch( string_view path )
    {
        PathUtil::normalizePathInto( path, _keyScratch );
        (void)_mapEntry.touch( _keyScratch ); // 붙들지 않은 경로면 할 일이 없다
    }

    bool AssetPinSet::remove( string_view path )
    {
        PathUtil::normalizePathInto( path, _keyScratch );
        const Entry* pEntry = _mapEntry.find( _keyScratch );
        if ( pEntry == nullptr )
            return false;
        _pinnedBytes -= pEntry->_costBytes;
        return _mapEntry.erase( _keyScratch );
    }

    void AssetPinSet::clear()
    {
        _mapEntry.clear();
        _pinnedBytes = 0;
    }

    void AssetPinSet::evictOverBudget()
    {
        while ( _pinnedBytes > _budgetBytes )
        {
            // 방금 넣은 것(가장 최근) 혼자서는 예산 안이다(`add` 가 거른다) — 넘쳤으면 그 앞에 놓을 것이 반드시 있다.
            SW_ASSERT( _mapEntry.size() > 1 );
            const auto oldest = _mapEntry.begin();
            _pinnedBytes -= oldest->_value._costBytes;
            (void)_mapEntry.erase( oldest );
        }
    }
} // namespace sw
