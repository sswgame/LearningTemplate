#include "pch.h"

#include "Engine/Audio/Asset/AudioClipData.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Audio/Asset/AudioPCM.h"
#include "Engine/Audio/Asset/AudioStreamSource.h"
#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioChannelLayout.h"
#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/Graph/AudioGraph.h"
#include "Engine/Audio/Graph/AudioGraphDef.h"
#include "Engine/Audio/Mix/AudioDownmix.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"

namespace sw
{
    SW_ASSET_TYPE( Audio, AudioClipData::kAssetType );

    namespace
    {
        struct AudioClipDataInternal
        {
            static constexpr float32 kPCM8Bias   = 128.0f;        ///< 부호 없는 8 비트 표본의 가운데 값
            static constexpr float32 kPCM32Scale = 2147483648.0f; ///< 2 의 31 제곱

            /** @brief 리틀 엔디언 정수 샘플 하나를 [-1, 1] float 로 읽습니다. */
            static float32 readIntegerSample( const uint8* pSample, uint32 bytesPerSample )
            {
                switch ( bytesPerSample )
                {
                    case 1:
                    {
                        return ( static_cast<float32>( pSample[0] ) - kPCM8Bias ) / kPCM8Bias;
                    }
                    case 2:
                    {
                        return AudioPCM::readSampleInt16( pSample );
                    }
                    case 3:
                    {
                        // 24 비트를 32 비트 위쪽에 올려 부호를 살린다.
                        const int32 decodedSample = static_cast<int32>( ( static_cast<uint32>( pSample[0] ) << 8 ) | ( static_cast<uint32>( pSample[1] ) << 16 ) |
                                                                        ( static_cast<uint32>( pSample[2] ) << 24 ) );
                        return static_cast<float32>( decodedSample ) / kPCM32Scale;
                    }
                    case 4:
                    {
                        const int32 decodedSample = static_cast<int32>( static_cast<uint32>( pSample[0] ) | ( static_cast<uint32>( pSample[1] ) << 8 ) |
                                                                        ( static_cast<uint32>( pSample[2] ) << 16 ) | ( static_cast<uint32>( pSample[3] ) << 24 ) );
                        return static_cast<float32>( decodedSample ) / kPCM32Scale;
                    }
                    default:
                    {
                        return 0.0f;
                    }
                }
            }

            /** @brief 리틀 엔디언 float32 샘플 하나를 읽습니다. */
            static float32 readFloatSample( const uint8* pSample )
            {
                float32 value = 0.0f;
                Memory::copy( &value, pSample, sizeof( value ) );
                return value;
            }
        };
    } // namespace

    bool AudioClipData::convertPCM( const AudioPCM& pcm, AudioClipData& outClip )
    {
        const uint32 bytesPerSample        = pcm._bitsPerSample / 8u;
        const bool   bUnsupportedPCMLayout = pcm._channelCount == 0 || pcm._sampleRate == 0 || bytesPerSample == 0 || bytesPerSample > 4;
        if ( bUnsupportedPCMLayout )
            return false;
        if ( pcm._bFloat == SW_TRUE && bytesPerSample != 4 )
            return false;
        // 대체 디코더 · WAV 도 같은 상한을 지난다. 넘는 PCM 의 프레임 수를 uint32 로 자르면 짧은 소리로 조용히 바뀐다.
        if ( AudioPCM::kDecodeLimits.allowsByteCount( pcm._listData.size() ) == false )
            return false;

        const uint32 sourceChannelCount = pcm._channelCount;
        const uint32 frameBytes         = sourceChannelCount * bytesPerSample;
        const uint32 frameCount         = static_cast<uint32>( pcm._listData.size() / frameBytes );
        const uint32 targetChannelCount = sourceChannelCount >= AudioChannelLayoutInfo::kStereoChannelCount ? AudioChannelLayoutInfo::kStereoChannelCount : 1u;

        // 3 채널 이상은 채널 마스크의 배치로 명시 다운믹스한다(센터 대사와 서라운드가 사라지지 않는다). 배치를 모르면 오류다.
        const bool   bDownmix = sourceChannelCount > AudioChannelLayoutInfo::kStereoChannelCount;
        AudioDownmix downmix;
        if ( bDownmix && AudioDownmix::tryMakeForWaveMask( sourceChannelCount, pcm._channelMask, downmix ) == false )
            return false;

        AudioClipData clip;
        clip._sampleRate   = pcm._sampleRate;
        clip._channelCount = static_cast<uint16>( targetChannelCount );
        clip._frameCount   = frameCount;
        clip._listSample.resize( static_cast<size_t>( frameCount ) * targetChannelCount );

        float32      arrSourceFrame[AudioDownmix::kMaxSourceChannelCount]{};
        const uint8* pFrame = pcm._listData.data();
        for ( uint32 frameIndex = 0; frameIndex < frameCount; ++frameIndex )
        {
            const uint32 readChannelCount = bDownmix ? sourceChannelCount : targetChannelCount;
            for ( uint32 channelIndex = 0; channelIndex < readChannelCount; ++channelIndex )
            {
                const uint8* pSample         = pFrame + static_cast<size_t>( channelIndex ) * bytesPerSample;
                arrSourceFrame[channelIndex] = pcm._bFloat == SW_TRUE ? AudioClipDataInternal::readFloatSample( pSample ) : AudioClipDataInternal::readIntegerSample( pSample, bytesPerSample );
            }
            float32* pTarget = clip._listSample.data() + static_cast<size_t>( frameIndex ) * targetChannelCount;
            if ( bDownmix )
            {
                downmix.apply( arrSourceFrame, pTarget[0], pTarget[1] );
            }
            else
            {
                for ( uint32 channelIndex = 0; channelIndex < targetChannelCount; ++channelIndex )
                {
                    pTarget[channelIndex] = arrSourceFrame[channelIndex];
                }
            }
            pFrame += frameBytes;
        }
        outClip = std::move( clip );
        return true;
    }

    void AudioClipData::copyMonoSamples( vector<float32>& outListSample ) const
    {
        outListSample.assign( _frameCount, 0.0f );
        if ( _channelCount == 0 || _listSample.empty() )
            return;
        const float32 scale = 1.0f / static_cast<float32>( _channelCount );
        for ( uint32 frameIndex = 0; frameIndex < _frameCount; ++frameIndex )
        {
            float32 sum = 0.0f;
            for ( uint32 channelIndex = 0; channelIndex < _channelCount; ++channelIndex )
            {
                sum += _listSample[static_cast<size_t>( frameIndex ) * _channelCount + channelIndex];
            }
            outListSample[frameIndex] = sum * scale;
        }
    }

    size_t AudioClipData::getByteCount() const
    {
        size_t byteCount = _listSample.size() * sizeof( float32 );
        if ( _pStream != nullptr )
            byteCount += _pStream->getByteCount();
        if ( _pGraph != nullptr )
        {
            for ( const AudioGraph::Node& node : _pGraph->getNodes() )
            {
                byteCount += node._listSourceSample.size() * sizeof( float32 );
            }
        }
        return byteCount;
    }

    AudioClipCache::AudioClipCache()
        : _mapPathToEntry{}
        , _mapPreloadBytes{}
        , _pFallbackDecoder{ nullptr }
        , _streamMin{ kDefaultStreamMinSeconds }
        , _budgetBytes{ 0 }
        , _cachedBytes{ 0 }
        , _mutex{}
        , _bSubmittedDecode{ SW_FALSE }
    {
    }

    AudioClipCache::~AudioClipCache()
    {
        // 띄운 디코드 태스크가 끝나기 전에 지워지면 태스크가 해제된 맵 · 뮤텍스에 쓴다. 디코드는 에셋 로드 단계에 들어 있으므로(프레임 경계 대기 `finishPendingAssetJobs` 도 본다)
        // 그 단계를 기다린다. 태스크는 엔진 서비스가 묶여 있을 때만 띄우므로, 묶여 있지 않으면 띄운 적이 없다.
        bool bSubmittedDecode = false;
        {
            scoped_lock<mutex> lock{ _mutex };
            bSubmittedDecode = _bSubmittedDecode == SW_TRUE;
        }
        if ( bSubmittedDecode == false )
            return;
        AssetManager* const pAssetManager = engine::EngineScopeUtil::findSubsystem<AssetManager>();
        if ( pAssetManager == nullptr )
        {
            SW_LOG_ERROR_ID( "AudioClipCache.AudioClipCacheDestroyedAfterAsset", "AudioClipCache destroyed after the asset manager - its decode tasks cannot be waited on" );
            return;
        }
        pAssetManager->getLoadJobGroup().waitLoadTasks( "AudioClipCache::~AudioClipCache" );
    }

    shared_ptr<const AudioClipData> AudioClipCache::findClip( const hashed_string& path ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        const Entry*       pEntry = _mapPathToEntry.touch( path );
        if ( pEntry == nullptr || pEntry->_status != AsyncLoadState::Ready )
            return nullptr;
        return pEntry->_pClip;
    }

    optional<AsyncLoadState> AudioClipCache::findLoadState( const hashed_string& path ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        const Entry*       pEntry = _mapPathToEntry.touch( path ); // 클립을 기다리는 보이스가 블록마다 묻는다 — 기다리는 동안 LRU 맨 끝으로 밀려 빠지지 않는다
        if ( pEntry == nullptr )
            return nullopt;
        return pEntry->_status;
    }

    void AudioClipCache::requestClip( const hashed_string& path )
    {
        if ( path.empty() )
            return;
        const ScopedMemoryTag memoryScope{ kMemoryTag }; // 띄우는 디코드 태스크도 이 태그를 잇는다
        {
            scoped_lock<mutex> lock{ _mutex };
            // 있던 엔트리는 다시 띄우지 않는다. 실패한 것만 `kFailedRetryDelay` 가 지난 뒤 다시 읽는다(파일이 바뀌면 `reloadClip` 이 바로 읽는다).
            const Entry* pEntry = _mapPathToEntry.touch( path );
            if ( pEntry != nullptr )
            {
                const bool bRetry = pEntry->_status == AsyncLoadState::Failed && MonotonicClock::now() >= pEntry->_retryAt;
                if ( bRetry == false )
                    return;
            }
            getOrCreateLocked( path )._status = AsyncLoadState::Pending;
        }

        // 이 호스트(전용 서버)의 패키지에 없는 종류다 — 디코드 작업을 띄우지 않고 없는 것으로 친다(경고 없음, AssetPaths::setHostTarget).
        if ( engine::EngineScopeUtil::getSubsystem<AssetPaths>().isExcludedForHost( path.view() ) )
        {
            storeResult( path, nullptr );
            return;
        }
        if ( AssetLoadOperation::canLoadOnWorker() == false )
        {
            storeResult( path, decodeClip( path ) );
            return;
        }
        {
            scoped_lock<mutex> lock{ _mutex };
            _bSubmittedDecode = SW_TRUE;
        }
        // 에셋 로드 단계로 낸다. 소멸자도 같은 단계를 기다린다. 결정적 실행은 이 자리에서 풀어 소리의 도착이 디스크 · 워커 속도에 달리지 않는다(`launchLoadJob`).
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().launchLoadJob( "AudioClipDecode", SW_DELEGATE_LAMBDA( TaskDelegate, [this, clipPath = path]()
        { storeResult( clipPath, decodeClip( clipPath ) ); } ) ); // 이 캐시를 마지막으로 건드리는 줄이다. 본문이 돌아오면 소멸자가 진행할 수 있다
    }

    void AudioClipCache::preloadClip( const hashed_string& path )
    {
        const string_view pathView = path.view();
        if ( StringUtil::endsWith( pathView, AudioGraphDef::kExtension, TextCase::IgnoreCase ) )
        {
            requestClip( path );
            return;
        }
        // 워커에서 읽지 못하면(쿠킹 · 테스트) 미리 읽지 않는다 — 낼 때 읽는 결과와 같고 부른 쪽만 기다린다.
        const bool bSkip = AudioClipAssetType::isDecodable( pathView ) == false || AssetLoadOperation::canLoadOnWorker() == false ||
                           engine::EngineScopeUtil::getSubsystem<AssetPaths>().isExcludedForHost( pathView );
        if ( bSkip )
            return;
        const ScopedMemoryTag memoryScope{ kMemoryTag }; // 띄우는 읽기도 이 태그를 잇는다
        {
            scoped_lock<mutex> lock{ _mutex };
            const bool         bKnown = _mapPathToEntry.touch( path ) != nullptr || ContainerUtil::contains( _mapPreloadBytes, path );
            if ( bKnown )
                return;
            _mapPreloadBytes.emplace( path, vector<uint8>{} );
            _bSubmittedDecode = SW_TRUE;
        }
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().launchLoadJob( "AudioClipPreload", SW_DELEGATE_LAMBDA( TaskDelegate, [this, clipPath = path]()
        { readPreloadBytes( clipPath ); } ) ); // `requestClip` 과 같이 소멸자가 기다린다
    }

    void AudioClipCache::dropPreload( const hashed_string& path )
    {
        vector<uint8> dropped; // 잠금보다 먼저 선언한다 — 잠금을 놓은 뒤 푼다
        (void)tryTakePreloadBytes( path, dropped );
    }

    void AudioClipCache::readPreloadBytes( const hashed_string& path )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        vector<uint8>         bytes;
        const bool            bRead     = AssetIO::readBinaryAsset( AssetID{ path.view() }, ByteRange::whole(), bytes ); // 못 읽은 것은 낼 때 다시 읽어 알린다
        const bool            bStreamed = bRead && Duration::zero() <= _streamMin && AudioStreamSource::tryCreate( path.view(), bytes, _streamMin ) != nullptr;
        scoped_lock<mutex>    lock{ _mutex };
        const auto            iter = _mapPreloadBytes.find( path );
        if ( iter == _mapPreloadBytes.end() )
            return;
        if ( bRead && bStreamed == false )
            iter->second = std::move( bytes );
        else
            _mapPreloadBytes.erase( iter );
    }

    bool AudioClipCache::tryTakePreloadBytes( const hashed_string& path, vector<uint8>& outBytes )
    {
        scoped_lock<mutex> lock{ _mutex };
        const auto         iter = _mapPreloadBytes.find( path );
        if ( iter == _mapPreloadBytes.end() )
            return false;
        outBytes = std::move( iter->second );
        _mapPreloadBytes.erase( iter ); // 읽는 중이던 것도 뺀다 — 늦게 온 바이트를 아무도 놓지 않는 일이 없다
        return outBytes.empty() == false;
    }

    bool AudioClipCache::tryGetReadyPath( string_view path, hashed_string& outPath ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        for ( const auto& entry : _mapPathToEntry )
        {
            const bool bSamePath = entry._value._status == AsyncLoadState::Ready && PathUtil::isSameAssetID( entry._key.view(), path );
            if ( bSamePath )
            {
                outPath = entry._key;
                return true;
            }
        }
        return false;
    }

    void AudioClipCache::addClip( const hashed_string& path, shared_ptr<const AudioClipData> pClip )
    {
        storeResult( path, std::move( pClip ) );
    }

    void AudioClipCache::clear()
    {
        LRUCache<hashed_string, Entry>              retired; // 잠금을 놓은 뒤 푼다
        unordered_map<hashed_string, vector<uint8>> retiredBytes;
        scoped_lock<mutex>                          lock{ _mutex };
        std::swap( retired, _mapPathToEntry );
        std::swap( retiredBytes, _mapPreloadBytes );
        _cachedBytes = 0;
    }

    void AudioClipCache::setBudgetBytes( uint64 budgetBytes )
    {
        vector<shared_ptr<const AudioClipData>> listEvicted; // 잠금보다 먼저 선언한다 — 잠금을 놓은 뒤 푼다
        scoped_lock<mutex>                      lock{ _mutex };
        _budgetBytes = budgetBytes;
        evictOverBudgetLocked( hashed_string{}, listEvicted );
    }

    uint64 AudioClipCache::getCachedBytes() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _cachedBytes;
    }

    void AudioClipCache::evictOverBudgetLocked( const hashed_string& keepPath, vector<shared_ptr<const AudioClipData>>& outListEvicted )
    {
        // 가장 오래 안 쓴 것부터 한 번 걷는다 — 재생 중이라 못 빼는 것만 건너뛴다.
        auto it = _mapPathToEntry.begin();
        while ( it != _mapPathToEntry.end() )
        {
            const bool bOverBudget = _budgetBytes != 0 && _cachedBytes > _budgetBytes;
            if ( bOverBudget == false )
                break;
            // 캐시만 잡은 클립만 뺀다(use_count 1). 재생 중인 보이스가 잡은 것은 빼도 메모리가 줄지 않고, 다음 재생이 같은 소리를 한 벌 더 푼다.
            // 다른 쪽은 잠금 아래 `findClip` 으로만 참조를 얻으므로 이 잠금 안에서 1 은 다시 늘지 않는다.
            const bool bEvictable = it->_value._status == AsyncLoadState::Ready && it->_value._pClip.use_count() == 1 && it->_key != keepPath;
            if ( bEvictable == false )
            {
                ++it;
                continue;
            }
            _cachedBytes -= it->_value._byteCount;
            outListEvicted.push_back( std::move( _mapPathToEntry.valueAt( it )._pClip ) );
            it = _mapPathToEntry.erase( it );
        }
        // 다 걸었는데도 넘으면 남은 것은 모두 재생 중이다 — 예산을 넘긴 채 둔다
    }

    AudioClipCache::Entry& AudioClipCache::getOrCreateLocked( const hashed_string& path )
    {
        Entry* pEntry = _mapPathToEntry.touch( path );
        return pEntry != nullptr ? *pEntry : _mapPathToEntry.insertOrAssign( path, Entry{} );
    }

    shared_ptr<const AudioClipData> AudioClipCache::decodeClip( const hashed_string& path )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        const string_view     pathView = path.view();
        const AssetID         assetID{ pathView }; // 캐시 키(클립 에셋 id)를 로더 id 로 바꾸는 한 곳
        if ( engine::EngineScopeUtil::getSubsystem<AssetPaths>().isExcludedForHost( pathView ) )
            return nullptr; // 이 호스트의 패키지에 없는 종류 — 없는 것으로 친다(위 requestClip 과 같다)
        if ( StringUtil::endsWith( pathView, AudioGraphDef::kExtension, TextCase::IgnoreCase ) )
            return decodeGraph( path );
        AudioPCM pcm;
        bool     bDecoded = false;
        if ( AudioClipAssetType::isDecodable( pathView ) )
        {
            vector<uint8> bytes;
            const bool    bRead = tryTakePreloadBytes( path, bytes ) || AssetIO::readBinaryAsset( assetID, ByteRange::whole(), bytes ); // 낱개 파일 허용 정책은 AssetIO 한 곳이 본다
            if ( bRead )
            {
                // 긴 소리는 풀지 않고 압축 바이트로 스트리밍한다(음수 기준이면 끈다). 짧거나 스트리밍할 수 없는 형식이면 바이트가 그대로 남아 아래에서 통째로 푼다.
                if ( Duration::zero() <= _streamMin )
                {
                    shared_ptr<const AudioStreamSource> pStream = AudioStreamSource::tryCreate( pathView, bytes, _streamMin );
                    if ( pStream != nullptr )
                    {
                        shared_ptr<AudioClipData> pClip = make_shared<AudioClipData>();
                        pClip->_pStream                 = pStream;
                        pClip->_frameCount              = pStream->getInfo()._frameCount;
                        pClip->_sampleRate              = pStream->getInfo()._sampleRate;
                        pClip->_channelCount            = pStream->getPlaybackChannelCount();
                        return pClip;
                    }
                }
                bDecoded = AudioPCM::decode( pathView, bytes.data(), bytes.size(), pcm );
            }
        }
        // 공통 디코더가 못 읽는 WAV(ADPCM 등)와 다른 형식(MP3 등)은 백엔드의 대체 디코더에 넘긴다. OGG 는 넘기지 않는다(Media Foundation 은 Vorbis 를 모른다).
        const bool bUseFallbackDecoder = bDecoded == false && _pFallbackDecoder != nullptr && AudioClipAssetType::findFileFormat( pathView ) != AudioFileFormat::Vorbis;
        if ( bUseFallbackDecoder )
            bDecoded = _pFallbackDecoder( assetID, pcm );
        if ( bDecoded == false )
        {
            SW_LOG_WARNING_ID( "AudioClipCache.FailedDecode", "Failed to decode: %#", pathView );
            return nullptr;
        }

        shared_ptr<AudioClipData> pClip = make_shared<AudioClipData>();
        if ( AudioClipData::convertPCM( pcm, *pClip ) == false || pClip->_frameCount == 0 )
        {
            SW_LOG_WARNING_ID( "AudioClipCache.UnsupportedSampleFormat", "Unsupported sample format: %#", pathView );
            return nullptr;
        }
        return pClip;
    }

    shared_ptr<const AudioClipData> AudioClipCache::decodeGraph( const hashed_string& path )
    {
        const string_view pathView = path.view();
        const AssetID     assetID{ pathView }; // 캐시 키(그래프 에셋 id)를 로더 id 로 바꾸는 한 곳
        AudioGraphDef     def;
        if ( def.loadFromAsset( assetID ) == false )
            return nullptr; // 읽기 · 검사가 오류를 남겼다
        // 그래뉼러 소스는 같은 캐시 규칙으로 푼다(이 작업 안에서 바로). 그래프 안의 그래프와 스트리밍 클립은 AudioGraph::create 가 오류로 멈춘다.
        vector<shared_ptr<const AudioClipData>> listNodeClip( def._listNode.size() );
        for ( size_t nodeIndex = 0; nodeIndex < def._listNode.size(); ++nodeIndex )
        {
            const AudioGraphNodeDef& node = def._listNode[nodeIndex];
            if ( node._clip.isSet() == false )
                continue;
            const string_view clipPath = node._clip.get();
            if ( StringUtil::endsWith( clipPath, AudioGraphDef::kExtension, TextCase::IgnoreCase ) )
            {
                SW_LOG_ERROR_ID( "AudioClipCache.NodeUsesAnotherAudio", "%#: node '%#' uses another audio graph '%#' as its clip", pathView, node._name.c_str(), clipPath );
                return nullptr;
            }
            listNodeClip[nodeIndex] = decodeClip( hashed_string( clipPath ) );
        }
        shared_ptr<const AudioGraph> pGraph = AudioGraph::create( def, listNodeClip, pathView );
        if ( pGraph == nullptr )
            return nullptr;
        shared_ptr<AudioClipData> pClip = make_shared<AudioClipData>();
        pClip->_frameCount              = pGraph->getFrameCount();
        pClip->_sampleRate              = AudioBlockView::kSampleRate;
        pClip->_channelCount            = 1;
        pClip->_pGraph                  = std::move( pGraph );
        return pClip;
    }

    void AudioClipCache::storeResult( const hashed_string& path, shared_ptr<const AudioClipData> pClip )
    {
        const ScopedMemoryTag                   memoryScope{ kMemoryTag };
        const uint64                            byteCount = pClip != nullptr ? static_cast<uint64>( pClip->getByteCount() ) : 0u;
        vector<shared_ptr<const AudioClipData>> listEvicted; // 잠금보다 먼저 선언한다 — 잠금을 놓은 뒤 푼다
        scoped_lock<mutex>                      lock{ _mutex };
        Entry&                                  entry = getOrCreateLocked( path );
        _cachedBytes                                  = _cachedBytes - entry._byteCount + byteCount;
        entry._status                                 = pClip != nullptr ? AsyncLoadState::Ready : AsyncLoadState::Failed;
        if ( pClip == nullptr )
            entry._retryAt = MonotonicClock::now() + kFailedRetryDelay;
        entry._pClip.swap( pClip ); // 바뀐 옛 클립은 인자가 들고 나가 잠금 밖에서 놓인다
        entry._byteCount = byteCount;
        evictOverBudgetLocked( path, listEvicted );
    }

    bool AudioClipCache::reloadClip( const hashed_string& path )
    {
        {
            // 파일이 바뀌었다 — 이 그래프가 쓰는 소리를 바뀌기 전 바이트로 풀지 않게 미리 읽은 것을 놓는다.
            unordered_map<hashed_string, vector<uint8>> retiredBytes;
            scoped_lock<mutex>                          lock{ _mutex };
            std::swap( retiredBytes, _mapPreloadBytes );
        }
        shared_ptr<const AudioClipData> pClip = decodeClip( path );
        if ( pClip == nullptr )
        {
            SW_LOG_ERROR_ID( "AudioClipCache.ReloadFailedKeepingPrevious", "Reload failed, keeping the previous sound: %#", path.c_str() );
            return false;
        }
        storeResult( path, std::move( pClip ) );
        return true;
    }
} // namespace sw
