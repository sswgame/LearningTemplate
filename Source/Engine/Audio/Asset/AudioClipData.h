/**
 * @file AudioClipData.h
 * @brief 믹서가 읽는 클립(float 샘플)과, 경로별 클립 캐시(`AudioClipCache`)입니다.
 * @details 디코드는 워커에서 한다(`AudioPCM`는 WAV 와 OGG 를 처리하고, 백엔드가 등록하는 대체 디코더는 Windows 의 Media Foundation 이다).
 *          디코드 결과는 float 로 바꿔 캐시에 넣는다. 믹서 스레드는 캐시에서 찾기만 하고(`findClip`) 디코드를 기다리지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/LRUCache.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Audio/Interface/AudioPlayableAsset.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

namespace sw
{
    struct AudioPCM;

    class AudioGraph;
    class AudioStreamSource;

    /**
     * @struct AudioClipData
     * @brief 재생할 소리 하나입니다. float32 교차 샘플이며, 채널은 1(모노)이나 2(스테레오)입니다. 그보다 많으면 읽을 때 스테레오로 줄입니다.
     * @details 긴 소리는 샘플 배열 대신 압축 바이트(`_pStream`)를 들고 보이스가 재생하는 만큼만 풉니다(`AudioStreamSource.h`). 그때 `_listSample` 은 비어 있고
     *          `_frameCount` · `_sampleRate` · `_channelCount` 는 전체 소리의 값입니다.
     *          소리 그래프(`*.audiograph.xml`)도 이 형식이다. 샘플 대신 굳힌 그래프(`_pGraph`)를 들고, 보이스마다 실행 상태를 만들어 재생하는 만큼 렌더한다
     *          (모노 · 48 kHz, `_frameCount` 는 그래프 길이, `Graph/AudioGraph.h`).
     */
    struct SW_API AudioClipData
    {
        /** @brief 소리 에셋 종류입니다(정의는 `AudioClipAssetType` — 오디오 헤더 없이 접미사 · 코덱을 읽는 곳이 있다. 등록은 `AudioClipData.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr const AssetTypeDesc& kAssetType = AudioClipAssetType::kAssetType;

        vector<float32>                     _listSample;        ///< 채널 교차 샘플([-1, 1]). 스트리밍 클립은 비어 있다.
        shared_ptr<const AudioStreamSource> _pStream{};         ///< 스트리밍 클립의 압축 바이트다(통째로 푼 클립은 nullptr).
        shared_ptr<const AudioGraph>        _pGraph{};          ///< 소리 그래프다(파일 클립은 nullptr).
        uint32                              _frameCount{ 0 };   ///< 채널당 샘플 수다.
        uint32                              _sampleRate{ 0 };   ///< 원본 샘플레이트(Hz)
        uint16                              _channelCount{ 0 }; ///< 1 또는 2 다.

        /** @brief 스트리밍 클립인지입니다. */
        bool isStreamed() const { return _pStream != nullptr; }
        /** @brief 소리 그래프인지입니다. */
        bool isGraph() const { return _pGraph != nullptr; }

        /**
         * @brief 디코드한 PCM(정수 8, 16, 24, 32 비트와 float 32 비트)을 float 클립으로 바꿉니다. 3 채널 이상은 채널 마스크(WAV 순서)의 배치로
         *        명시 다운믹스(ITU-R BS.775, `AudioDownmix`)해 스테레오로 줄입니다.
         * @return 형식이 비었거나(채널이나 샘플레이트가 0) 비트 수를 모르거나, 3 채널 이상인데 배치를 모르면(높이 채널, 마스크 비트 부족) false 를 반환합니다.
         */
        [[nodiscard]] static bool convertPCM( const AudioPCM& pcm, AudioClipData& outClip );
        /** @brief 채널을 평균해 모노 샘플로 바꿉니다(립싱크 분석에 씁니다). 스트리밍 클립은 샘플이 없어 빈 결과입니다. */
        void copyMonoSamples( vector<float32>& outListSample ) const;
        /** @brief 이 클립이 메모리에 든 바이트입니다(푼 샘플 · 스트리밍 압축 바이트 · 그래프 소스 샘플). 캐시 예산이 센다. */
        size_t getByteCount() const;
    };

    /** @brief 공통 디코더가 다루지 않는 형식(MP3 등)을 디코드하는 백엔드 함수입니다. @p path 는 에셋 상대 경로이거나 절대 경로입니다. */
    using AudioFallbackDecodeFunction = bool ( * )( const AssetID& assetID, AudioPCM& outPCM );

    /**
     * @class AudioClipCache
     * @brief 경로별로 디코드한 클립을 보관하는 캐시입니다. 모든 함수는 어느 스레드에서 호출해도 됩니다.
     * @details 요청(`requestClip`)은 엔진 태스크가 있으면 워커에서 디코드하고, 없으면(테스트, 헤드리스) 호출한 자리에서 바로 디코드한다.
     *          같은 경로를 두 번 요청해도 디코드는 한 번이다. 클립은 `shared_ptr<const>` 라서 재생 중인 보이스가 참조하는 클립은 `clear` 뒤에도 살아 있다.
     *          퇴출: 결과를 넣을 때 든 바이트가 예산(`setBudgetBytes`, 설정 `EngineConfig::_audio._clipCacheMegabytes`)을 넘으면, 캐시 말고는 아무도 잡지 않은
     *          (재생 중인 보이스가 없는) 클립을 가장 오래 안 쓴 것부터 뺀다. 뺀 경로는 다음 요청이 다시 디코드한다. 모두 재생 중이면 예산을 넘긴 채 둔다(소리를 끊지 않는다).
     *          미리 읽기(`preloadClip`)는 짧은 소리의 압축 바이트만 둔다. 처음 낼 때 워커가 그 바이트를 풀어 디스크를 기다리지 않는다(언리얼 `RetainOnLoad` · 유니티 Compressed In Memory).
     *          이 바이트는 예산이 세지 않는다. 푸는 순간 놓으므로 한 번도 내지 않은 소리만 남고, 그 수는 올린 이벤트 라이브러리가 정한다.
     *          언리얼 오디오 스트림 캐시의 LRU 한도 · 유니티 `UnloadUnusedAssets`(참조 없는 것만 내린다) 자리다.
     * @note 워커 디코드 태스크는 이 캐시를 가리킨다 — 소멸자가 띄운 태스크가 모두 끝날 때까지 기다린다(기다리는 동안 다른 태스크를 돕는다).
     */
    class SW_API AudioClipCache
    {
    public:
        AudioClipCache();
        /** @brief 이 캐시가 띄운 디코드 태스크가 모두 끝날 때까지 기다립니다 — 태스크가 해제된 캐시에 결과를 쓰지 않게. */
        ~AudioClipCache();

        AudioClipCache( const AudioClipCache& )            = delete;
        AudioClipCache& operator=( const AudioClipCache& ) = delete;

        /** @brief 공통 디코더가 못 읽는 형식에 쓸 대체 디코더를 겁니다(nullptr 이면 없음). */
        void setFallbackDecoder( AudioFallbackDecodeFunction pFunction ) { _pFallbackDecoder = pFunction; }

        /** @brief 스트리밍 기준의 기본값(초)입니다. 48 kHz 스테레오 float 로 풀면 약 7.7 MB 에 해당합니다. */
        static constexpr Duration kDefaultStreamMinSeconds = Duration::fromSeconds( 20 );
        /** @brief 푼 클립과 엔트리를 세는 용도입니다. 요청 · 디코드 · 넣기가 이 태그 구간에서 돈다 — 소리를 처음 튼 쪽(게임 · 핫 리로드)의 용도로 잡히지 않는다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Audio;

        /** @brief 준비된 클립입니다. 아직 없거나 실패했으면 nullptr 입니다. 디코드하지 않습니다. */
        shared_ptr<const AudioClipData> findClip( const hashed_string& path ) const;

        /**
         * @brief 경로의 로드 상태입니다(`AsyncLoadState` — 다른 에셋 핸들과 같은 상태, 실패는 다시 요청하면 다시 시도한다). 요청한 적이 없으면(또는 `clear` 뒤) 빈 값입니다.
         * @details "요청한 적 없음" 을 상태 열거형의 한 값으로 두지 않는다 — 그러면 `Failed` 와 한데 묶는 호출처가 생긴다(`AssetHandle.h` 머리말).
         */
        optional<AsyncLoadState> findLoadState( const hashed_string& path ) const;

        /**
         * @brief 디코드를 요청합니다. 엔진 태스크가 있으면 워커에서, 없으면 지금 디코드합니다. 이미 준비됐거나 디코드 중이면 아무것도 하지 않습니다.
         * @details 실패한 경로는 다시 요청하면 다시 시도한다. 이 호스트가 읽지 않는 종류(전용 서버의 오디오, `AssetPaths::isExcludedForHost`)는
         *          디코드하지 않고 경고 없이 실패로 둔다 — 서버 패키지에는 오디오가 없다(언리얼 전용 서버가 사운드 웨이브를 쿠킹에서 빼는 것과 같다).
         */
        void requestClip( const hashed_string& path );
        /**
         * @brief 짧은 소리의 압축 바이트를 워커에서 미리 읽어 둡니다. 풀지 않으므로 `findLoadState` 는 그대로 "요청한 적 없음" 이고, 내는 쪽이 `requestClip` 을 부릅니다.
         * @details 스트리밍할 긴 소리 · 대체 디코더 형식은 두지 않는다(처음 낼 때 읽는다). 소리 그래프는 글이라 작아 바로 요청한다.
         *          shortcut: 긴 소리인지는 파일을 통째로 읽어야 안다(Vorbis 길이는 끝 페이지에 있다). 라이브러리를 여는 시간이 문제 되면 쿠킹이 길이를 적는다.
         */
        void preloadClip( const hashed_string& path );
        /** @brief 미리 읽었지만 아직 내지 않은 바이트를 놓습니다(이벤트 라이브러리를 내릴 때). 이미 푼 클립은 그대로 둡니다. */
        void dropPreload( const hashed_string& path );

        /**
         * @brief 그 경로(구분자 · 대소문자 무시)를 이 캐시가 준비해 두었으면 캐시의 이름을 @p outPath 에 돌려줍니다. 이름을 intern 하지 않습니다(핫 리로드가 바뀐 파일마다 묻는 길).
         */
        [[nodiscard]] bool tryGetReadyPath( string_view path, hashed_string& outPath ) const;
        /**
         * @brief 준비된 경로를 지금 다시 디코드해 바꿉니다(소리 그래프 핫 리로드). 재생 중인 보이스는 옛 클립을 끝까지 씁니다(`shared_ptr`).
         * @return 다시 읽기에 실패하면 오류를 남기고 false 이며 옛 클립을 그대로 둡니다(읽을 수 없는 파일로 소리를 지우지 않는다).
         */
        [[nodiscard]] bool reloadClip( const hashed_string& path );
        /** @brief 만든 클립을 경로 이름으로 넣습니다(테스트, 절차적 소리). 같은 이름이 있으면 교체합니다. */
        void addClip( const hashed_string& path, shared_ptr<const AudioClipData> pClip );

        /** @brief 캐시를 비웁니다. 디코드 중인 요청의 결과는 도착하면 다시 들어갑니다. */
        void clear();

        /** @brief 캐시 예산(바이트)을 정하고 바로 맞춥니다. `AudioSubsystem::initialize` 가 설정 값으로 부른다 — 정하기 전(0)에는 퇴출하지 않는다. */
        void setBudgetBytes( uint64 budgetBytes );
        /** @brief 지금 캐시에 든 클립 바이트의 합입니다(감시 값 `Audio.ClipCacheBytes`). 재생 중이라 못 뺀 클립 때문에 예산보다 클 수 있다. */
        uint64 getCachedBytes() const;

    private:
        /** @brief 바이트를 읽어 디코드합니다(미리 읽은 바이트 → 에셋 → 파일 → 대체 디코더 순). 소리 그래프 파일이면 `decodeGraph` 로 넘깁니다. */
        shared_ptr<const AudioClipData> decodeClip( const hashed_string& path );
        /** @brief 소리 그래프 파일을 읽어 굳히고 그래뉼러 소스 클립을 풉니다. 읽기 · 검사 · 소스 실패면 오류를 남기고 nullptr 입니다. */
        shared_ptr<const AudioClipData> decodeGraph( const hashed_string& path );
        /** @brief 미리 읽기 작업의 본문입니다. 그 사이 재생이 스스로 읽었거나 라이브러리를 내렸으면 읽은 것을 버립니다. */
        void readPreloadBytes( const hashed_string& path );
        /** @brief 미리 읽은 바이트를 꺼냅니다(표에서 빠진다). 없거나 아직 읽는 중이면 false 입니다. */
        [[nodiscard]] bool tryTakePreloadBytes( const hashed_string& path, vector<uint8>& outBytes );
        /** @brief 디코드 결과를 캐시에 적고 예산을 맞춥니다(방금 넣은 경로는 빼지 않는다). */
        void storeResult( const hashed_string& path, shared_ptr<const AudioClipData> pClip );
        /**
         * @brief 예산을 넘으면 아무도 잡지 않은 클립을 가장 오래 안 쓴 것부터 뺍니다. @p keepPath 는 빼지 않습니다.
         * @param outListEvicted 뺀 클립 — 부르는 쪽이 잠금을 놓은 뒤 놓는다(클립 하나가 수 MB 라 잠금 안에서 풀면 오디오 스레드의 찾기가 그만큼 선다).
         */
        void evictOverBudgetLocked( const hashed_string& keepPath, vector<shared_ptr<const AudioClipData>>& outListEvicted ) SW_REQUIRES_LOCK( _mutex );

    private:
        /** @brief 캐시 엔트리 하나입니다. */
        struct Entry
        {
            shared_ptr<const AudioClipData> _pClip{};
            uint64                          _byteCount{ 0 };                    ///< `_pClip->getByteCount()` 를 넣을 때 적어 둔다
            AsyncLoadState                  _status{ AsyncLoadState::Pending }; ///< 엔트리는 요청(`requestClip`)이나 결과(`storeResult`)가 만든다
            MonotonicNanoseconds            _retryAt{};                         ///< 실패한 클립을 다시 읽어도 되는 시각
        };

        /** @brief 실패한 클립을 다시 읽기까지의 간격입니다. 재생마다 같은 파일을 읽지 않으면서, 한때의 실패(읽기 오류 · 늦게 붙은 팩)가 끝까지 남지 않게 한다. */
        static constexpr Duration kFailedRetryDelay = Duration::fromSeconds( 5 );

        /** @brief 경로의 엔트리를 찾거나 만들고 가장 최근에 쓴 것으로 옮깁니다. */
        Entry& getOrCreateLocked( const hashed_string& path ) SW_REQUIRES_LOCK( _mutex );

    private:
        mutable LRUCache<hashed_string, Entry> _mapPathToEntry       SW_GUARDED_BY( _mutex );                       /**< 경로에서 엔트리로 가는 맵입니다. 쓴 순서를 함께 든다 — 찾기가 순서를 새로 해 mutable 이다(언리얼 `TLruCache`). */
        unordered_map<hashed_string, vector<uint8>> _mapPreloadBytes SW_GUARDED_BY( _mutex );                       /**< 경로에서 미리 읽은 압축 바이트로 가는 맵입니다. 빈 바이트는 읽는 중이다. */
        AudioFallbackDecodeFunction                                  _pFallbackDecoder;                             /**< 대체 디코더입니다(없으면 nullptr). */
        Duration                                                     _streamMin;                                    /**< 이보다 긴 소리는 스트리밍합니다. */
        uint64 _budgetBytes                                          SW_GUARDED_BY( _mutex );                       /**< 캐시 예산(바이트)입니다. 0 이면 아직 정하지 않았다. */
        uint64 _cachedBytes                                          SW_GUARDED_BY( _mutex );                       /**< 든 클립 바이트의 합입니다. */
        mutable mutex                                                _mutex;                                        /**< 두 맵을 지킵니다. */
        uint8                                                        _bSubmittedDecode : 1 SW_GUARDED_BY( _mutex ); /**< 워커 디코드를 띄운 적이 있으면 true - 소멸자가 에셋 로드 단계를 기다린다(`AssetManager::LoadJobGroup::waitLoadTasks`). */
    };
} // namespace sw

// `AudioPlayableAsset` 는 표현 폴더에 있다(`Engine/Audio/Interface/AudioPlayableAsset.h` — 게임 데이터가 소리 참조 칸으로 든다).
