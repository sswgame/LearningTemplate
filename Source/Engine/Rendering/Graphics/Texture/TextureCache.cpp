#include "pch.h"

#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Concurrency/condition_variable.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/ByteRange.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetRefCountTable.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Data/Asset/Image/TextureMipLayout.h"
#include "Engine/Data/Asset/ScopedAssetLoad.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileKey.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferUtil.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureFormatFamily.h"
#include "Engine/Rendering/Graphics/Texture/TextureStreamingPolicy.h"
#include "Engine/Rendering/Graphics/Texture/TextureStreamingPool.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/Reflection/ReflectionMacros.h"

// 캐시의 내부 상태(`TextureCache::Impl`)다 — 이 파일만 쓴다(옛 핫 리로드 파일과 나눠 쓰던 헤더를 합쳤다).
namespace sw
{
    /**
     * @brief 스트리밍이 위쪽 밉을 업로드하며 바꿔 끼운 옛 GPU 자원의 목록입니다(`Texture2D::finishStreamIn`). 디바이스 수명 통보를 받아 종료 때 남은 것을 해제합니다.
     * @details 렌더 스레드가 넣고 게임 스레드가 해제한다(`TextureCache::releaseRetiredTextures`) — 게임 스레드의 `releaseHandle` 은 이미 만든 패킷이 끝날 때까지 미루지만
     *          렌더 스레드 자신의 해제는 곧바로라, 옛 SRV 번호를 값으로 가진 패킷이 끝나기 전에 그 번호가 다른 텍스처에 다시 쓰일 수 있다.
     */
    class TextureStreamingRetireList final : public RHIRenderResource
    {
    public:
        struct Item
        {
            IRHIDevice*        _pDevice{ nullptr };
            RHIBindlessTexture _resource{};
        };

        TextureStreamingRetireList() = default;

        void add( IRHIDevice* pDevice, const RHIBindlessTexture& resource )
        {
            ScopedLock<mutex> lock{ _mutex };
            _listItem.push_back( Item{ pDevice, resource } );
        }

        /** @brief @p pDevice 의 것을 모두 `releaseHandle` 로 해제합니다(게임 스레드 — 이미 만든 패킷이 끝날 때까지 미룬다). */
        void releaseForDevice( IRHIDevice* pDevice )
        {
            vector<Item> listRelease;
            {
                ScopedLock<mutex> lock{ _mutex };
                for ( size_t index = 0; index < _listItem.size(); )
                {
                    if ( _listItem[index]._pDevice != pDevice )
                    {
                        ++index;
                        continue;
                    }
                    listRelease.push_back( _listItem[index] );
                    VectorUtil::removeAtSwap( _listItem, index );
                }
            }
            for ( const Item& item : listRelease )
            {
                if ( item._resource._srv != kInvalidDescriptorIndex )
                    pDevice->releaseBindlessIndex( item._resource._srv );
                if ( item._resource._handle != nullptr )
                    pDevice->releaseHandle( item._resource._handle );
            }
        }

        void releaseRHI( IRHIDevice* pDevice ) override { releaseForDevice( pDevice ); }

        void clearRHI( IRHIDevice* pDevice ) override
        {
            ScopedLock<mutex> lock{ _mutex };
            VectorUtil::removeIf( _listItem, [pDevice]( const Item& item )
            { return item._pDevice == pDevice; } );
        }

    private:
        mutable mutex          _mutex;
        vector<Item> _listItem SW_GUARDED_BY( _mutex );
    };

    struct TextureCache::Impl
    {
        struct Entry
        {
            unique_ptr<Texture2D>           _texture;
            weak_ptr<TextureLoadOperation>  _pLoadOperation;                                       ///< 진행 중인 로드(`request`) — 같은 경로의 요청은 이 로드 작업을 받는다
            bool                            _bLoading{ false };                                    ///< 잠금 밖에서 올리는 중(로드 작업 · `reload` · `resizeRenderTarget`) — 로드 작업이 없으면 다른 스레드는 `_cvLoaded` 로 기다린다
            bool                            _bPublished{ false };                                  ///< 한 번이라도 올라왔는가 — `find` 는 이것만 내준다
            bool                            _bPinned{ false };                                     ///< CPU 텍스처 — `releaseCPUTexture` 전에는 참조가 0 이어도 지우지 않는다
            bool                            _bUpgrading{ false };                                  ///< 렌더 스레드가 위쪽 밉을 업로드하는 중(`updateStreaming`) — 참조가 0 이어도 지우지 않고, 다시 읽기는 기다린다
            TextureStreamingReservationSlot _streamingReservation;                                 ///< 밉 스트리밍이 풀(`_streamingPool`)에서 쥔 바이트 — 항목이 사라지면 돌려준다(지우는 자리마다 빼지 않는다). 바꾸다 실패하면 옛 크기 그대로다
            TextureMipLayout                _mipLayout;                                            ///< 위쪽 밉을 다시 읽을 파일 구간(로드가 끝날 때 적는다 — 픽셀은 쥐지 않는다, MR-2)
            string                          _mipReadPath;                                          ///< 그 구간을 읽을 경로(형식 변형이 있으면 변형 파일 — 첫 로드가 읽은 파일과 같다)
            uint32                          _idleFrames{ 0 };                                      ///< 화면 크기를 알리지 않은 `updateStreaming` 수(R6-6)
            uint32                          _wantedFirstMip{ 0 };                                  ///< 마지막으로 알린 화면 크기가 요구한 가장 큰 밉(R6-6)
            uint32                          _framesSinceChange{ 0 };                               ///< 밉을 마지막으로 바꾼 뒤 지난 `updateStreaming` 수(R6-6 — 경계 흔들림 막기)
            TextureStreamingGroup           _streamingGroup{ TextureStreamingGroup::NeverStream }; ///< 요청한 쪽이 정한다(`request` 가 새 항목에 적는다) — 하나라도 `NeverStream` 이면 그것이다
            bool                            _bDemoted{ false };                                    ///< 예산 때문에 내렸거나 놓인 동안 올리기를 버렸다 — 다시 보이면 정책이 다시 올린다(처음 올리기는 로드가 줄에 넣는다)
            /// `request` 가 잠금 밖에서 bindless 번호를 예약하는 중이다(장치 호출은 잠금 밖). 같은 키의 다른 요청은 `_cvLoaded` 로 기다려 번호가 붙은 텍스처를 받고,
            /// 로드 작업의 완료(`markCompleting`)도 기다려 예약한 번호를 놓치지 않는다
            bool _bReservingSRV{ false };
            /// 로드 작업이 완료 단계(`finalizeLoad` → `finishLoad`)에 들어섰다. 지키는 번호를 이미 읽었을 수 있어 `request` 는 새로 예약하지 않고 끝나기를 기다린다
            bool _bCompleting{ false };
        };
        /** @brief 참조 수 표의 정책입니다. 올리는 중(로드 · 다시 읽기 · 크기 바꾸기 · 밉 올리기)이면 그 스레드가 끝날 때 지우고, CPU 텍스처는 소유자가 놓을 때까지 남긴다. */
        struct EntryPolicy
        {
            using Entry   = Impl::Entry;
            using Payload = unique_ptr<Texture2D>;

            static bool isBusy( const Entry& entry ) { return entry._bLoading || entry._bUpgrading; }
            static bool isPinned( const Entry& entry ) { return entry._bPinned; }
            /** @brief 다 올라온 파일 텍스처만 남긴다. 렌더 타깃은 새로 알린 크기로 다시 만들어야 하고, CPU 텍스처는 놓는 즉시 같은 키를 다시 만들 수 있어야 한다. */
            static bool canRetain( const Entry& entry )
            {
                return entry._bPublished && entry._texture != nullptr && entry._texture->isRenderTarget() == false && entry._texture->hasCPUBytes() == false;
            }
            static Payload takePayload( Entry& entry ) { return std::move( entry._texture ); }
        };
        using EntryTable = AssetRefCountTable<EntryPolicy>;
        /** @brief 범위 읽기 하나의 결과입니다. IO 완료(다른 스레드)가 바이트를 넣고 단계를 올리고, 렌더 스레드는 단계가 `Pending` 이 아닐 때만 바이트를 만진다. */
        using StreamingReadResult = AsyncLoadResult<vector<uint8>>;
        /** @brief 읽는 중이거나 읽었고 제출을 기다리는 밉 요청입니다(`updateStreaming`). 바이트는 결과가 쥐고, 제출하거나 버릴 때 놓는다. */
        struct StreamingRead
        {
            TextureMipRequest               _request;
            uint64                          _byteSize{ 0 }; ///< `_bytesInFlight` 에 센 바이트
            shared_ptr<StreamingReadResult> _pResult;
            AsyncReadHandle                 _handle; ///< 결정적 실행이 끝남을 기다린다(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`)
        };
        /** @brief `requestRegionUpdate` 가 맡긴 구간 하나입니다(RGBA8 바이트를 소유합니다). */
        struct RegionUpdate
        {
            string        _key;
            uint32        _x{ 0 };
            uint32        _y{ 0 };
            uint32        _width{ 0 };
            uint32        _height{ 0 };
            vector<uint8> _rgbaBytes;
            bool          _bSwappedToBgra{ false }; ///< `_rgbaBytes` 를 이미 BGRA 순서로 바꿨다(`Busy` 로 미룬 갱신을 다시 낼 때 두 번 바꾸지 않게)
        };
        TextureStreamingPool                             _streamingPool; ///< 항목의 예약보다 먼저 만들고 뒤에 없앤다(멤버 순서) — 예약이 사라질 때 여기서 뺀다
        EntryTable _entryTable                           SW_GUARDED_BY( _mutex );
        vector<RegionUpdate> _listPendingRegion          SW_GUARDED_BY( _regionMutex ); ///< 게임 스레드가 쌓고 렌더 스레드가 비운다(`_regionMutex`)
        vector<RegionUpdate>                             _listFlushingRegion;           ///< 렌더 스레드만 쓰는 맞바꾸기 자리(저장소를 재사용한다)
        mutex                                            _regionMutex;
        vector<TextureLayerBakeRequest> _listReadyBake   SW_GUARDED_BY( _bakeMutex ); ///< 이번 프레임에 그릴 굽기(`selectReadyLayerBakes`, `_bakeMutex`)
        vector<TextureLayerBakeRequest> _listPendingBake SW_GUARDED_BY( _bakeMutex ); ///< 게임 스레드가 쌓고 렌더 스레드가 가져간다(`_bakeMutex`) — 결과 타깃마다 하나
        /// @brief 최근에 그린 굽기(결과 타깃, 그린 번호) — 앞이 오래된 것이고 `kBakeHistoryCount` 를 넘으면 앞을 버린다(`_bakeMutex`).
        vector<pair<string, uint32>> _listBakedTarget SW_GUARDED_BY( _bakeMutex );
        uint32 _bakeSerial                            SW_GUARDED_BY( _bakeMutex ){ 0 }; ///< 그린 굽기마다 오르는 번호(`_bakeMutex`)
        mutex                                         _bakeMutex;
        shared_mutex                                  _mutex;
        /// @brief 항목의 `_bLoading` 이 내려갈 때 깨운다. 태스크 대기가 아니다 — 맵 잠금 아래의 항목 상태를 기다리고, 올리는 쪽(`reload` · `resizeRenderTarget`)은 태스크 없이 디바이스 스레드에서 돈다.
        condition_variable                                                _cvLoaded;
        mutex                                                             _placeholderMutex;               ///< 자리 텍스처를 올리는 쪽 하나만(`ensurePlaceholderTextures`)
        atomic<Texture2D*>                                                _pLoadingPlaceholder{ nullptr }; ///< 예약한 번호가 처음 가리킬 로드 중 텍스처(이 캐시가 참조 하나를 쥔다)
        atomic<Texture2D*>                                                _pMissingPlaceholder{ nullptr }; ///< 실패한 로드의 번호를 다시 묶을 누락 체커(이 캐시가 참조 하나를 쥔다)
        atomic<IRHIDevice*>                                               _pBoundDevice{ nullptr };        ///< 엔진이 붙인 디바이스(`linkDevice`) — 게임 스레드 요청 · 해제가 쓴다
        string _formatVariantSuffix                                       SW_GUARDED_BY( _mutex );         ///< 붙은 장치가 고른 형식 변형 접미사(`getFormatVariantSuffix` — 비면 임포트한 DDS 그대로)
        mutex                                                             _awaitingMutex;
        vector<shared_ptr<TextureLoadOperation>> _listAwaitingUpload      SW_GUARDED_BY( _awaitingMutex ); ///< 워커가 읽기를 마치고 업로드를 기다리는 로드(`completePendingLoads` 가 비운다, `_awaitingMutex`)
        vector<shared_ptr<TextureLoadOperation>> _listUploading           SW_GUARDED_BY( _awaitingMutex ); ///< 업로드를 제출했고 끝남 확인을 기다리는 로드(`completePendingLoads` 가 폴링한다, `_awaitingMutex`)
        mutex                                                             _streamingMutex;
        vector<TextureMipRequest> _listStreamingUpgrade                   SW_GUARDED_BY( _streamingMutex );         ///< 위쪽 밉을 기다리는 밉 요청(먼저 들어온 것부터, `updateStreaming` 이 비운다) — 바이트를 쥐지 않는다(MR-2)
        vector<TextureUpgradeOrderKey> _listScratchUpgradeOrder           SW_GUARDED_BY( _streamingMutex );         ///< 줄 정렬 키(`updateStreaming`) — 프레임마다 할당하지 않게 둔다
        vector<TextureMipRequest> _listScratchUpgradeSorted               SW_GUARDED_BY( _streamingMutex );         ///< 정렬한 차례로 옮겨 담고 줄과 맞바꾸는 자리
        vector<StreamingRead> _listReading                                SW_GUARDED_BY( _streamingMutex );         ///< 범위를 읽는 중이거나 읽어 제출을 기다리는 요청
        uint64 _bytesInFlight                                             SW_GUARDED_BY( _streamingMutex ) = 0;     ///< `_listReading` 이 쥔(쥘) 바이트 합 — `TextureStreamingBudget::_maxBytesInFlight` 아래로 묶는다
        bool _bStreamingParked                                            SW_GUARDED_BY( _streamingMutex ) = false; ///< 지난 `updateStreaming` 이 풀 예산에 막혔다 — 줄은 예산이 날 때까지 쉰다(`countLoadsInFlight` 가 세지 않는다)
        atomic<uint64>                                                    _arrivalCount{ 0 };                       ///< 도착한 텍스처 수(`getLoadedCount`)
        atomic<uint64>                                                    _generation{ 0 };                         ///< 키가 가리키는 텍스처나 그 GPU 자원이 바뀔 때 오른다(`getGeneration`)
        TextureStreamingRetireList                                        _retired;                                 ///< 바꿔 끼운 옛 GPU 자원(`releaseRetiredTextures` 가 해제한다)
        atomic<int32>                                                     _qualityMipDrop{ 0 };                     ///< 텍스처 품질이 버리는 위쪽 밉 수 — 게임 스레드가 뜬 사본(`refreshQualitySettings`)이라 워커 · 렌더 스레드는 이것만 읽는다
        vector<string> _listUpgrading                                     SW_GUARDED_BY( _streamingMutex );         ///< 위쪽 밉 업로드를 제출했고 끝남 확인을 기다리는 텍스처의 키(`updateStreaming` 이 폴링한다)
        unordered_map<string, TextureStreamingDemand> _mapStreamingDemand SW_GUARDED_BY( _streamingMutex );         ///< 이번 프레임에 알린 요구(`recordStreamingDemand`, `_streamingMutex`) — `updateStreaming` 이 꺼내 항목의 필요한 밉에 적고 줄을 정렬한다
        /// 아래 다섯은 렌더 스레드의 `updateStreaming` 만 쓴다(잠금 없음). 프레임마다 지역으로 만들면 스트리밍 텍스처 수만큼 힙을 잡았다 놓으므로 용량을 남겨 쓴다.
        unordered_map<string, TextureStreamingDemand> _mapScratchFrameDemand; ///< `_mapStreamingDemand` 와 맞바꿔 꺼낸 요구(버킷 배열을 프레임을 넘어 재사용)
        vector<TextureStreamingCandidate>             _listScratchCandidate;
        vector<const string*>                         _listScratchCandidateKey;
        vector<uint8>                                 _listScratchCandidateDemoted;
        vector<TextureStreamingDecision>              _listScratchDecision;

        /** @brief `submitRegionUpdate` 의 결과: 올림 · 다음 프레임에 다시(`Busy` 이면 이번 차례의 나머지도 미룬다) · 버림. */
        ENUM()
        enum class RegionFlushResult : uint8
        {
            Uploaded,
            Retry,
            RetryBusy,
            Dropped,
        };

        /** @brief 구간 갱신 하나를 CPU 원본 또는 GPU 텍스처에 냅니다(`flushRegionUpdates` 의 요청 하나 내기). `Busy` · `Rejected` 규칙은 그 함수 머리 주석에 있다. */
        RegionFlushResult submitRegionUpdate( RegionUpdate& update, IRHIDevice* pDevice )
        {
            // 올리는 동안 같은 텍스처를 놓거나 다시 올리지 못하게 읽기 잠금을 쥔다(release · reload 는 쓰기 잠금을 잡는다).
            const ScopedDeferredLog        deferredLog;
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            const auto                     it     = _entryTable.find( update._key );
            Texture2D*                     pFound = it != _entryTable.end() ? it->second._texture.get() : nullptr;
            RHITextureRegionUploadDesc     desc{};
            desc._pData     = update._rgbaBytes.data();
            desc._sizeBytes = static_cast<uint32>( update._rgbaBytes.size() );
            desc._x         = update._x;
            desc._y         = update._y;
            desc._width     = update._width;
            desc._height    = update._height;
            // CPU 텍스처는 GPU 에 없어도 원본을 고친다. 올리는 중이면 다음 프레임으로 미룬다(그 스레드가 원본을 읽고 있다).
            if ( pFound != nullptr && pFound->hasCPUBytes() )
            {
                if ( it->second._bLoading )
                    return RegionFlushResult::Retry;
                const RHISubmitResult written = pFound->writeCPUBytes( pDevice, desc );
                if ( written == RHISubmitResult::Accepted )
                    return RegionFlushResult::Uploaded;
                // 원본은 이미 고쳤다 — 다음 프레임에 같은 구간을 다시 쓰고 낸다(같은 바이트라 원본은 그대로다).
                if ( written == RHISubmitResult::Busy )
                    return RegionFlushResult::RetryBusy;
                SW_LOG_ERROR_ID( "TextureCache.RegionUpdateCPUTexture", "Region update for CPU texture %# rejected (%#,%# %#x%#) - dropped", update._key.c_str(), update._x, update._y, update._width, update._height );
                return RegionFlushResult::Dropped;
            }
            const bool bResident = pFound != nullptr && it->second._bPublished && it->second._bLoading == false && pFound->isRHIValid();
            if ( bResident == false || pDevice == nullptr )
            {
                SW_LOG_WARNING_ID( "TextureCache.RegionUpdateTextureDropped", "Region update for texture %# dropped - the texture is not resident", update._key.c_str() );
                return RegionFlushResult::Dropped;
            }
            const Texture2D& texture    = *pFound;
            const RHIFormat  byteLayout = RHIFormatInfo::toLinear( texture.getFormat() ); // sRGB 짝은 바이트 배치가 같다. 바이트는 원본 그대로(sRGB 부호 값)라 sRGB 텍스처에도 맞다
            if ( byteLayout == RHIFormat::B8G8R8A8_UNORM )
            {
                if ( update._bSwappedToBgra == false )
                {
                    for ( size_t offset = 0; offset + 3 < update._rgbaBytes.size(); offset += 4 )
                    {
                        std::swap( update._rgbaBytes[offset], update._rgbaBytes[offset + 2] );
                    }
                    update._bSwappedToBgra = true;
                }
            }
            else if ( byteLayout != RHIFormat::R8G8B8A8_UNORM )
            {
                SW_LOG_WARNING_ID( "TextureCache.RegionUpdateTextureDropped2", "Region update for texture %# dropped - only RGBA8 and BGRA8 textures take RGBA8 bytes", update._key.c_str() );
                return RegionFlushResult::Dropped;
            }
            const RHITransferSubmit submit = pDevice->submitTextureRegionUpload( texture.getHandle(), desc );
            if ( submit._result == RHISubmitResult::Busy )
                return RegionFlushResult::RetryBusy;
            if ( submit.isAccepted() )
                return RegionFlushResult::Uploaded;
            SW_LOG_ERROR_ID( "TextureCache.RegionUpdateTextureRejected", "Region update for texture %# rejected by the RHI (%#,%# %#x%#) - dropped", update._key.c_str(), update._x, update._y, update._width, update._height );
            return RegionFlushResult::Dropped;
        }

        /**
         * @brief 위쪽 밉을 기다리는 줄에 밉 요청을 넣습니다(로드 작업의 완료 단계). 줄은 바이트를 쥐지 않는다 — 항목에 파일 구간과 읽을 경로만 적고, 올릴 때 범위로 다시 읽는다(MR-2).
         * @details 언리얼 `FRenderAssetStreamingManager` 의 대기 줄도 "어느 텍스처의 어느 밉" 만 든다(`FTexture2DStreamIn_IO` 가 그때 벌크 데이터를 오프셋으로 읽는다).
         */
        void queueMipRequest( const string& key, TextureMipLayout layout, string readPath )
        {
            const uint32 firstMip = Texture2D::computeStreamInFirstMip( layout, _qualityMipDrop.load( std::memory_order_relaxed ) );
            const uint32 mipCount = static_cast<uint32>( layout._listMip.size() ) - firstMip;
            {
                UniqueLock<shared_mutex> lock{ _mutex };
                const auto               it = _entryTable.find( key );
                if ( it == _entryTable.end() )
                    return;
                it->second._mipLayout   = std::move( layout );
                it->second._mipReadPath = std::move( readPath );
            }
            ScopedLock<mutex> lock{ _streamingMutex };
            _listStreamingUpgrade.push_back( TextureMipRequest{ key, firstMip, mipCount, Priority::Lowest } );
        }

        /** @brief 참조를 하나 놓습니다. 0 이 되어 표가 지우면 GPU 자원까지 해제하고, 유예 대상은 `collectUnused` 가 해제합니다(`TextureCache::release` · 로드 작업 소멸). */
        void releaseReference( const string& key, IRHIDevice* pDevice )
        {
            // GPU 자원은 잠금을 놓은 뒤 내린다(장치 호출 — 잠금은 잎 잠금, 결정 5-3). 표에서 지우는 항목은 텍스처를 꺼내고, 표에 남는 고정(CPU) 항목은
            // 진행 중 표시(`_bLoading`)를 세워 그사이 acquire 가 기다리게 한 뒤 내리고 다시 잠가 표시를 내린다(`reload` 와 같은 순서).
            unique_ptr<Texture2D> pErased;
            Texture2D*            pPinned  = nullptr;
            AssetReferenceRelease released = AssetReferenceRelease::NotFound;
            {
                UniqueLock<shared_mutex> lock{ _mutex };
                // 올리는 중(acquire · reload · 스트리밍)이면 표가 지우지 않는다(`Deferred`) — 그 스레드가 끝날 때 `eraseIfUnused` 로 정리한다.
                released = _entryTable.releaseReference( key, pErased );
                // CPU 텍스처는 원본을 남긴다 — 소유자가 `releaseCPUTexture` 로 지운다.
                if ( released == AssetReferenceRelease::Pinned )
                {
                    const EntryTable::iterator it = _entryTable.find( key );
                    if ( it->second._texture == nullptr )
                        return;
                    it->second._bLoading = true;
                    pPinned              = it->second._texture.get();
                }
            }
            if ( released == AssetReferenceRelease::OverReleased )
                SW_LOG_WARNING_ID( "TextureCache.TextureReleasedMoreTimes", "Texture '%#' was released more times than acquired - ignoring.", key.c_str() );
            if ( pErased != nullptr )
                pErased->releaseRHI( pDevice );
            if ( pPinned == nullptr )
                return;
            pPinned->releaseUnused( pDevice );
            clearLoadingFlag( key, pDevice ); // 내리는 사이 소유자가 `releaseCPUTexture` 했으면 여기서 지운다
        }

        /**
         * @brief 텍스처 번호 @p index 를 누락 체커로 다시 묶습니다(올리다 실패 — 그 번호를 쥔 머티리얼이 옛 텍스처 · 빈 칸을 그리지 않게, R-6).
         * @details 디바이스를 쓰는 스레드에서 부른다(등록표를 바꾼다). 체커가 없으면(엔진 서비스 없음) 오류를 남기고 번호를 놓은 뒤 false 다.
         */
        bool pointAtMissingChecker( IRHIDevice& device, RHITextureSRVIndex index, const string& key ) const
        {
            device.activateReservedBindlessTextures(); // 예약만 하고 아직 살리지 않은 번호일 수 있다
            const Texture2D* const pMissing = _pMissingPlaceholder.load( std::memory_order_acquire );
            const bool             bChecker = pMissing != nullptr && pMissing->isRHIValid();
            if ( bChecker && device.rebindBindlessTexture( index, pMissing->getHandle() ) )
                return true;
            SW_LOG_ERROR_ID( "TextureCache.MissingCheckerRebindFailed", "TextureCache: the bindless index %# of '%#' could not point at the missing-texture checker - releasing it", index.getValue(), key.c_str() );
            device.releaseBindlessIndex( index );
            return false;
        }

        /** @brief 다시 만들다 실패한 @p texture 가 지키던 번호를 누락 체커로 다시 묶습니다. 번호는 해제 줄로 간 옛 텍스처를 가리킨다. 텍스처는 그 번호를 계속 지키고, 묶지 못해 놓았으면 내려놓는다(R-6). */
        void pointKeptSRVAtMissingChecker( IRHIDevice& device, Texture2D& texture, const string& key ) const
        {
            const RHITextureSRVIndex kept = texture.getKeptSRV();
            if ( kept != kInvalidDescriptorIndex && pointAtMissingChecker( device, kept, key ) == false )
                (void)texture.takeKeptSRV(); // 놓았다
        }

        /**
         * @brief 잠금 밖에서 다시 만들거나 내린 항목 @p key 의 진행 중 표시를 내리고 기다리는 쪽을 깨웁니다(`reload` · `resizeRenderTarget` · 고정 항목 내리기).
         * @details 그사이 마지막 참조가 놓였으면 여기서 항목을 지운다. GPU 자원은 잠금을 놓은 뒤 놓는다(장치 호출, 잠금은 잎 잠금, 결정 5-3). 지키던 번호도 함께 놓는다.
         */
        void clearLoadingFlag( const string& key, IRHIDevice* pDevice )
        {
            unique_ptr<Texture2D> pErased;
            {
                UniqueLock<shared_mutex>   lock{ _mutex };
                const EntryTable::iterator it = _entryTable.find( key );
                SW_ASSERT( it != _entryTable.end() && it->second._bLoading );
                it->second._bLoading = false;
                (void)_entryTable.eraseIfUnused( it, pErased );
            }
            if ( pErased != nullptr )
                pErased->releaseRHI( pDevice );
            _cvLoaded.notify_all();
        }

        /** @brief 로드 작업이 완료 단계에 들어섭니다. `request` 가 잠금 밖에서 예약 중인 번호가 있으면 붙을 때까지 기다리고, 그 뒤로는 새 예약을 막습니다(`finishLoad` 가 푼다). */
        void markCompleting( const string& key )
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            for ( ;; )
            {
                // 로드 중 항목은 지워지지 않는다. 기다리는 사이 다른 키가 표에 들어 반복자가 바뀔 수 있어 매번 다시 찾는다.
                const EntryTable::iterator it = _entryTable.find( key );
                SW_ASSERT( it != _entryTable.end() && it->second._bLoading );
                if ( it->second._bReservingSRV == false )
                {
                    it->second._bCompleting = true;
                    return;
                }
                _cvLoaded.wait( lock );
            }
        }

        /**
         * @brief 로드 작업의 완료 단계가 끝났음을 항목에 적습니다. 성공하면 공개하고 로드 작업 몫의 참조를 하나 셉니다. 실패하면 아무도 쥐지 않은 항목을 지웁니다.
         * @details 진행 중 표시를 내리는 곳은 여기 하나다 — 로드 단계가 실패해도 완료 단계를 거쳐 여기로 온다(`TextureLoadOperation` 머리말).
         */
        void finishLoad( const string& key, bool bReady )
        {
            unique_ptr<Texture2D> pFailed; // 아무도 쥐지 않은 실패 항목의 텍스처 — 잠금을 놓은 뒤 사라진다
            {
                UniqueLock<shared_mutex>   lock{ _mutex };
                const EntryTable::iterator it = _entryTable.find( key );
                SW_ASSERT( it != _entryTable.end() && it->second._bLoading );
                EntryTable::Slot& entry = it->second;
                entry._bLoading         = false;
                entry._bCompleting      = false;
                entry._pLoadOperation   = weak_ptr<TextureLoadOperation>{};
                if ( bReady )
                {
                    entry._bPublished = true;
                    _entryTable.addReference( entry );
                }
                else
                {
                    (void)_entryTable.eraseIfUnused( it, pFailed );
                }
            }
            _arrivalCount.fetch_add( 1, std::memory_order_release ); // 실패도 센다 — 번호가 로드 중 텍스처에서 누락 체커로 바뀌었다
            _generation.fetch_add( 1, std::memory_order_release );
            _cvLoaded.notify_all();
        }
    };

    namespace
    {
        // 텍스처 캐시가 만들 때 한 번 읽는 변수 — 익명 이름공간이라 로드 워커 · 렌더 스레드가 도는 다른 번역 단위는 이름을 볼 수 없다(사본 `Impl::_qualityMipDrop` 만 읽는다).

        /**
         * @brief 텍스처를 읽을 때 버리는 위쪽 밉 수입니다. 사용자 설정 `graphics.textureQuality` 선택지의 `targetValue` 가 넣는다(`engine.settings.xml`, 다시 시작해야 반영).
         * @details Graphics 가 UserSettings 보다 아래 층이라 이 변수는 읽는 쪽인 여기에 둔다(설정은 이름으로 넣는다). 언리얼 `r.Streaming.MipBias` 처럼 기동 때 정한다.
         */
        SW_GLOBAL_VARIABLE( int32, gv_textureMipDrop, 0, "텍스처를 읽을 때 버리는 위쪽 밉 수 (사용자 설정 graphics.textureQuality 의 targetValue, 다시 시작해야 반영)" );

        /** @struct TextureCacheInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct TextureCacheInternal
        {
            /**
             * @brief 다음 프레임(바퀴)의 요구를 받도록 표를 되돌립니다. 지난번에 알림이 있던 열쇠는 남겨(글을 다시 만들지 않는다) 요구만 지우고, 없던 열쇠는 지웁니다.
             * @details 남은 빈 요구(화면 크기 0)는 `merge` 의 항등원이고, 읽는 쪽은 "알림 없음" 으로 본다.
             */
            static void resetTable( unordered_map<string, TextureStreamingDemand>& mapDemand )
            {
                for ( auto it = mapDemand.begin(); it != mapDemand.end(); )
                {
                    if ( it->second._screenSize <= 0.0f )
                    {
                        it = mapDemand.erase( it );
                        continue;
                    }
                    it->second = TextureStreamingDemand{};
                    ++it;
                }
            }

            /** @brief 열쇠 @p cacheKey 의 요구에 @p demand 를 합칩니다. 처음 보는 열쇠만 글을 만듭니다. */
            static void mergeInto( unordered_map<string, TextureStreamingDemand>& mapDemand, string_view cacheKey, const TextureStreamingDemand& demand )
            {
                const auto it = ContainerUtil::find( mapDemand, cacheKey );
                if ( it != mapDemand.end() )
                    it->second.merge( demand );
                else
                    mapDemand.emplace( string{ cacheKey }, demand );
            }

            /** @brief CPU 텍스처 경로(`cpu/...`)이면 true 입니다. */
            static bool isCPUTexturePath( string_view relativePath )
            {
                return StringUtil::startsWith( relativePath, string_view{ TextureCache::kCPUTexturePrefix }, TextCase::IgnoreCase );
            }
        };
    } // namespace

    TextureCache::TextureCache()
        : AssetCacheBase{ CacheTracking::counted( kAssetTypeName ) }
        , _impl{ sw::make_shared<Impl>() }
        , _renderTargetDeclarationSink{ *this }
        , _cpuTextureSerial{ 0 }
        , _mapRenderTargetDeclaration{}
    {
        refreshQualitySettings(); // 캐시는 엔진 기동(게임 스레드, 명령줄을 적용한 뒤)에 선다 — 사용자 설정은 그 뒤 프레임마다 다시 뜬다
    }

    void TextureCache::refreshQualitySettings()
    {
        // 로드 워커 · 렌더 스레드는 변수를 직접 읽지 않는다 — 게임 스레드가 여기서 뜬 사본만 본다(언리얼 콘솔 변수의 렌더 스레드 사본과 같은 생각).
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().ensureMainThread();
        _impl->_qualityMipDrop.store( gv_textureMipDrop, std::memory_order_relaxed );
    }

    TextureCache::~TextureCache() = default;

    void TextureCache::linkDevice( IRHIDevice* pDevice )
    {
        // 놓인 채 남은 텍스처는 옛 장치가 살아 있을 때 내린다.
        IRHIDevice* const pPrevious = _impl->_pBoundDevice.load( std::memory_order_acquire );
        if ( pPrevious != nullptr && pPrevious != pDevice )
            (void)collectUnused( 0 );
        // 접미사를 먼저 정한다 — 장치를 본 워커 읽기가 이 장치의 형식을 읽게 한다.
        string formatSuffix = pDevice != nullptr ? TextureFormatFamily::selectVariantSuffix( *pDevice ) : string{};
        {
            const UniqueLock<shared_mutex> lock{ _impl->_mutex };
            _impl->_formatVariantSuffix = std::move( formatSuffix );
        }
        _impl->_pBoundDevice.store( pDevice, std::memory_order_release );
        _impl->_generation.fetch_add( 1, std::memory_order_release ); // 장치 교체로 모든 텍스처의 GPU 자원이 바뀐다
    }

    IRHIDevice* TextureCache::getBoundDevice() const
    {
        return _impl->_pBoundDevice.load( std::memory_order_acquire );
    }

    void TextureCache::releasePlaceholderTextures()
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return;
        const EngineDefaultAssets& defaults = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
        // 자리를 먼저 비운다(참조가 0 이 되어 내린 텍스처를 가리키는 자리가 남지 않게). `release` 는 캐시 잠금을 잡으므로 잎 잠금(`_placeholderMutex`)을 놓은 뒤 부른다.
        bool bLoadingHeld{ false };
        bool bMissingHeld{ false };
        {
            const ScopedLock<mutex> lock{ _impl->_placeholderMutex };
            bLoadingHeld = _impl->_pLoadingPlaceholder.exchange( nullptr, std::memory_order_acq_rel ) != nullptr;
            bMissingHeld = _impl->_pMissingPlaceholder.exchange( nullptr, std::memory_order_acq_rel ) != nullptr;
        }
        if ( bLoadingHeld )
            release( defaults._loadingTexture.get() );
        if ( bMissingHeld )
            release( defaults._missingTexture.get() );
    }

    void TextureCache::ensurePlaceholderTextures()
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return; // 도구 · 테스트 — 자리 텍스처가 없으면 번호를 예약하지 않는다(업로드가 끝날 때 등록한다)
        const auto isResident = []( const Texture2D* pTexture )
        { return pTexture != nullptr && pTexture->isRHIValid(); };
        if ( isResident( _impl->_pLoadingPlaceholder.load( std::memory_order_acquire ) ) && isResident( _impl->_pMissingPlaceholder.load( std::memory_order_acquire ) ) )
            return;
        // 처음이거나 디바이스 교체로 GPU 자원을 잃었다 — 동기로 (다시) 올린다. 캐시는 자리 텍스처마다 참조 하나만 쥔다(남는 참조는 곧바로 놓는다).
        // `acquire` 는 로드를 기다리고 `acquire` · `release` 는 캐시 잠금을 잡는다. 둘 다 잎 잠금(`_placeholderMutex`) 밖에서 부르고, 잠금 안에서는 자리만 바꾼다.
        // 두 스레드가 함께 올리면 늦은 쪽이 받은 참조를 놓는다.
        const ScopedDeferredLog    deferredLog;
        const EngineDefaultAssets& defaults      = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
        const auto                 ensureStandIn = [this, &isResident]( atomic<Texture2D*>& slot, const string& path )
        {
            if ( isResident( slot.load( std::memory_order_acquire ) ) )
                return;
            Texture2D* const pAcquired = acquire( path );
            if ( pAcquired == nullptr )
            {
                // 엔진 필수 데이터다 — 없으면 예약하지 않고(머티리얼은 체커를 빌린다) 오류를 남긴다.
                SW_LOG_ERROR_ID( "TextureCache.StandInTextureMissing", "TextureCache: the stand-in texture '%#' could not be loaded - bindless indices are not reserved for loading textures", path.c_str() );
                return;
            }
            bool bExtraReference{ false };
            {
                const ScopedLock<mutex> lock{ _impl->_placeholderMutex };
                Texture2D* const        pHeld = slot.load( std::memory_order_acquire );
                if ( isResident( pHeld ) )
                {
                    bExtraReference = true; // 다른 스레드가 먼저 올렸다
                }
                else
                {
                    bExtraReference = pHeld != nullptr; // GPU 자원을 잃은 옛 자리의 참조
                    slot.store( pAcquired, std::memory_order_release );
                }
            }
            if ( bExtraReference )
                release( path );
        };
        ensureStandIn( _impl->_pLoadingPlaceholder, defaults._loadingTexture.get() );
        ensureStandIn( _impl->_pMissingPlaceholder, defaults._missingTexture.get() );
    }

    string TextureCache::getFormatVariantSuffix() const
    {
        const ScopedSharedLock<shared_mutex> lock{ _impl->_mutex };
        return _impl->_formatVariantSuffix;
    }

    TextureHandle TextureCache::request( string_view relativePath, TaskExecutionThread placement, TextureStreamingGroup group )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        IRHIDevice* const     pDevice = _impl->_pBoundDevice.load( std::memory_order_acquire );
        const string          key     = AssetIndex::toCacheKey( relativePath );
        if ( key.empty() || pDevice == nullptr )
        {
            shared_ptr<TextureLoadOperation> pFailed = TextureLoadOperation::create( key, pDevice, TextureLoadOperation::Source::File, nullptr, _impl );
            pFailed->markFailedWithoutLoad( key.empty() ? "the texture path is empty" : "there is no device to upload to" );
            return TextureHandle{ std::move( pFailed ) };
        }

        // 비동기 요청은 자리 텍스처를 먼저 올려 둔다(잠금 밖 — 동기 `acquire` 로 올린다). 새 항목의 번호가 처음 가리킬 텍스처다(R-6).
        if ( placement == TaskExecutionThread::Worker )
            ensurePlaceholderTextures();
        Texture2D* const pLoadingStandIn = _impl->_pLoadingPlaceholder.load( std::memory_order_acquire );
        // 번호를 예약해 로드 중 텍스처를 가리키게 한다 — 업로드가 끝나면 같은 번호를 진짜 텍스처로 다시 묶는다(R-6). 동기 요청도 자리 텍스처가 이미 있으면 예약한다 — 그 로드를
        // 기다리던 비동기 요청이 번호 없는 로드를 받지 않게. 장치가 바뀌면 진행 중이던 로드의 번호는 옛 장치와 함께 갔다 — 새 장치의 요청이 그 로드를 이어받을 때 다시 예약한다.
        // 예약은 장치 호출이라 잠금 밖에서 한다(잠금은 잎, `releaseReference` 와 같다). 잠금 안에서 항목에 `_bReservingSRV` 를 세워 같은 키의 다른 요청은 기다렸다가
        // 번호가 붙은 텍스처를 받고, 로드 작업의 완료(`markCompleting`)도 예약이 끝난 뒤에 지키는 번호를 읽는다.
        const auto needsStableSRV = [pLoadingStandIn]( const Texture2D& texture )
        {
            return pLoadingStandIn != nullptr && pLoadingStandIn != &texture && pLoadingStandIn->isRHIValid() && texture.getStableSRV() == kInvalidDescriptorIndex;
        };

        // 디스크 읽기와 GPU 생성은 잠금 밖에서 한다. 잠금 안에서는 "진행 중" 표시(_bLoading)와 그 로드의 로드 작업만 적고, 같은 키를 동시에
        // 원한 쪽은 같은 로드 작업을 받는다(이중 생성 없음). Texture2D 는 unique_ptr 이라 맵이 원소를 옮겨도 주소가 그대로다. 진행 중인 항목은
        // release · 실패 정리가 지우지 않는다.
        UniqueLock<shared_mutex>     lock{ _impl->_mutex };
        Texture2D*                   pTexture = nullptr;
        TextureLoadOperation::Source source   = TextureLoadOperation::Source::File;
        // 잠금을 쥔 채 부르고, 예약하는 동안만 잠금을 놓는다. 그사이 같은 키의 요청과 완료는 표시를 보고 기다리므로 로드 중인 항목은 그대로 있다.
        // 분석은 람다가 잡은 `lock` 이 이미 쥔 잠금인 것을 모른다(놓고 다시 잡는 짝은 위 규칙이 지킨다).
        const auto reserveStableSRVUnlocked = [this, pDevice, pLoadingStandIn, &key, &lock]( Texture2D& texture ) SW_NO_THREAD_SAFETY_ANALYSIS
        {
            _impl->_entryTable.getOrCreate( key )._bReservingSRV = true;
            lock.unlock();
            const RHITextureSRVIndex reserved = pDevice->reserveBindlessTexture( pLoadingStandIn->getHandle() );
            if ( reserved != kInvalidDescriptorIndex )
                texture.attachReservedSRV( reserved, pDevice );
            else
                SW_LOG_ERROR_ID( "TextureCache.ReserveBindlessFailed", "TextureCache: no bindless index could be reserved for '%#' - materials sample the missing-texture checker instead", key.c_str() );
            lock.lock();
            _impl->_entryTable.getOrCreate( key )._bReservingSRV = false;
            _impl->_cvLoaded.notify_all();
        };
        for ( ;; )
        {
            const auto it = _impl->_entryTable.find( key );
            if ( it == _impl->_entryTable.end() )
            {
                // CPU 텍스처는 원본이 있어야 만든다 — 소유자가 이미 놓았다.
                if ( TextureCacheInternal::isCPUTexturePath( key ) )
                {
                    lock.unlock();
                    shared_ptr<TextureLoadOperation> pFailed = TextureLoadOperation::create( key, pDevice, TextureLoadOperation::Source::CPUBytes, nullptr, _impl );
                    pFailed->markFailedWithoutLoad( "the CPU texture was already released by its owner" );
                    return TextureHandle{ std::move( pFailed ) };
                }
                Impl::Entry& entry    = _impl->_entryTable.getOrCreate( key );
                entry._texture        = make_unique<Texture2D>();
                entry._bLoading       = true;
                entry._streamingGroup = group;
                pTexture              = entry._texture.get();
                break;
            }
            Impl::EntryTable::Slot& entry = it->second;
            if ( group == TextureStreamingGroup::NeverStream )
                entry._streamingGroup = TextureStreamingGroup::NeverStream; // 누군가 밉 전부가 필요하다 — 내리지 않는다(내렸으면 다음 스트리밍이 되올린다)
            if ( entry._bLoading )
            {
                shared_ptr<TextureLoadOperation> pInFlight = entry._pLoadOperation.lock();
                // 다른 요청이 번호를 예약하는 중이거나 로드가 끝나는 중이면 기다린다 — 끝나면 번호가 붙었거나 항목이 공개 · 정리됐다.
                const bool bReservingOrCompleting = entry._bReservingSRV || entry._bCompleting;
                if ( pInFlight != nullptr && bReservingOrCompleting == false )
                {
                    // 기다린 쪽이 완료를 이 디바이스로 실행한다 — 앞선 요청의 디바이스는 내려갔을 수 있다(펌프 없는 테스트의 디바이스 차례).
                    pInFlight->_pDevice.store( pDevice, std::memory_order_release );
                    Texture2D& texture = *entry._texture;
                    if ( needsStableSRV( texture ) )
                        reserveStableSRVUnlocked( texture );
                    getCacheStats().recordHit();
                    return TextureHandle{ std::move( pInFlight ) };
                }
                // 로드 작업이 아닌 길(`reload` · `resizeRenderTarget`, 디바이스 스레드)이 올리는 중이거나, 위의 예약 · 완료가 진행 중이다. 짧게 기다린다.
                _impl->_cvLoaded.wait( lock );
                continue;
            }
            if ( entry._texture->isRHIValid() )
            {
                // 캐시 적중 — 단계를 거치지 않고 참조를 쥔 `Ready` 로드 작업을 준다.
                _impl->_entryTable.addReference( entry );
                shared_ptr<TextureLoadOperation> pReady = TextureLoadOperation::create( key, pDevice, TextureLoadOperation::Source::File, entry._texture.get(), _impl );
                pReady->_bHoldsReference                = SW_TRUE;
                pReady->markReadyWithoutLoad();
                getCacheStats().recordHit();
                return TextureHandle{ std::move( pReady ) };
            }
            // 들고는 있지만 GPU 자원이 없다(리로드 실패 · CPU 텍스처의 참조가 0 이 되어 내린 뒤) — 같은 객체에 다시 올린다.
            entry._bLoading = true;
            pTexture        = entry._texture.get();
            break;
        }

        // 여기까지 왔으면 새로 읽거나 올려야 한다(없던 항목이거나 GPU 자원이 내려간 항목) — 실패다.
        getCacheStats().recordMiss();
        // 렌더 텍스처는 파일이 없다. 알린 크기(없으면 기본)로 렌더 타깃을 만든다. CPU 텍스처는 자기 원본을 올린다.
        if ( isRenderTargetPath( key ) )
            source = TextureLoadOperation::Source::RenderTarget;
        else if ( pTexture->hasCPUBytes() )
            source = TextureLoadOperation::Source::CPUBytes;
        shared_ptr<TextureLoadOperation> pOperation = TextureLoadOperation::create( key, pDevice, source, pTexture, _impl );
        // 비동기 로드(씬의 머티리얼)는 아래쪽 밉부터 — 위쪽 밉은 렌더 스레드가 뒤에 업로드한다. 동기 로드(도구 · 미리보기)는 받는 자리에서 밉 전부를 쓴다.
        const bool bStreamed   = placement == TaskExecutionThread::Worker && _impl->_entryTable.getOrCreate( key )._streamingGroup == TextureStreamingGroup::Streamable;
        pOperation->_residency = bStreamed ? TextureResidency::StreamingBase : TextureResidency::Full;
        if ( source == TextureLoadOperation::Source::RenderTarget )
        {
            const auto declarationIter = _mapRenderTargetDeclaration.find( key );
            if ( declarationIter != _mapRenderTargetDeclaration.end() )
            {
                pOperation->_renderTargetWidth  = declarationIter->second._width;
                pOperation->_renderTargetHeight = declarationIter->second._height;
                pTexture->setRenderTargetColorSpace( declarationIter->second._colorSpace ); // 만드는 단계(`beginRenderTarget`)가 이 값을 넘긴다
            }
        }
        Impl::EntryTable::Slot& newEntry = _impl->_entryTable.getOrCreate( key );
        newEntry._pLoadOperation         = pOperation;
        if ( needsStableSRV( *pTexture ) )
            reserveStableSRVUnlocked( *pTexture ); // 로드를 시작하기 전이라 완료와 겹치지 않는다
        lock.unlock();

        AssetLoadOperation::startLoad( pOperation, placement );
        return TextureHandle{ std::move( pOperation ) };
    }

    Texture2D* TextureCache::acquire( string_view relativePath )
    {
        const TextureHandle handle = request( relativePath, TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream );
        // 기다림이 계약이다 — `acquire` 는 포인터를 바로 돌려주는 동기 API 이고, 기다리지 않을 호출자는 `request` 핸들을 들고 뒤 프레임에 본다.
        const shared_ptr<Texture2D> pTexture = handle.wait();
        if ( pTexture == nullptr )
            return nullptr;
        // 핸들 몫의 참조는 이 함수를 나가며 놓인다 — 돌려주는 포인터 몫(짝 `release`)을 하나 더 센다. 핸들이 쥐고 있으므로 항목은 있다.
        const string&            key = handle.getPath(); // `request` 가 이미 정규화한 열쇠다(로드 작업의 경로) — 다시 정규화하지 않는다
        UniqueLock<shared_mutex> lock{ _impl->_mutex };
        const auto               it = _impl->_entryTable.find( key );
        SW_ASSERT( it != _impl->_entryTable.end() );
        _impl->_entryTable.addReference( it->second );
        return pTexture.get();
    }

    uint32 TextureCache::completePendingLoads( IRHIDevice* pDevice, const FrameCountLimit maxCount )
    {
        // 업로드 전용 계측: 펌프 CPU 시간, 프레임당 제출 · 폴링 · 대기 수.
        SW_PROFILE_SCOPE( "RT.TextureUpload.poll" );
        return processPendingLoads( pDevice, maxCount.getMaxCount(), AsyncWait::Poll );
    }

    uint32 TextureCache::flushPendingLoads( IRHIDevice* pDevice )
    {
        if ( pDevice == nullptr )
            return 0;
        uint32 completedCount = 0;
        for ( ;; )
        {
            completedCount += processPendingLoads( pDevice, UINT32_MAX, AsyncWait::Block );
            ScopedLock<mutex> lock{ _impl->_awaitingMutex };
            if ( _impl->_listAwaitingUpload.empty() && _impl->_listUploading.empty() )
                return completedCount;
        }
    }

    uint32 TextureCache::processPendingLoads( IRHIDevice* pDevice, uint32 maxCount, AsyncWait asyncWait )
    {
        if ( pDevice == nullptr )
            return 0;
        // 0) 예약한 번호를 살린다 — 이번에 끝나는 로드가 그 번호를 다시 묶는다(R-6). 프레임 시작도 살리지만 차단 판(`flushPendingLoads`)은 프레임 밖에서도 돈다.
        pDevice->activateReservedBindlessTextures();
        // 1) 이미 제출한 로드의 끝남 확인 — 값싼 폴링이라 상한 없이 모두 한다. 끝나지 않은 로드 작업은 `onUploadSubmitted` 가 목록에 다시 넣는다.
        vector<shared_ptr<TextureLoadOperation>> listUploading;
        {
            ScopedLock<mutex> lock{ _impl->_awaitingMutex };
            listUploading.swap( _impl->_listUploading );
        }
        uint32 completedCount = 0;
        if ( asyncWait == AsyncWait::Poll )
            SW_PROFILE_COUNT( "RT.TextureUpload.polled", listUploading.size() );
        for ( const shared_ptr<TextureLoadOperation>& pOperation : listUploading )
        {
            pOperation->_pDevice.store( pDevice, std::memory_order_release );
            // 다른 스레드의 `wait()` 가 이미 집었으면 건너뛴다(집은 쪽이 끝낸다).
            (void)pOperation->runUploadPollIfPending( asyncWait );
        }
        // 폴링이 끝낸 수는 로드 작업이 `Done` 이 된 것을 센다(아직 `Loading` 인 것은 목록에 남아 있다).
        for ( const shared_ptr<TextureLoadOperation>& pOperation : listUploading )
        {
            if ( pOperation->getState() != AsyncLoadState::Pending )
                ++completedCount;
        }

        // 2) 새로 제출한다 — 프레임당 상한은 제출 수다.
        vector<shared_ptr<TextureLoadOperation>> listOperation;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _impl->_awaitingMutex };
            const size_t            takeCount = MathUtil::min( static_cast<size_t>( maxCount ), _impl->_listAwaitingUpload.size() );
            if ( asyncWait == AsyncWait::Poll )
                SW_PROFILE_COUNT( ProfileKey::kTextureUploadWaiting.c_str(), _impl->_listAwaitingUpload.size() - takeCount ); // 프레임 상한에 밀려 다음 프레임으로 넘어간 수
            if ( takeCount == 0 )
                return completedCount;
            listOperation.assign( std::make_move_iterator( _impl->_listAwaitingUpload.begin() ), std::make_move_iterator( _impl->_listAwaitingUpload.begin() + static_cast<ptrdiff_t>( takeCount ) ) );
            _impl->_listAwaitingUpload.erase( _impl->_listAwaitingUpload.begin(), _impl->_listAwaitingUpload.begin() + static_cast<ptrdiff_t>( takeCount ) );
        }
        // 이미 다른 스레드가 기다리며(`wait`) 올렸으면 건너뛴다 — 완료 단계는 먼저 집은 쪽 하나만 실행한다.
        for ( size_t index = 0; index < listOperation.size(); ++index )
        {
            const shared_ptr<TextureLoadOperation>& pOperation = listOperation[index];
            if ( asyncWait == AsyncWait::Poll && pDevice->isUploadBudgetSpent() )
            {
                // 이 프레임의 업로드 바이트 예산(텍스처 · 버퍼 공용)을 다 썼다 — 나머지는 순서를 지켜 앞에 되돌려 놓고 다음 프레임에 낸다.
                ScopedLock<mutex> lock{ _impl->_awaitingMutex };
                _impl->_listAwaitingUpload.insert( _impl->_listAwaitingUpload.begin(), std::make_move_iterator( listOperation.begin() + static_cast<ptrdiff_t>( index ) ), std::make_move_iterator( listOperation.end() ) );
                break;
            }
            pOperation->_pDevice.store( pDevice, std::memory_order_release );
            if ( pOperation->runCompletionIfPending() == false )
                continue;
            if ( asyncWait == AsyncWait::Poll )
                SW_PROFILE_COUNT( "RT.TextureUpload.submitted", 1 );
            // `Busy`(스테이징이 참)면 로드 작업이 스스로 대기 목록으로 돌아갔다 — 이 프레임의 나머지도 같은 이유로 못 내므로 순서를 지켜 앞에 되돌려 놓고 멈춘다.
            if ( pOperation->isAwaitingCompletion() == false )
                continue;
            ScopedLock<mutex> lock{ _impl->_awaitingMutex };
            _impl->_listAwaitingUpload.insert( _impl->_listAwaitingUpload.begin(), std::make_move_iterator( listOperation.begin() + static_cast<ptrdiff_t>( index ) + 1 ), std::make_move_iterator( listOperation.end() ) );
            break;
        }
        return completedCount;
    }

    uint32 TextureCache::updateStreaming( IRHIDevice* pDevice, const TextureStreamingBudget& budget, const FrameCountLimit maxUpgrades )
    {
        const uint32 maxCount = maxUpgrades.getMaxCount();
        if ( pDevice == nullptr )
            return 0;
        const bool bFinishThisFrame = DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();
        uint32     upgradedCount    = 0;
        // 항목의 올리는 중 표시를 내리고 결과를 반영한다 — 마지막 참조가 그사이 놓였으면 표에서 지우고 잠금 밖에서 내린다(`reload` 와 같다).
        const auto completeUpgrade = [this, pDevice, &upgradedCount]( const string& key, bool bUpgraded, const RHIBindlessTexture& retired )
        {
            unique_ptr<Texture2D> pErased;
            {
                UniqueLock<shared_mutex> lock{ _impl->_mutex };
                const auto               it = _impl->_entryTable.find( key );
                SW_ASSERT( it != _impl->_entryTable.end() && it->second._bUpgrading );
                it->second._bUpgrading = false;
                if ( bUpgraded )
                {
                    _impl->_retired.add( pDevice, retired );
                    _impl->_generation.fetch_add( 1, std::memory_order_release ); // 핸들이 새 밉 구성의 것으로 바뀌었다(옛 것은 위에서 해제 줄로 갔다)
                    it->second._streamingReservation.commitChange();              // 새 크기가 옛 크기를 대신한다
                    it->second._framesSinceChange = 0;
                }
                else
                {
                    it->second._streamingReservation.abandonChange(); // 옛 밉 그대로다 — 새 크기의 예약만 돌려주고 지금 크기는 그대로 센다
                }
                (void)_impl->_entryTable.eraseIfUnused( it, pErased );
            }
            if ( pErased != nullptr )
                pErased->releaseRHI( pDevice );
            // 밉을 올려도 SRV 번호는 그대로다(`rebindBindlessTexture`, R-6). 그래서 머티리얼은 다시 묶지 않는다.
            if ( bUpgraded )
                ++upgradedCount;
            _impl->_cvLoaded.notify_all();
        };

        // 1) 이미 제출한 위쪽 밉 업로드의 끝남 확인 — 값싼 폴링이라 상한 없이 모두 한다(`finishStreamIn`). 끝나지 않은 것은 줄에 남는다.
        vector<string> listInFlight;
        {
            ScopedLock<mutex> lock{ _impl->_streamingMutex };
            listInFlight.swap( _impl->_listUpgrading );
        }
        vector<string> listStillPending;
        for ( const string& key : listInFlight )
        {
            Texture2D* pTexture = nullptr;
            {
                ScopedSharedLock<shared_mutex> lock{ _impl->_mutex };
                const auto                     it = _impl->_entryTable.find( key );
                if ( it == _impl->_entryTable.end() || it->second._texture == nullptr ) // 캐시를 비웠다(종료)
                    continue;
                pTexture = it->second._texture.get(); // 올리는 중 표시가 항목을 지킨다
            }
            RHIBindlessTexture   retired{};
            const AsyncLoadState status = pTexture->finishStreamIn( pDevice, bFinishThisFrame ? AsyncWait::Block : AsyncWait::Poll, retired );
            if ( status == AsyncLoadState::Pending )
            {
                listStillPending.push_back( key );
                continue;
            }
            completeUpgrade( key, status == AsyncLoadState::Ready, retired );
        }
        if ( listStillPending.empty() == false )
        {
            ScopedLock<mutex> lock{ _impl->_streamingMutex };
            _impl->_listUpgrading.insert( _impl->_listUpgrading.end(), std::make_move_iterator( listStillPending.begin() ), std::make_move_iterator( listStillPending.end() ) );
        }
        if ( maxCount == 0 )
            return upgradedCount;

        SW_PROFILE_SCOPE( "RT.TextureStreaming" );
        SW_PROFILE_COUNT( ProfileKey::kTextureStreamingPoolBytes.c_str(), _impl->_streamingPool.getUsedBytes() );

        // 1') 이번 프레임의 요구(화면 크기)를 항목에 적고, 정책(`TextureStreamingPolicy`)이 고른 내리기 · 다시 올리기를 줄 앞에 넣는다(R6-6).
        unordered_map<string, TextureStreamingDemand>& mapFrameDemand = _impl->_mapScratchFrameDemand;
        TextureCacheInternal::resetTable( mapFrameDemand ); // 지난 프레임에 쓴 것 — 열쇠 글은 남겨 다시 만들지 않는다
        {
            ScopedLock<mutex> lock{ _impl->_streamingMutex };
            std::swap( mapFrameDemand, _impl->_mapStreamingDemand ); // sw::unordered_map 은 멤버 swap 이 없다 — 이동 생성 · 대입으로 바꾼다
        }
        unordered_map<string, uint8> mapDemotionKey; ///< 이번에 내리기로 한 키 — 줄에서 먼저 낸다(풀을 비워 올리기가 들어온다)
        if ( budget._viewHeightPixels > 0 )
            collectStreamingDecisions( mapFrameDemand, budget, mapDemotionKey );

        // 2) 다 읽은 밉 구간을 제출한다 — 프레임당 상한은 제출 수다. 읽는 중인 것은 줄에 남는다(MR-2).
        // 결정적 실행은 앞 프레임에 낸 읽기를 모두 기다린다 — 잠금 밖에서 기다린다(완료 콜백은 결과만 쓴다).
        if ( bFinishThisFrame )
        {
            vector<AsyncReadHandle> listHandle;
            {
                ScopedLock<mutex> lock{ _impl->_streamingMutex };
                for ( const Impl::StreamingRead& reading : _impl->_listReading )
                {
                    listHandle.push_back( reading._handle );
                }
            }
            for ( const AsyncReadHandle& handle : listHandle )
            {
                handle.wait();
            }
        }
        vector<Impl::StreamingRead> listRead;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _impl->_streamingMutex };
            SW_PROFILE_COUNT( ProfileKey::kTextureStreamingBytesInFlight.c_str(), _impl->_bytesInFlight );
            // 다 읽은 것을 차례대로 옮기고, 옮겨 비운 자리(결과 없음)를 한 번에 지운다 — 원소마다 지우면 뒤 원소를 매번 당긴다.
            for ( Impl::StreamingRead& reading : _impl->_listReading )
            {
                if ( reading._pResult->getState() != AsyncLoadState::Pending )
                    listRead.push_back( std::move( reading ) );
            }
            VectorUtil::removeIf( _impl->_listReading, []( const Impl::StreamingRead& reading )
            { return reading._pResult == nullptr; } );
        }
        // 제출했거나 버린 구간의 바이트를 놓는다 — 읽는 중 · 제출 대기 바이트의 합만 상한에 센다.
        const auto releaseRead = [this]( Impl::StreamingRead& read )
        {
            read._pResult.reset();
            ScopedLock<mutex> lock{ _impl->_streamingMutex };
            _impl->_bytesInFlight -= MathUtil::min( _impl->_bytesInFlight, read._byteSize );
        };
        uint32 submitCount = 0;
        for ( size_t index = 0; index < listRead.size(); ++index )
        {
            Impl::StreamingRead& read     = listRead[index];
            Texture2D*           pTexture = nullptr;
            TextureMipLayout     layout; // 사본이다. 다른 스레드의 요청이 항목을 넣으면 표가 값을 옮겨, 잠금 밖에서는 항목 안의 주소가 낡는다
            {
                ScopedSharedLock<shared_mutex> lock{ _impl->_mutex };
                const auto                     it = _impl->_entryTable.find( read._request._key );
                if ( it == _impl->_entryTable.end() || it->second._texture == nullptr ) // 캐시를 비웠다(종료)
                    continue;
                // 올리는 중 표시가 항목을 지킨다. 그사이 마지막 참조가 놓였어도 올린다 — 유예 중에 다시 잡으면 낮은 밉에 남지 않게.
                pTexture = it->second._texture.get();
                layout   = it->second._mipLayout;
            }
            if ( read._pResult->getState() == AsyncLoadState::Failed )
            {
                SW_LOG_ERROR_ID( "TextureCache.MipRangeReadFailed", "TextureCache: the top mips of '%#' could not be read - it keeps its lower mips", read._request._key.c_str() );
                releaseRead( read );
                completeUpgrade( read._request._key, false, RHIBindlessTexture{} );
                continue;
            }
            // 제출 수 상한과 프레임 업로드 바이트 예산(텍스처 · 버퍼 공용) 둘 다 본다. 결정적 실행은 예산을 풀고 수 상한만 따른다.
            const bool                bFrameFull = submitCount >= maxCount || ( bFinishThisFrame == false && pDevice->isUploadBudgetSpent() );
            const Texture2DUploadStep step       = bFrameFull ? Texture2DUploadStep::Busy : pTexture->beginUploadMips( pDevice, layout, read._request._firstMip, read._pResult->getValue(), _impl->_qualityMipDrop.load( std::memory_order_relaxed ), AsyncWait::Poll );
            if ( step == Texture2DUploadStep::Submitted )
            {
                ++submitCount;
                releaseRead( read ); // 스테이징이 복사했다
                ScopedLock<mutex> lock{ _impl->_streamingMutex };
                _impl->_listUpgrading.push_back( read._request._key );
                continue;
            }
            if ( step == Texture2DUploadStep::Busy )
            {
                // 프레임 상한 · 스테이징이 찼다 — 읽은 바이트를 쥔 채 나머지와 함께 줄로 되돌린다(다음 프레임에 다시 낸다, 다시 읽지 않는다).
                ScopedLock<mutex> lock{ _impl->_streamingMutex };
                _impl->_listReading.insert( _impl->_listReading.begin(), std::make_move_iterator( listRead.begin() + static_cast<ptrdiff_t>( index ) ), std::make_move_iterator( listRead.end() ) );
                break;
            }
            releaseRead( read ); // 실패했다(오류를 남겼다) — 아래쪽 밉 그대로 둔다
            completeUpgrade( read._request._key, false, RHIBindlessTexture{} );
        }

        // 3) 새로 읽는다 — 프레임당 상한은 시작하는 읽기 수다. 읽는 중 · 제출 대기 바이트의 합을 `_maxBytesInFlight` 아래로 묶는다(하나가 상한보다 크면 혼자일 때만 읽는다).
        vector<TextureMipRequest> listRequest;
        {
            ScopedLock<mutex> lock{ _impl->_streamingMutex };
            const size_t      takeCount = MathUtil::min( static_cast<size_t>( maxCount ), _impl->_listStreamingUpgrade.size() );
            _impl->_bStreamingParked    = false;
            if ( takeCount == 0 )
                return upgradedCount;
            // 내리기를 먼저, 그다음 스트리밍 우선순위가 급한 것(셀 로드와 같은 값), 같으면 화면에서 큰 텍스처부터 올린다. 알리지 않은 것은 `Lowest` · 0 이고,
            // 같은 값끼리는 먼저 읽힌 순서를 지킨다(안정 정렬). 우선순위는 요청에 적어 둔다 — 아래 읽기의 IO 우선순위와 개발 도구(`captureStreamingQueue`)가 읽는다.
            if ( mapFrameDemand.empty() == false || mapDemotionKey.empty() == false )
            {
                // 키는 원소마다 표를 한 번씩만 찾아 적는다 — 비교마다 찾으면 글 해시가 n log n 번이다.
                vector<TextureUpgradeOrderKey>& listKey = _impl->_listScratchUpgradeOrder;
                listKey.clear();
                for ( uint32 queueIndex = 0; queueIndex < static_cast<uint32>( _impl->_listStreamingUpgrade.size() ); ++queueIndex )
                {
                    TextureMipRequest& request = _impl->_listStreamingUpgrade[queueIndex];
                    const auto         it      = mapFrameDemand.find( request._key );
                    const bool         bKnown  = it != mapFrameDemand.end() && it->second._screenSize > 0.0f;
                    request._priority          = bKnown ? it->second._priority : Priority::Lowest;
                    listKey.push_back( TextureUpgradeOrderKey{ queueIndex, bKnown ? it->second._screenSize : 0.0f, request._priority, ContainerUtil::contains( mapDemotionKey, request._key ) } );
                }
                TextureStreamingPolicy::sortUpgradeOrder( listKey );
                vector<TextureMipRequest>& listSorted = _impl->_listScratchUpgradeSorted;
                listSorted.clear();
                for ( const TextureUpgradeOrderKey& key : listKey )
                {
                    listSorted.push_back( std::move( _impl->_listStreamingUpgrade[key._queueIndex] ) );
                }
                _impl->_listStreamingUpgrade.swap( listSorted );
            }
            listRequest.assign( std::make_move_iterator( _impl->_listStreamingUpgrade.begin() ),
                                std::make_move_iterator( _impl->_listStreamingUpgrade.begin() + static_cast<ptrdiff_t>( takeCount ) ) );
            _impl->_listStreamingUpgrade.erase( _impl->_listStreamingUpgrade.begin(), _impl->_listStreamingUpgrade.begin() + static_cast<ptrdiff_t>( takeCount ) );
        }
        // 줄 앞으로 되돌린다(이 요청부터 끝까지) — 순서를 지킨다.
        const auto restoreQueueFrom = [this, &listRequest]( size_t index, bool bSuspended )
        {
            ScopedLock<mutex> lock{ _impl->_streamingMutex };
            _impl->_bStreamingParked = bSuspended;
            _impl->_listStreamingUpgrade.insert( _impl->_listStreamingUpgrade.begin(), std::make_move_iterator( listRequest.begin() + static_cast<ptrdiff_t>( index ) ),
                                                 std::make_move_iterator( listRequest.end() ) );
        };
        for ( size_t index = 0; index < listRequest.size(); ++index )
        {
            const TextureMipRequest& request = listRequest[index];
            string                   readPath;
            uint64                   rangeOffset{ 0 };
            uint64                   rangeSize{ 0 };
            bool                     bOverBudget   = false;
            bool                     bOverInFlight = false;
            {
                UniqueLock<shared_mutex> lock{ _impl->_mutex };
                const auto               it = _impl->_entryTable.find( request._key );
                // 지워졌으면 버린다. 다시 읽는 중(`reload` · 디바이스 교체)이면 그쪽이 밉 전부를 올린다.
                const bool bReplaceable = it != _impl->_entryTable.end() && it->second._bLoading == false && it->second._bUpgrading == false && it->second._bPublished &&
                                          it->second._texture != nullptr && it->second._texture->isRHIValid() && request._mipCount > 0 &&
                                          request._firstMip + request._mipCount == it->second._mipLayout._listMip.size() &&
                                          it->second._texture->getMipCount() <= it->second._mipLayout._listMip.size();
                if ( bReplaceable == false )
                    continue;
                // 지금 가장 큰 밉과 같으면 바꿀 것이 없다(그사이 다른 요청이 이미 그만큼 올렸거나 내렸다).
                const uint32 residentFirstMip = it->second._texture->getFirstResidentMip( it->second._mipLayout );
                if ( request._firstMip == residentFirstMip )
                    continue;
                // 내리기는 작아지므로 예산을 보지 않는다 — 옛 크기의 예약과 함께 예산을 넘어 내리기가 막히지 않게(바꾸는 동안 두 크기를 함께 센다).
                const bool bShrink = request._firstMip > residentFirstMip;
                // 놓인 채 유예 중이면 올리기를 버린다. 다시 잡으면 `collectStreamingDecisions` 가 내린 텍스처로 보고 다시 올린다.
                const bool bReleased = it->second.getRefCount() == 0 && it->second._bPinned == false;
                if ( bReleased && bShrink == false )
                {
                    it->second._bDemoted = true;
                    continue;
                }
                it->second._mipLayout.getRange( request._firstMip, request._mipCount, rangeOffset, rangeSize );
                {
                    ScopedLock<mutex> streamingLock{ _impl->_streamingMutex };
                    bOverInFlight = _impl->_bytesInFlight > 0 && _impl->_bytesInFlight + rangeSize > budget._maxBytesInFlight;
                }
                if ( bOverInFlight == false )
                {
                    // 풀 예산(`TextureStreamingSettings::_poolMegabytes`)을 넘으면 이 텍스처와 뒤의 것은 아래쪽 밉 그대로 줄에 남는다(화면에서 큰 것부터 받고 작은 것이 건너뛰어 채우지 않는다).
                    optional<TextureStreamingReservation> reservation = _impl->_streamingPool.tryReserve( rangeSize, bShrink ? UINT64_MAX : budget._poolBytes );
                    bOverBudget                                       = reservation.has_value() == false;
                    if ( bOverBudget == false )
                    {
                        it->second._streamingReservation.beginChange( std::move( reservation.value() ) );
                        it->second._bUpgrading = true; // 읽는 동안 항목을 지킨다(놓여도 지우지 않는다) — 다시 읽기는 끝을 기다린다
                        readPath               = it->second._mipReadPath;
                    }
                }
            }
            if ( bOverInFlight || bOverBudget )
            {
                restoreQueueFrom( index, bOverBudget ); // 읽기 상한은 다음 프레임에 풀린다(쉬지 않는다). 풀 예산은 예산이 날 때까지 쉰다
                break;
            }
            // 읽기는 IO 스레드가 한다 — 완료는 결과에 바이트를 넣고 상태만 올린다. 렌더 스레드가 다음 프레임부터 본다.
            const shared_ptr<Impl::StreamingReadResult> pResult = sw::make_shared<Impl::StreamingReadResult>();
            const AsyncReadHandle                       handle  = AssetIO::readBinaryAssetAsync( AssetID{ readPath }, ByteRange{ rangeOffset, rangeSize }, request._priority,
                                                                                                 SW_DELEGATE_LAMBDA( AssetReadCompleteDelegate, [pResult]( bool bSuccess, vector<uint8>& bytes )
            {
                if ( bSuccess )
                    pResult->getValueToFill().swap( bytes );
                pResult->publish( bSuccess ? AsyncLoadState::Ready : AsyncLoadState::Failed );
            } ) );
            if ( handle.isValid() == false )
            {
                SW_LOG_ERROR_ID( "TextureCache.MipRangeReadNotStarted", "TextureCache: the top-mip range of '%#' (%# bytes at %#) could not be read from '%#' - it keeps its lower mips",
                                 request._key.c_str(), rangeSize, rangeOffset, readPath.c_str() );
                completeUpgrade( request._key, false, RHIBindlessTexture{} );
                continue;
            }
            ScopedLock<mutex> lock{ _impl->_streamingMutex };
            _impl->_bytesInFlight += rangeSize;
            _impl->_listReading.push_back( Impl::StreamingRead{ request, rangeSize, pResult, handle } );
        }
        return upgradedCount;
    }

    void TextureCache::collectStreamingDecisions( const unordered_map<string, TextureStreamingDemand>& mapFrameDemand, const TextureStreamingBudget& budget,
                                                  unordered_map<string, uint8>& outMapDemotionKey )
    {
        // 화면 크기 값은 (화면 크기 × UV 밀도 / 반지름) — 화면에서 UV 한 단위가 덮는 높이 비율의 두 배다(`TextureStreamingSubsystem`). 텍스처 가로 한 벌이 UV 한 단위이므로
        // 그 비율 × 뷰 높이가 텍스처 가로에 필요한 텍셀 수다(언리얼 wanted mip 의 화면 텍셀 크기).
        constexpr float32                  kScreenSizeToUVHeightFraction = 0.5f;
        const float32                      viewHeight                    = static_cast<float32>( budget._viewHeightPixels );
        vector<TextureStreamingCandidate>& listCandidate                 = _impl->_listScratchCandidate;
        vector<const string*>&             listKey                       = _impl->_listScratchCandidateKey;
        vector<uint8>&                     listDemoted                   = _impl->_listScratchCandidateDemoted;
        vector<TextureStreamingDecision>&  listDecision                  = _impl->_listScratchDecision;
        listCandidate.clear();
        listKey.clear();
        listDemoted.clear();
        listDecision.clear();
        vector<TextureMipRequest> listRestore;     ///< 내렸다가 `NeverStream` 이 된 텍스처의 되올리기
        vector<string>            listDecisionKey; ///< `decisions` 와 같은 차례의 텍스처 키
        uint64                    residentBytes = 0;
        // 스트리밍 상태(HUD `streaming` · 렌더 디버거 창): 스트리밍하는 텍스처 수, 원하는 밉보다 거친 밉만 올라온 수와 그 밉 차의 합(요청 밉 대 올라온 밉).
        uint32      streamingTextureCount = 0;
        uint32      belowWantedCount      = 0;
        uint32      missingMipCount       = 0;
        const int32 qualityMipDrop        = _impl->_qualityMipDrop.load( std::memory_order_relaxed ); // 이 차례 동안 같은 품질로 판정한다
        {
            UniqueLock<shared_mutex> lock{ _impl->_mutex };
            for ( auto& [key, entry] : _impl->_entryTable )
            {
                const bool bResident = entry._texture != nullptr && entry._mipLayout._listMip.empty() == false && entry._bPublished && entry._bLoading == false &&
                                       entry._texture->isRHIValid() && entry._texture->getMipCount() <= entry._mipLayout._listMip.size();
                if ( bResident == false )
                    continue;
                // 놓인 채 유예 중인 텍스처는 올리기를 받지 않는다(그릴 곳이 없는 밉에 읽기 · 풀 예산을 쓰지 않는다). 내리기는 받는다.
                const bool bUsed = entry.getRefCount() > 0 || entry._bPinned;
                if ( entry._streamingGroup == TextureStreamingGroup::NeverStream )
                {
                    // 내리기 대상이 아니다. 내린 뒤 밉 전부가 필요한 요청이 왔으면 품질 한도까지 되올린다.
                    const bool bCanRestore = bUsed && entry._bUpgrading == false;
                    if ( entry._bDemoted && bCanRestore )
                    {
                        const uint32 qualityFirstMip = Texture2D::computeStreamInFirstMip( entry._mipLayout, qualityMipDrop );
                        listRestore.push_back( TextureMipRequest{ key, qualityFirstMip, static_cast<uint32>( entry._mipLayout._listMip.size() ) - qualityFirstMip, Priority::Lowest } );
                    }
                    continue;
                }
                const uint32                      mipCount = static_cast<uint32>( entry._mipLayout._listMip.size() );
                const TextureMipLayout::MipRange& top      = entry._mipLayout._listMip.front();
                const auto                        it       = mapFrameDemand.find( key );
                if ( it != mapFrameDemand.end() && it->second._screenSize > 0.0f )
                {
                    entry._idleFrames     = 0;
                    entry._wantedFirstMip = TextureStreamingPolicy::computeWantedFirstMip( top._width, mipCount, it->second._screenSize * kScreenSizeToUVHeightFraction * viewHeight );
                }
                else if ( entry._idleFrames < UINT32_MAX )
                {
                    ++entry._idleFrames;
                }
                if ( entry._framesSinceChange < UINT32_MAX )
                    ++entry._framesSinceChange;
                // 품질이 버리는 밉 위로는 올리지 않는다 — 정책도 그 아래만 본다.
                const uint32              qualityFirstMip = Texture2D::computeStreamInFirstMip( entry._mipLayout, qualityMipDrop );
                TextureStreamingCandidate candidate;
                candidate._mipCount          = mipCount;
                candidate._residentFirstMip  = entry._texture->getFirstResidentMip( entry._mipLayout );
                candidate._wantedFirstMip    = MathUtil::max( entry._wantedFirstMip, qualityFirstMip );
                candidate._idleFrames        = entry._idleFrames;
                candidate._framesSinceChange = entry._framesSinceChange;
                candidate._topMipBytes       = top._size;
                residentBytes += candidate.computeResidentBytes( candidate._residentFirstMip );
                ++streamingTextureCount;
                if ( candidate._residentFirstMip > candidate._wantedFirstMip )
                {
                    ++belowWantedCount;
                    missingMipCount += candidate._residentFirstMip - candidate._wantedFirstMip;
                }
                if ( entry._bUpgrading )
                    continue; // 바꾸는 중 — 바이트는 세고 이번 결정에서는 뺀다
                listCandidate.push_back( candidate );
                listKey.push_back( &key );
                const bool bWantsUpgrade = entry._bDemoted && bUsed;
                listDemoted.push_back( bWantsUpgrade ? SW_TRUE : SW_FALSE );
            }
            TextureStreamingPolicy::decide( vector_reference<const TextureStreamingCandidate>{ listCandidate }, residentBytes, budget._poolBytes, budget._settings, listDecision );
            // 처음 올리기는 로드가 줄에 넣었다 — 정책이 다시 올리는 것은 예산 때문에 내린 텍스처뿐이다. 나머지 결정은 줄 표를 만들기 전에 뺀다.
            VectorUtil::removeIf( listDecision, [&listCandidate, &listDemoted]( const TextureStreamingDecision& decision )
            { return decision._targetFirstMip <= listCandidate[decision._candidateIndex]._residentFirstMip && listDemoted[decision._candidateIndex] == SW_FALSE; } );
            // 남은 결정의 키만 잠금 안에서 복사한다. 다른 스레드의 요청이 항목을 넣으면 표가 키를 옮겨, 잠금 밖에서는 `keys` 의 주소가 낡는다.
            listDecisionKey.reserve( listDecision.size() );
            for ( const TextureStreamingDecision& decision : listDecision )
            {
                listDecisionKey.push_back( *listKey[decision._candidateIndex] );
            }
        }
        SW_PROFILE_COUNT( ProfileKey::kTextureStreamingResidentBytes.c_str(), residentBytes );
        SW_PROFILE_COUNT( ProfileKey::kTextureStreamingTextures.c_str(), streamingTextureCount );
        SW_PROFILE_COUNT( ProfileKey::kTextureStreamingBelowWanted.c_str(), belowWantedCount );
        SW_PROFILE_COUNT( ProfileKey::kTextureStreamingMissingMips.c_str(), missingMipCount );
        if ( listDecision.empty() && listRestore.empty() )
            return;

        // 줄에 이미 있는 키는 다시 넣지 않는다(처음 올리기 · 앞서 넣은 결정).
        vector<TextureMipRequest> listNew;
        vector<string>            listDemotedKey;
        vector<string>            listPromotedKey;
        {
            ScopedLock<mutex>            lock{ _impl->_streamingMutex };
            unordered_map<string, uint8> mapQueued;
            for ( const TextureMipRequest& request : _impl->_listStreamingUpgrade )
            {
                mapQueued[request._key] = SW_TRUE;
            }
            for ( size_t decisionIndex = 0; decisionIndex < listDecision.size(); ++decisionIndex )
            {
                const TextureStreamingDecision&  decision  = listDecision[decisionIndex];
                const TextureStreamingCandidate& candidate = listCandidate[decision._candidateIndex];
                const string&                    key       = listDecisionKey[decisionIndex];
                const bool                       bDemote   = decision._targetFirstMip > candidate._residentFirstMip;
                if ( ContainerUtil::contains( mapQueued, key ) )
                    continue;
                listNew.push_back( TextureMipRequest{ key, decision._targetFirstMip, candidate._mipCount - decision._targetFirstMip, Priority::Lowest } );
                if ( bDemote )
                {
                    outMapDemotionKey[key] = SW_TRUE;
                    listDemotedKey.push_back( key );
                }
                else
                {
                    listPromotedKey.push_back( key );
                }
            }
            for ( const TextureMipRequest& restore : listRestore )
            {
                if ( ContainerUtil::contains( mapQueued, restore._key ) )
                    continue;
                listNew.push_back( restore );
                listPromotedKey.push_back( restore._key );
            }
            _impl->_listStreamingUpgrade.insert( _impl->_listStreamingUpgrade.begin(), listNew.begin(), listNew.end() );
            if ( listNew.empty() == false )
                _impl->_bStreamingParked = false; // 내리기가 풀을 비운다 — 쉬던 줄도 다시 본다
        }
        UniqueLock<shared_mutex> lock{ _impl->_mutex };
        for ( const string& key : listDemotedKey )
        {
            const auto it = _impl->_entryTable.find( key );
            if ( it != _impl->_entryTable.end() )
                it->second._bDemoted = true;
        }
        for ( const string& key : listPromotedKey )
        {
            const auto it = _impl->_entryTable.find( key );
            if ( it != _impl->_entryTable.end() )
                it->second._bDemoted = false;
        }
    }

    TextureStreamingRound::Slice TextureStreamingRound::beginSlice( uint32 slotCount, bool bFinishEachFrame )
    {
        // 바퀴가 도는 사이 목록이 줄어 커서가 넘었으면 처음부터 다시 돈다.
        const uint32 begin = _cursor < slotCount ? _cursor : 0;
        if ( begin == 0 )
            TextureCacheInternal::resetTable( _mapRound );
        const uint32 sliceCount = MathUtil::min( slotCount - begin, TextureStreamingDemand::computeSliceCount( slotCount, _bFirstRound || bFinishEachFrame ) );
        _slotCount              = slotCount;
        _cursor                 = begin + sliceCount;
        return Slice{ begin, sliceCount };
    }

    void TextureStreamingRound::record( string_view cacheKey, const TextureStreamingDemand& demand )
    {
        TextureCacheInternal::mergeInto( _mapRound, cacheKey, demand );
        TextureCacheInternal::mergeInto( _mapPublished, cacheKey, demand );
    }

    void TextureStreamingRound::endSlice()
    {
        if ( _cursor < _slotCount )
            return;
        std::swap( _mapPublished, _mapRound ); // sw::unordered_map 은 멤버 swap 이 없다
        _cursor = 0;
        if ( _slotCount > 0 )
            _bFirstRound = false;
    }

    void TextureStreamingRound::clear()
    {
        _mapRound.clear();
        _mapPublished.clear();
        _cursor      = 0;
        _slotCount   = 0;
        _bFirstRound = true;
    }

    void TextureCache::recordStreamingDemand( const unordered_map<string, TextureStreamingDemand>& mapDemand )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        ScopedLock<mutex>     lock{ _impl->_streamingMutex };
        for ( const auto& [cacheKey, demand] : mapDemand )
        {
            if ( demand._screenSize > 0.0f )
                TextureCacheInternal::mergeInto( _impl->_mapStreamingDemand, cacheKey, demand );
        }
    }

    TextureStreamingQueueSnapshot TextureCache::captureStreamingQueue() const
    {
        TextureStreamingQueueSnapshot snapshot;
        ScopedLock<mutex>             lock{ _impl->_streamingMutex };
        snapshot._listWaiting    = _impl->_listStreamingUpgrade;
        snapshot._readingCount   = static_cast<uint32>( _impl->_listReading.size() );
        snapshot._uploadingCount = static_cast<uint32>( _impl->_listUpgrading.size() );
        return snapshot;
    }

    void TextureCache::releaseRetiredTextures( IRHIDevice* pDevice )
    {
        if ( pDevice != nullptr )
            _impl->_retired.releaseForDevice( pDevice );
    }

    uint64 TextureCache::getLoadedCount() const
    {
        return _impl->_arrivalCount.load( std::memory_order_acquire );
    }

    uint64 TextureCache::getGeneration() const
    {
        return _impl->_generation.load( std::memory_order_acquire );
    }

    uint32 TextureCache::countLoadsInFlight() const
    {
        uint32 count = 0;
        {
            // 풀 예산에 막혀 쉬는 줄은 진행 중이 아니다 — 세면 예산을 넘는 장면에서 기다리는 쪽(시나리오의 스크린샷)이 끝나지 않는다.
            ScopedLock<mutex> lock{ _impl->_streamingMutex };
            if ( _impl->_bStreamingParked == false )
                count += static_cast<uint32>( _impl->_listStreamingUpgrade.size() );
        }
        {
            // 맡긴 층 굽기는 머티리얼이 아직 옛 결과를 그린다 — 사진은 구운 뒤다.
            ScopedLock<mutex> lock{ _impl->_bakeMutex };
            count += static_cast<uint32>( _impl->_listPendingBake.size() + _impl->_listReadyBake.size() );
        }
        ScopedSharedLock<shared_mutex> lock{ _impl->_mutex };
        for ( const auto& [key, entry] : _impl->_entryTable )
        {
            if ( entry._bLoading || entry._bUpgrading )
                ++count;
        }
        return count;
    }

    uint64 TextureCache::computeResidentBytes() const
    {
        uint64                         byteCount = 0;
        ScopedSharedLock<shared_mutex> lock{ _impl->_mutex };
        for ( const auto& [key, entry] : _impl->_entryTable )
        {
            const bool bStable = entry._bPublished && entry._bLoading == false && entry._bUpgrading == false; // 바꾸는 중인 크기는 렌더 스레드의 것이다
            if ( bStable == false || entry._texture == nullptr )
                continue;
            const Texture2D& texture = *entry._texture;
            if ( texture.isRenderTarget() )
                continue;
            for ( uint32 mip = 0; mip < texture.getMipCount(); ++mip )
            {
                RHITextureMipSpan span{};
                if ( RHITextureMipSpan::tryComputeLayout( texture.getFormat(), texture.getWidth(), texture.getHeight(), mip, span ) )
                    byteCount += span._sizeBytes;
            }
        }
        return byteCount;
    }

    bool TextureCache::isRenderTargetPath( string_view relativePath )
    {
        return StringUtil::startsWith( relativePath, string_view{ kRenderTargetPrefix }, TextCase::IgnoreCase );
    }

    string TextureCache::makeUniqueCPUTexturePath( string_view stem )
    {
        StringBuilder<constant::buffer::kMax256> path;
        path.appendFormat( "%#%#%#", kCPUTexturePrefix, stem, _cpuTextureSerial.fetch_add( 1u, std::memory_order_relaxed ) );
        return path.toString();
    }

    bool TextureCache::createCPUTexture( string_view relativePath, uint32 width, uint32 height, vector<uint8> rgbaBytes )
    {
        const bool bSizeMatches  = width > 0 && height > 0 && rgbaBytes.size() == static_cast<size_t>( width ) * height * 4;
        const bool bValidRequest = TextureCacheInternal::isCPUTexturePath( relativePath ) && bSizeMatches;
        if ( bValidRequest == false )
            return false;
        const ScopedMemoryTag    memoryScope{ kMemoryTag }; // 칸과 텍스처 객체는 캐시의 것이다(픽셀 바이트는 부른 쪽이 잡아 넘긴 블록 그대로다)
        const string             key = AssetIndex::toCacheKey( relativePath );
        UniqueLock<shared_mutex> lock{ _impl->_mutex };
        if ( ContainerUtil::contains( _impl->_entryTable, key ) )
            return false;
        Impl::Entry& entry = _impl->_entryTable.getOrCreate( key );
        entry._texture     = make_unique<Texture2D>();
        entry._texture->setCPUBytes( key, width, height, std::move( rgbaBytes ) );
        entry._bPublished = true;
        entry._bPinned    = true;
        return true;
    }

    void TextureCache::releaseCPUTexture( string_view relativePath )
    {
        if ( TextureCacheInternal::isCPUTexturePath( relativePath ) == false )
            return;
        const string             key = AssetIndex::toCacheKey( relativePath );
        unique_ptr<Texture2D>    pErased; // 픽셀 바이트(수 MB)는 잠금을 놓은 뒤 푼다
        UniqueLock<shared_mutex> lock{ _impl->_mutex };
        const auto               it = _impl->_entryTable.find( key );
        if ( it == _impl->_entryTable.end() )
            return;
        it->second._bPinned = false;
        // 참조가 0 이면 GPU 자원도 없다(`release` 가 내렸고 `initRHI` 는 CPU 텍스처를 올리지 않는다).
        (void)_impl->_entryTable.eraseIfUnused( it, pErased );
    }

    void TextureCache::RenderTargetDeclarationSink::declareRenderTarget( string_view relativePath, uint32 width, uint32 height, RenderTargetColorSpace colorSpace )
    {
        const bool bInvalidDeclaration = isRenderTargetPath( relativePath ) == false || width == 0 || height == 0;
        if ( bInvalidDeclaration )
            return;
        if ( colorSpace == RenderTargetColorSpace::Undeclared )
        {
            SW_LOG_ERROR_ID( "TextureCache.RenderTargetColorSpaceMissing", "Render target '%#' was declared without a colour space", string{ relativePath }.c_str() );
            return;
        }
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        const string          key = AssetIndex::toCacheKey( relativePath );
        // 충돌 로그는 잠금을 푼 뒤에 쓴다(잠금은 잎 잠금이다). 잠금보다 먼저 만들어야 나중에 풀린다.
        const ScopedDeferredLog  deferredLog;
        UniqueLock<shared_mutex> lock{ _owner._impl->_mutex };
        RenderTargetDeclaration& declaration = _owner._mapRenderTargetDeclaration[key];
        declaration._width                   = width;
        declaration._height                  = height;
        if ( declaration._colorSpace != RenderTargetColorSpace::Undeclared && declaration._colorSpace != colorSpace )
        {
            SW_LOG_ERROR_ID( "TextureCache.RenderTargetColorSpaceConflict", "Render target '%#' was declared with colour space %# and then %# - keeping the first",
                             key.c_str(), static_cast<uint32>( declaration._colorSpace ), static_cast<uint32>( colorSpace ) );
            return;
        }
        declaration._colorSpace = colorSpace;
        // 머티리얼이 먼저 빌려 이미 만든 텍스처도 이 공간을 갖는다(UI 가 읽는 판정 `Texture2D::isSampledLinear`).
        const auto it = _owner._impl->_entryTable.find( key );
        if ( it != _owner._impl->_entryTable.end() && it->second._texture != nullptr )
            it->second._texture->setRenderTargetColorSpace( colorSpace );
    }

    void TextureCache::removeRenderTargetDeclaration( string_view relativePath )
    {
        if ( isRenderTargetPath( relativePath ) == false )
            return;
        const string                   key = AssetIndex::toCacheKey( relativePath );
        const UniqueLock<shared_mutex> lock{ _impl->_mutex };
        _mapRenderTargetDeclaration.erase( key );
    }

    bool TextureCache::resizeRenderTarget( string_view relativePath, uint32 width, uint32 height, IRHIDevice* pDevice )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        const bool            bInvalidRenderTargetRequest = pDevice == nullptr || isRenderTargetPath( relativePath ) == false || width == 0 || height == 0;
        if ( bInvalidRenderTargetRequest )
            return false;
        const string key = AssetIndex::toCacheKey( relativePath );

        // 크기를 먼저 알린다 — 아직 만들지 않았으면 다음 acquire 가 이 크기로 만든다. 다시 만드는 일은 reload 와 같이 잠금 밖에서 한다.
        UniqueLock<shared_mutex> lock{ _impl->_mutex };
        RenderTargetDeclaration& declaration = _mapRenderTargetDeclaration[key];
        declaration._width                   = width;
        declaration._height                  = height;
        Texture2D* pTexture                  = nullptr;
        for ( ;; )
        {
            const auto it = _impl->_entryTable.find( key );
            if ( it == _impl->_entryTable.end() || it->second._texture == nullptr )
                return false;
            if ( it->second._bLoading )
            {
                _impl->_cvLoaded.wait( lock );
                continue;
            }
            const Texture2D& existing              = *it->second._texture;
            const bool       bRenderTargetUpToDate = existing.isRHIValid() && existing.getWidth() == width && existing.getHeight() == height;
            if ( bRenderTargetUpToDate )
                return false;
            it->second._bLoading = true;
            pTexture             = it->second._texture.get();
            break;
        }
        lock.unlock();

        // 이전 프레임이 옛 텍스처를 읽고 있을 수 있다. 기다리지 않고 옛 텍스처를 해제 줄에 넘긴다(RHIAsyncUploads U13 — `waitIdle` 을 지웠다): 게임 스레드가
        // `releaseRetiredTextures` 로 `releaseHandle` 하면 이미 만든 패킷이 끝난 뒤에 돌아간다(스트리밍 교체와 같은 길). SRV 번호는 지켜 새 텍스처로 다시 묶는다 —
        // 번호의 디스크립터는 고리 칸마다 따로라 이전 프레임의 칸은 옛 텍스처를 가리킨 채 끝난다(R-6).
        RHIBindlessTexture retired{};
        pTexture->detachRHIKeepingSRV( pDevice, retired ); // 새 렌더 타깃이 같은 SRV 번호를 받는다(R-6)
        _impl->_retired.add( pDevice, retired );
        const bool bReady = pTexture->createRenderTarget( pDevice, key, width, height, constant::render::kOffscreenColorFormat, pTexture->getRenderTargetColorSpace() );
        if ( bReady == false )
        {
            SW_LOG_ERROR_ID( "TextureCache.FailedResizeRenderTexture", "Failed to resize render texture %# to %#x%#", key.c_str(), width, height );
            _impl->pointKeptSRVAtMissingChecker( *pDevice, *pTexture, key ); // 그 번호를 쥔 머티리얼이 해제된 텍스처를 그리지 않게
        }
        _impl->clearLoadingFlag( key, pDevice );
        _impl->_generation.fetch_add( 1, std::memory_order_release ); // 렌더 텍스처의 핸들이 새로 만든 것으로 바뀐다
        return bReady;
    }

    const Texture2D* TextureCache::find( string_view relativePath ) const
    {
        if ( relativePath.empty() )
            return nullptr;
        const string                   key = AssetIndex::toCacheKey( relativePath );
        ScopedSharedLock<shared_mutex> lock{ _impl->_mutex };
        const auto                     it = _impl->_entryTable.find( key );
        // 올리는 중(처음 acquire · reload)인 항목은 내주지 않는다 — 그 스레드가 잠금 없이 같은 객체의 핸들 · SRV 를 바꾸고 있다.
        const bool bReady = it != _impl->_entryTable.end() && it->second._bPublished && it->second._bLoading == false;
        if ( bReady == false )
            return nullptr;
        return it->second._texture.get();
    }

    void TextureCache::requestRegionUpdate( string_view relativePath, uint32 x, uint32 y, uint32 width, uint32 height, vector<uint8> rgbaBytes )
    {
        const bool bEmpty = relativePath.empty() || width == 0 || height == 0;
        if ( bEmpty )
            return;
        const ScopedMemoryTag memoryScope{ kMemoryTag }; // 대기 줄은 캐시의 것이다(픽셀 바이트는 부른 쪽이 잡아 넘긴 블록 그대로다)
        Impl::RegionUpdate    update;
        update._key       = AssetIndex::toCacheKey( relativePath );
        update._x         = x;
        update._y         = y;
        update._width     = width;
        update._height    = height;
        update._rgbaBytes = std::move( rgbaBytes );
        ScopedLock<mutex> lock{ _impl->_regionMutex };
        _impl->_listPendingRegion.push_back( std::move( update ) );
    }

    uint32 TextureCache::flushRegionUpdates( IRHIDevice* pDevice )
    {
        {
            ScopedLock<mutex> lock{ _impl->_regionMutex };
            if ( _impl->_listPendingRegion.empty() )
                return 0;
            _impl->_listFlushingRegion.swap( _impl->_listPendingRegion );
        }
        // 프레임 경로라 GPU 완료를 기다리지 않는다(`...AndWait` 를 부르면 Debug 단언). 등록된 텍스처의 구간 갱신이므로 제출만 하면 된다 — 같은 텍스처의 전송은
        // 낸 순서대로, 뒤에 낼 프레임 커맨드보다 먼저 실행된다(전송 계약 3).
        // 실패 규칙: `Busy` 가 한 번 나면 이번 차례의 나머지는 모두 다음 프레임으로 미룬다(뒤의 갱신이 먼저 들어가 같은 자리를 옛 내용으로 덮지 않게 순서를 지킨다).
        // `Rejected` 는 다시 내도 안 되는 요청이라 오류를 남기고 버린다.
        const RHITransferUtil::ScopedForbidBlockingTransfer forbidBlocking;
        uint32                                              uploadedCount{ 0 };
        bool                                                bBusy{ false };
        vector<Impl::RegionUpdate>                          listRetry;
        for ( Impl::RegionUpdate& update : _impl->_listFlushingRegion )
        {
            if ( bBusy )
            {
                listRetry.push_back( std::move( update ) );
                continue;
            }
            switch ( _impl->submitRegionUpdate( update, pDevice ) )
            {
                case Impl::RegionFlushResult::Uploaded:
                {
                    ++uploadedCount;
                    break;
                }
                case Impl::RegionFlushResult::RetryBusy:
                {
                    bBusy = true;
                    listRetry.push_back( std::move( update ) );
                    break;
                }
                case Impl::RegionFlushResult::Retry:
                {
                    listRetry.push_back( std::move( update ) );
                    break;
                }
                case Impl::RegionFlushResult::Dropped:
                {
                    break;
                }
            }
        }
        _impl->_listFlushingRegion.clear();
        if ( listRetry.empty() == false )
        {
            // 미룬 것은 새로 들어온 것보다 앞에 둔다 — 같은 자리를 다시 칠했으면 나중 것이 이긴다.
            ScopedLock<mutex> lock{ _impl->_regionMutex };
            listRetry.insert( listRetry.end(), std::make_move_iterator( _impl->_listPendingRegion.begin() ), std::make_move_iterator( _impl->_listPendingRegion.end() ) );
            _impl->_listPendingRegion.swap( listRetry );
        }
        return uploadedCount;
    }
    void TextureCache::requestLayerBake( TextureLayerBakeRequest request )
    {
        if ( request._albedoTarget.empty() )
            return;
        const ScopedMemoryTag  memoryScope{ kMemoryTag };
        ScopedLock<mutex>      lock{ _impl->_bakeMutex };
        const optional<size_t> pendingIndex = VectorUtil::findIndexBy<&TextureLayerBakeRequest::_albedoTarget>( _impl->_listPendingBake, request._albedoTarget );
        if ( pendingIndex.has_value() )
            _impl->_listPendingBake[*pendingIndex] = std::move( request ); // 같은 결과의 앞 요청은 낡았다
        else
            _impl->_listPendingBake.push_back( std::move( request ) );
    }

    void TextureCache::deferLayerBake( TextureLayerBakeRequest request )
    {
        if ( request._albedoTarget.empty() )
            return;
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        ScopedLock<mutex>     lock{ _impl->_bakeMutex };
        // 그 사이 게임 스레드가 같은 결과의 새 요청을 냈으면 미룬 옛 요청은 버린다.
        const bool bNewerPending = VectorUtil::findIndexBy<&TextureLayerBakeRequest::_albedoTarget>( _impl->_listPendingBake, request._albedoTarget ).has_value();
        if ( bNewerPending == false )
            _impl->_listPendingBake.push_back( std::move( request ) );
    }

    void TextureCache::selectReadyLayerBakes()
    {
        vector<TextureLayerBakeRequest> listRequest;
        {
            ScopedLock<mutex> lock{ _impl->_bakeMutex };
            listRequest.swap( _impl->_listPendingBake );
        }
        const auto isPathReady = [this]( const string& path )
        {
            const Texture2D* const pTexture = find( path );
            return pTexture != nullptr && pTexture->isRHIValid();
        };
        for ( TextureLayerBakeRequest& request : listRequest )
        {
            if ( isCached( request._albedoTarget ) == false )
                continue; // 요청한 쪽이 결과를 놓았다 — 그릴 곳이 없다
            bool bReady = isPathReady( request._base ) && isPathReady( request._albedoTarget ) && isPathReady( request._surfaceTarget );
            bReady      = bReady && ( request.getDrawCount() < 2u || ( isPathReady( request._albedoScratch ) && isPathReady( request._surfaceScratch ) ) );
            for ( const TextureLayerBakeLayer& layer : request._listLayer )
            {
                bReady = bReady && isPathReady( layer._mask ) && ( layer._smear.empty() || isPathReady( layer._smear ) );
            }
            if ( bReady == false )
            {
                deferLayerBake( std::move( request ) ); // 읽는 중이거나 디바이스 교체로 다시 만드는 중 — 다음 프레임에 다시
                continue;
            }
            ScopedLock<mutex> lock{ _impl->_bakeMutex };
            // 그리지 않은 프레임이 이어지면 같은 결과의 앞 요청이 남아 있다 — 새 것으로 대체한다.
            VectorUtil::removeIf( _impl->_listReadyBake, [&request]( const TextureLayerBakeRequest& ready )
            { return ready._albedoTarget == request._albedoTarget; } );
            _impl->_listReadyBake.push_back( std::move( request ) );
        }
    }

    void TextureCache::takeLayerBakes( vector<TextureLayerBakeRequest>& outListRequest )
    {
        outListRequest.clear();
        ScopedLock<mutex> lock{ _impl->_bakeMutex };
        outListRequest.swap( _impl->_listReadyBake );
    }

    void TextureCache::recordLayerBaked( const string& albedoTarget )
    {
        ScopedLock<mutex> lock{ _impl->_bakeMutex };
        ++_impl->_bakeSerial;
        _impl->_listBakedTarget.push_back( pair<string, uint32>{ albedoTarget, _impl->_bakeSerial } );
        if ( _impl->_listBakedTarget.size() > kBakeHistoryCount )
            _impl->_listBakedTarget.erase( _impl->_listBakedTarget.begin() );
    }

    uint32 TextureCache::getLayerBakeSerial() const
    {
        ScopedLock<mutex> lock{ _impl->_bakeMutex };
        return _impl->_bakeSerial;
    }

    bool TextureCache::wasLayerBakedAfter( string_view albedoTarget, uint32 serial ) const
    {
        ScopedLock<mutex> lock{ _impl->_bakeMutex };
        return ContainerUtil::containsIf( _impl->_listBakedTarget, [serial, albedoTarget]( const pair<string, uint32>& baked )
        { return baked.second > serial && StringUtil::equals( baked.first, albedoTarget ); } );
    }

    void TextureCache::release( string_view relativePath )
    {
        if ( relativePath.empty() )
            return;
        _impl->releaseReference( AssetIndex::toCacheKey( relativePath ), _impl->_pBoundDevice.load( std::memory_order_acquire ) );
    }

    size_t TextureCache::collectUnused( uint32 graceFrames )
    {
        vector<unique_ptr<Texture2D>> listErased;
        {
            UniqueLock<shared_mutex> lock{ _impl->_mutex };
            _impl->_entryTable.collectUnused( graceFrames, listErased );
        }
        // 장치 호출은 잠금 밖에서 한다(`releaseReference` 와 같다). 핸들 반환은 `releaseHandle` 이 이미 만든 패킷 뒤로 미룬다.
        IRHIDevice* const pDevice = _impl->_pBoundDevice.load( std::memory_order_acquire );
        for ( const unique_ptr<Texture2D>& pTexture : listErased )
        {
            if ( pTexture != nullptr )
                pTexture->releaseRHI( pDevice );
        }
        return listErased.size();
    }

    void TextureCache::dropRetention()
    {
        UniqueLock<shared_mutex> lock{ _impl->_mutex };
        _impl->_entryTable.dropRetention();
    }

    // AssetRefCountTable::isCached · getCachedCount 가 넘긴 잠금을 잡고 본다. 분석은 인자로 넘긴 잠금과 표를 잇지 못한다.
    bool TextureCache::isCached( string_view relativePath ) const SW_NO_THREAD_SAFETY_ANALYSIS
    {
        return _impl != nullptr && _impl->_entryTable.isCached( _impl->_mutex, relativePath );
    }

    size_t TextureCache::getCachedCount() const SW_NO_THREAD_SAFETY_ANALYSIS
    {
        return _impl != nullptr ? _impl->_entryTable.getCachedCount( _impl->_mutex ) : 0;
    }

    void TextureCache::collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _impl->_mutex };
        for ( const auto& [key, entry] : _impl->_entryTable )
        {
            const Texture2D* pTexture = entry._texture.get();
            if ( pTexture == nullptr )
                continue;
            // GPU 몫은 서술로 계산한 논리 크기다 — 드라이버 할당 크기는 GPU 자원 표가 핸들로 보인다.
            RHITextureDesc desc{};
            desc._width           = pTexture->getWidth();
            desc._height          = pTexture->getHeight();
            desc._format          = pTexture->getFormat();
            desc._mipLevels       = pTexture->getMipCount() > 0 ? pTexture->getMipCount() : 1u;
            const uint64 gpuBytes = pTexture->getHandle() != nullptr ? RHIMemoryTracker::computeTextureLogicalBytes( desc ) : 0;
            const uint64 cpuBytes = sizeof( Texture2D ) + pTexture->getCPUBytes().size();
            outListEntry.push_back( AssetMemoryEntry{ key, cpuBytes, gpuBytes, entry.getRefCount() } );
        }
    }

    /**
     * @brief 표를 통째로 비웁니다. GPU 자원을 돌려주지는 않습니다.
     * @warning 디바이스가 죽은 뒤에만 부를 수 있습니다. `AssetCacheBase::clear()` 는 디바이스를
     *          인자로 받지 않고(그 이유는 `MaterialCache.h` 머리말에 있습니다. 캐시가 디바이스를
     *          들고 있으면 백엔드 교체 때 죽은 포인터가 됩니다), 캐시도 들고 있지 않으므로 여기서
     *          `releaseRHI` 를 부를 방법이 없습니다. 살아 있는 디바이스에서 부르면 텍스처 핸들과
     *          bindless SRV 인덱스가 그대로 샙니다. 후자는 프리리스트로 영영 안 돌아옵니다.
     *
     *          지금 이 함수로 오는 길은 하나뿐이고 그 순서가 이 계약을 지킵니다:
     *          `Engine::shutdown` 이 `_rhi->shutdown()` 을 먼저 부르고, 그것이
     *          `RHIRenderResource` 레지스트리 전체에 `releaseRHI` 를 밀어 둔 뒤에야
     *          `AssetManager::shutdown` → `clearAssetCaches()` 가 여기에 닿습니다.
     *          참조가 0 인 텍스처를 내리는 평소 경로는 `release()` · `collectUnused()` 이고, 그쪽은 제대로 돌려줍니다.
     */
    void TextureCache::clear()
    {
        {
            ScopedLock<mutex> awaitingLock{ _impl->_awaitingMutex };
            _impl->_listAwaitingUpload.clear(); // 올리지 않은 로드는 버린다 — 그 로드 작업을 쥔 핸들은 `Loading` 으로 남는다(종료 때만 온다)
            _impl->_listUploading.clear();      // 제출만 하고 끝을 확인하지 못한 로드도 같다(GPU 자원은 호출 전에 해제되어 있다)
        }
        {
            ScopedLock<mutex> streamingLock{ _impl->_streamingMutex };
            _impl->_listStreamingUpgrade.clear(); // 위쪽 밉을 기다리던 텍스처도 함께 사라진다
            _impl->_listUpgrading.clear();        // 위쪽 밉을 올리는 중이던 것도 같다
            _impl->_listReading.clear();          // 읽는 중인 구간은 IO 완료가 결과에만 쓴다(결과는 공유 포인터라 남아 있다)
            _impl->_bytesInFlight = 0;
        }
        {
            ScopedLock<mutex> standInLock{ _impl->_placeholderMutex };
            _impl->_pLoadingPlaceholder.store( nullptr, std::memory_order_release ); // 항목과 함께 사라진다
            _impl->_pMissingPlaceholder.store( nullptr, std::memory_order_release );
        }
        UniqueLock<shared_mutex> lock{ _impl->_mutex };
        _impl->_entryTable.clear();
        _impl->_generation.fetch_add( 1, std::memory_order_release );
        getCacheStats().recordClear();
    }

    shared_ptr<TextureLoadOperation> TextureLoadOperation::create( string_view key, IRHIDevice* pDevice, Source source, Texture2D* pTexture, weak_ptr<TextureCache::Impl> pCache )
    {
        const CreateKey                  createKey;
        shared_ptr<TextureLoadOperation> pOperation = sw::make_shared<TextureLoadOperation>( createKey, key, pDevice, source, pTexture, std::move( pCache ) );
        pOperation->_pSelf                          = pOperation;
        return pOperation;
    }

    TextureLoadOperation::TextureLoadOperation( const CreateKey&, string_view key, IRHIDevice* pDevice, Source source, Texture2D* pTexture, weak_ptr<TextureCache::Impl> pCache )
        : AssetLoadOperation{ TextureCache::kAssetTypeName, key, TextureCache::kMemoryTag }
        , _pImage{}
        , _readPath{}
        , _mipLayout{}
        , _tailBytes{}
        , _tailFirstMip{ 0 }
        , _loadError{}
        , _pCache{ std::move( pCache ) }
        , _pSelf{}
        , _pDevice{ pDevice }
        , _pTexture{ pTexture }
        , _renderTargetWidth{ TextureCache::kDefaultRenderTargetSize }
        , _renderTargetHeight{ TextureCache::kDefaultRenderTargetSize }
        , _source{ source }
        , _residency{ TextureResidency::Full }
        , _failedSRV{ kInvalidDescriptorIndex }
        , _pFailedSRVDevice{ nullptr }
        , _bHoldsReference{ SW_FALSE }
    {
    }

    TextureLoadOperation::~TextureLoadOperation()
    {
        // 캐시가 먼저 사라졌으면(종료) 놓을 항목 · 번호가 없다.
        const shared_ptr<TextureCache::Impl> pCache = _pCache.lock();
        if ( pCache == nullptr )
            return;
        // 실패한 로드가 맡은 번호(누락 체커)를 놓는다 — 그 번호를 받은 디바이스가 아직 붙어 있을 때만(바뀌었으면 옛 디바이스와 함께 갔다).
        const RHITextureSRVIndex failedSRV        = _failedSRV.load( std::memory_order_acquire );
        IRHIDevice* const        pFailedSRVDevice = _pFailedSRVDevice.load( std::memory_order_acquire );
        const bool               bReleaseFailed   = failedSRV != kInvalidDescriptorIndex && pFailedSRVDevice != nullptr &&
                                                    pFailedSRVDevice == pCache->_pBoundDevice.load( std::memory_order_acquire );
        if ( bReleaseFailed )
            pFailedSRVDevice->releaseBindlessIndex( failedSRV );
        if ( _bHoldsReference )
            pCache->releaseReference( getPath(), _pDevice.load( std::memory_order_acquire ) );
    }

    RHITextureSRVIndex TextureLoadOperation::getStableSRV() const
    {
        const RHITextureSRVIndex failedSRV = _failedSRV.load( std::memory_order_acquire );
        if ( failedSRV != kInvalidDescriptorIndex )
            return failedSRV;
        // 실패해 번호를 맡기 전이면 텍스처가 지키는 번호다 — 맡을 때 이 값을 먼저 적고 텍스처의 번호를 지우므로 그 사이에 빈 번호를 보지 않는다.
        return _pTexture != nullptr ? _pTexture->getStableSRV() : kInvalidDescriptorIndex;
    }

    shared_ptr<Texture2D> TextureLoadOperation::getAsset() const
    {
        // 별칭 shared_ptr — 로드 작업(곧 참조)을 쥔 채 텍스처를 가리킨다. 텍스처 객체는 항목이 소유한다.
        return shared_ptr<Texture2D>( _pSelf.lock(), _pTexture );
    }

    uint64 TextureLoadOperation::getResidentIdentity() const
    {
        return getState() == AsyncLoadState::Ready && _pTexture != nullptr && _pTexture->isRHIValid() ? _pTexture->getResidencySerial() : 0u;
    }

    expected<void> TextureLoadOperation::runLoad()
    {
        // 렌더 타깃 · CPU 텍스처는 읽을 파일이 없다 — 업로드 단계만 있다.
        if ( _source != Source::File )
            return {};
        // 읽기와 머리 풀기는 한 함수라 `IO` 하나에 적는다(`AssetLoadPhase` 규칙). 올리기는 완료 단계의 따로 된 기록(`TextureUpload`)이다.
        ScopedAssetLoad loadScope( TextureCache::kAssetTypeName, getPath() );
        _readPath = Texture2D::findReadPath( AssetID{ getPath() } ); // 위쪽 밉을 범위로 다시 읽을 파일(MR-2)
        // 스트리밍 로드는 머리와 꼬리 밉 구간만 읽는다(MR-3) — 위쪽 밉은 올리기 줄이 뒤에 범위로 읽는다. 동기 로드(도구 · 미리보기)와 밉 전부는 통째로 읽는다.
        if ( _residency == TextureResidency::StreamingBase )
        {
            const expected<uint64> bytesRead = readHeadAndTail();
            if ( bytesRead.has_value() == false )
            {
                _loadError = StringUtil::toString( bytesRead.error() );
                return {};
            }
            loadScope.setBytes( bytesRead.value() );
            loadScope.setSucceeded();
            return {};
        }
        _pImage = make_unique<DDSImageData>();
        if ( Texture2D::readImage( AssetID{ getPath() }, *_pImage ) == false )
        {
            _loadError = "the DDS could not be read or uses a format the engine cannot upload";
            _pImage.reset();
        }
        else
        {
            loadScope.setBytes( _pImage->_bytes.size() );
            loadScope.setSucceeded();
        }
        // 실패도 완료 단계로 넘긴다 — 진행 중 표시는 완료 단계 하나가 내린다(헤더).
        return {};
    }

    expected<uint64> TextureLoadOperation::readHeadAndTail()
    {
        // 워커에서 동기로 읽는다. 전체 읽기(`readImage`)도 이 자리에서 동기로 읽는다.
        const AssetID          readID{ _readPath };
        const optional<uint64> fileSize = AssetIO::findAssetSize( readID );
        if ( fileSize.has_value() == false )
            return unexpected( Error{ ErrorType::NotFound, "the DDS could not be found", _readPath } );
        vector<uint8> header;
        if ( AssetIO::readBinaryAsset( readID, ByteRange{ 0, MathUtil::min( uint64{ TextureMipLayout::kMaxHeaderBytes }, *fileSize ) }, header ) == false )
            return unexpected( Error{ ErrorType::ExternalFailure, "the DDS header could not be read", _readPath } );
        expected<TextureMipLayout> layout = TextureMipLayout::parse( header.data(), header.size(), *fileSize );
        if ( layout.has_value() == false )
            return unexpected( layout.error() );
        if ( Texture2D::toRHIFormatFromDXGI( layout->_dxgiFormat ) == RHIFormat::Unknown )
            return unexpected( Error{ ErrorType::Unsupported, "the DDS uses a format the engine cannot upload", _readPath } );
        _tailFirstMip = Texture2D::computeResidentFirstMip( *layout );
        uint64 tailOffset{ 0 };
        uint64 tailSize{ 0 };
        layout->getRange( _tailFirstMip, static_cast<uint32>( layout->_listMip.size() ) - _tailFirstMip, tailOffset, tailSize );
        if ( AssetIO::readBinaryAsset( readID, ByteRange{ tailOffset, tailSize }, _tailBytes ) == false )
            return unexpected( Error{ ErrorType::ExternalFailure, "the DDS tail mips could not be read", _readPath } );
        _mipLayout = std::move( *layout );
        return header.size() + _tailBytes.size();
    }

    void TextureLoadOperation::onAwaitingCompletion()
    {
        const shared_ptr<TextureCache::Impl> pCache = _pCache.lock();
        if ( pCache == nullptr )
            return;
        ScopedLock<mutex> lock{ pCache->_awaitingMutex };
        // 단계를 알린 뒤라 기다리던 스레드가 이미 올렸을 수 있다 — 그러면 넣지 않는다(넣으면 펌프가 없는 동안 로드 작업이 참조를 쥐고 남는다).
        // 완료 본문은 같은 잠금 안에서 목록에서 빼므로, 여기서 아직 기다리는 중이면 넣은 것을 그쪽이 뺀다.
        if ( isAwaitingCompletion() == false )
            return;
        // 같은 로드 작업이 두 번 들어가지 않게 한다(`Busy` 로 돌아온 로드 작업이 펌프의 되돌림과 겹칠 수 있다).
        VectorUtil::addUnique( pCache->_listAwaitingUpload, _pSelf.lock() );
    }

    void TextureLoadOperation::onUploadSubmitted()
    {
        const shared_ptr<TextureCache::Impl> pCache = _pCache.lock();
        if ( pCache == nullptr )
            return;
        ScopedLock<mutex> lock{ pCache->_awaitingMutex };
        // 제출을 알린 뒤라 기다리던 스레드가 이미 끝냈을 수 있다 — 그러면 넣지 않는다(`onAwaitingCompletion` 과 같은 이유).
        if ( isUploading() == false )
            return;
        VectorUtil::addUnique( pCache->_listUploading, _pSelf.lock() );
    }

    void TextureLoadOperation::removeFromPollLists( TextureCache::Impl& cache )
    {
        // 펌프가 아닌 쪽(`wait`)이 먼저 올렸으면 목록에서 뺀다 — 목록이 로드 작업(곧 참조)을 쥔 채 남지 않게(렌더가 없는 테스트는 펌프가 돌지 않는다).
        ScopedLock<mutex> lock{ cache._awaitingMutex };
        for ( vector<shared_ptr<TextureLoadOperation>>* pList : { &cache._listAwaitingUpload, &cache._listUploading } )
        {
            VectorUtil::removeIf( *pList, [this]( const shared_ptr<TextureLoadOperation>& pOperation )
            { return pOperation.get() == this; } ); // 두 번 들어가지 않는다(`addUnique`)
        }
    }

    expected<AssetCompletionStep> TextureLoadOperation::finalizeLoad( TextureCache::Impl& cache, bool bReady )
    {
        removeFromPollLists( cache );
        if ( bReady == false && _loadError.empty() )
            _loadError = "the GPU upload failed";
        // 위쪽 밉이 남았으면 읽은 이미지를 스트리밍 줄로 넘긴다 — 다시 읽지 않고 렌더 스레드가 프레임 예산 안에서 업로드한다.
        const bool bHasLayout      = _pImage != nullptr || _mipLayout._listMip.empty() == false;
        const bool bHasTopMipsLeft = _source == Source::File && bHasLayout && _pTexture->isFullyResident() == false;
        if ( bReady && bHasTopMipsLeft )
            cache.queueMipRequest( getPath(), _pImage != nullptr ? Texture2D::makeMipLayout( *_pImage ) : std::move( _mipLayout ), std::move( _readPath ) );
        _pImage.reset();
        _tailBytes = vector<uint8>{};
        _mipLayout = TextureMipLayout{};
        // 실패 — 텍스처가 지키던 번호(예약 · 옛 텍스처)를 이 로드 작업이 맡아 누락 체커로 다시 묶는다. 실패한 항목은 지워질 수 있으므로(`finishLoad`) 텍스처에 두지 않는다(R-6).
        // 그 번호를 읽기 전에 `request` 의 잠금 밖 예약이 끝나기를 기다리고 새 예약을 막는다. 아니면 읽은 뒤 붙은 번호를 아무도 맡지 않는다.
        cache.markCompleting( getPath() );
        IRHIDevice* const pDevice      = _pDevice.load( std::memory_order_acquire );
        const bool        bTakeKeptSRV = bReady == false && _pTexture != nullptr && pDevice != nullptr && _pTexture->getKeptSRV() != kInvalidDescriptorIndex;
        if ( bTakeKeptSRV )
        {
            const RHITextureSRVIndex kept = _pTexture->getKeptSRV();
            _failedSRV.store( kept, std::memory_order_release ); // 먼저 적는다 — `getStableSRV` 가 그 사이에 빈 번호를 보지 않게
            (void)_pTexture->takeKeptSRV();
            if ( cache.pointAtMissingChecker( *pDevice, kept, getPath() ) )
                _pFailedSRVDevice.store( pDevice, std::memory_order_release );
            else
                _failedSRV.store( kInvalidDescriptorIndex, std::memory_order_release ); // 놓았다
        }
        cache.finishLoad( getPath(), bReady );
        if ( bReady == false )
            return unexpected( Error{ ErrorType::ExternalFailure, "the texture could not be loaded", _loadError } );
        _bHoldsReference = SW_TRUE;
        return AssetCompletionStep::Done;
    }

    expected<AssetCompletionStep> TextureLoadOperation::beginCompletion( AsyncWait asyncWait )
    {
        const shared_ptr<TextureCache::Impl> pCache = _pCache.lock();
        if ( pCache == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "the texture cache was shut down before the upload" } );
        removeFromPollLists( *pCache );
        if ( _loadError.empty() == false )
            return finalizeLoad( *pCache, false );

        IRHIDevice* const pDevice = _pDevice.load( std::memory_order_acquire );
        // 업로드 제출 결과를 단계 결과로 바꾼다 — 제출했고 블로킹이면 곧바로 끝까지 기다린다(`beginUpload → 대기 → finishUpload`), 아니면 이후 프레임의 펌프가 끝낸다.
        const auto toCompletionStep = [this, &pCache, asyncWait]( Texture2DUploadStep step ) -> expected<AssetCompletionStep>
        {
            if ( step == Texture2DUploadStep::Busy )
                return AssetCompletionStep::Busy; // 다음 프레임에 다시 제출한다(텍스처는 지웠다)
            if ( step == Texture2DUploadStep::Failed )
                return finalizeLoad( *pCache, false );
            if ( step == Texture2DUploadStep::AlreadyResident )
                return finalizeLoad( *pCache, true ); // 장치 교체의 `initRHI` 가 먼저 만들었다 — 그 번호를 그대로 쓴다
            if ( asyncWait == AsyncWait::Block )
                return pollCompletion( AsyncWait::Block );
            return AssetCompletionStep::Submitted;
        };
        switch ( _source )
        {
            case Source::RenderTarget:
            {
                // 렌더 타깃은 0 채우기만 올린다 — 파일 · CPU 원본과 같이 제출한다(진행 중인 프레임을 기다리지 않는다).
                return toCompletionStep( _pTexture->beginRenderTarget( pDevice, getPath(), _renderTargetWidth, _renderTargetHeight, constant::render::kOffscreenColorFormat,
                                                                       _pTexture->getRenderTargetColorSpace(), asyncWait ) );
            }
            case Source::File:
            case Source::CPUBytes:
            {
                // 읽는 사이 장치 교체의 `Texture2D::initRHI` 가 먼저 올렸을 수 있다. 머티리얼은 그 산 번호를 쥐었으니 다시 올리지 않고 끝낸다(올리기 1단계도 거절한다).
                const bool bAlreadyResident = _pTexture->isRHIValid();
                if ( bAlreadyResident )
                    return finalizeLoad( *pCache, true );
                // 제출 CPU 시간(장치 자원 만들기 · 스테이징 복사 · 전송 제출). GPU 전송 완료까지는 아니다(이후 프레임의 폴링). `Busy`(스테이징이 참)는 실패 수로 보인다.
                ScopedAssetLoad uploadScope( "TextureUpload", getPath() );
                uploadScope.beginPhase( AssetLoadPhase::Upload );
                const bool                bTail = _source == Source::File && _pImage == nullptr; // 머리 + 꼬리로 읽은 스트리밍 로드(MR-3)
                const size_t              bytes = bTail ? _tailBytes.size() : ( _pImage != nullptr ? _pImage->_bytes.size() : 0u );
                const Texture2DUploadStep step  = bTail                   ? _pTexture->beginUploadTail( pDevice, getPath(), _mipLayout, _tailFirstMip, _tailBytes, pCache->_qualityMipDrop.load( std::memory_order_relaxed ), asyncWait )
                                                : _source == Source::File ? _pTexture->beginUploadFromImage( pDevice, getPath(), *_pImage, _residency, pCache->_qualityMipDrop.load( std::memory_order_relaxed ), asyncWait )
                                                                          : _pTexture->beginUploadFromCPUBytes( pDevice, asyncWait );
                if ( step == Texture2DUploadStep::Submitted && _source == Source::File )
                    uploadScope.setBytes( bytes );
                if ( step == Texture2DUploadStep::Submitted )
                    uploadScope.setSucceeded();
                return toCompletionStep( step );
            }
        }
        return unexpected( Error{ ErrorType::Unsupported, "unknown texture source" } );
    }

    expected<AssetCompletionStep> TextureLoadOperation::pollCompletion( AsyncWait asyncWait )
    {
        const shared_ptr<TextureCache::Impl> pCache = _pCache.lock();
        if ( pCache == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "the texture cache was shut down before the upload" } );
        IRHIDevice* const pDevice = _pDevice.load( std::memory_order_acquire );
        // 올리는 사이 장치가 바뀌었으면 낸 업로드는 옛 장치와 함께 갔다. 장치 통보(`Texture2D::initRHI`)가 이미 되살렸으면 끝난 것이고, 아니면 이 장치에 다시 낸다.
        if ( _pTexture->hasUploadInFlight() == false )
            return _pTexture->isRHIValid() ? finalizeLoad( *pCache, true ) : beginCompletion( asyncWait );
        const AsyncLoadState status = _pTexture->finishUpload( pDevice, asyncWait );
        if ( status == AsyncLoadState::Pending )
            return AssetCompletionStep::Submitted;
        return finalizeLoad( *pCache, status == AsyncLoadState::Ready );
    }

    SW_BUILT_IN_ASSET_CACHE( TextureCache, TextureCache );

    ReloadResult TextureCache::reload( const AssetID& assetID )
    {
        const string_view     relativePath = assetID.view();
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        IRHIDevice* const     pDevice = _impl->_pBoundDevice.load( std::memory_order_acquire );
        // 렌더 텍스처 · CPU 텍스처는 디스크에 없다 — 다시 읽을 것이 없다.
        const bool bNotOnDisk = relativePath.empty() || isRenderTargetPath( relativePath ) || TextureCacheInternal::isCPUTexturePath( relativePath );
        const bool bCanReload = pDevice != nullptr;
        if ( bNotOnDisk || bCanReload == false )
            return ReloadResult::NotTracked;
        const string key = AssetIndex::toCacheKey( relativePath );

        // 렌더 스레드 비우기와 다시 올리기는 잠금 밖에서 한다. 잠금을 쥔 채 비우면 같은 잠금을 기다리는
        // 렌더 스레드와 서로 기다릴 수 있다. 진행 중 표시를 세워 두면 그사이 acquire 는 기다리고 release 는 지우지 않는다.
        const ScopedDeferredLog  deferredLog;
        UniqueLock<shared_mutex> lock{ _impl->_mutex };
        Texture2D*               pTexture = nullptr;
        for ( ;; )
        {
            const auto it = _impl->_entryTable.find( key );
            if ( it == _impl->_entryTable.end() || it->second._texture == nullptr )
                return ReloadResult::NotTracked;
            // 스트리밍이 위쪽 밉을 바꿔 끼우는 중이면 그 끝을 기다린다(렌더 스레드가 같은 텍스처의 핸들을 바꾸고 있다).
            if ( it->second._bLoading || it->second._bUpgrading )
            {
                _impl->_cvLoaded.wait( lock );
                continue;
            }
            // 자리 텍스처(로드 중 · 누락 체커)는 다시 읽지 않는다 — 예약한 번호들이 빌린 칸으로 그 GPU 텍스처를 가리키므로(`RHIBindlessLink::Borrowed`) 옛 텍스처를 부수면
            // 그 디스크립터가 해제된 자원을 가리킨다. 다음 실행에 반영된다(엔진 필수 데이터라 바꿀 일이 드물다).
            const Texture2D* const pFound     = it->second._texture.get();
            const bool             bIsStandIn = pFound == _impl->_pLoadingPlaceholder.load( std::memory_order_acquire ) || pFound == _impl->_pMissingPlaceholder.load( std::memory_order_acquire );
            if ( bIsStandIn )
            {
                SW_LOG_WARNING_ID( "TextureCache.StandInHotReloadSkipped", "Hot-Reload skipped for stand-in texture %# - restart to see the change", key.c_str() );
                return ReloadResult::NotTracked;
            }
            it->second._bLoading = true;
            pTexture             = it->second._texture.get();
            break;
        }
        lock.unlock();

        // 옛 텍스처를 놓기 전에 파일을 읽는다 — 읽지 못하면(오류는 `readImage` 가 남겼다) 옛 텍스처로 계속 그린다(언리얼 리임포트 실패도 옛 에셋을 둔다).
        DDSImageData image;
        const bool   bRead     = Texture2D::readImage( AssetID{ key }, image );
        bool         bReloaded = false;
        if ( bRead )
        {
            // 이전 프레임이 아직 이 텍스처와 그 bindless SRV 인덱스를 읽고 있을 수 있어도 GPU 를 기다리지 않는다. `releaseRHI` 의 `releaseHandle` 이 이미 만든 패킷 뒤로 반환을 미루므로
            // 새 텍스처는 새 인덱스를 받고, DX12 · Vulkan 은 그 뒤 펜스까지, DX11 · GL 은 기록 때 슬롯으로 풀었으니 그 패킷이 끝난 것으로 충분하다. 렌더 스레드만 비운다 — 등록은 병렬 기록 중에 할 수 없다.
            pDevice->flushRenderThread();
            // 옛 텍스처만 해제 줄로 보내고 SRV 번호는 지킨다 — 다시 읽은 텍스처가 같은 번호를 받아 머티리얼을 다시 묶지 않는다(R-6).
            RHIBindlessTexture retired{};
            pTexture->detachRHIKeepingSRV( pDevice, retired );
            _impl->_retired.add( pDevice, retired );
            bReloaded = pTexture->loadFromImage( pDevice, key, image, TextureResidency::Full, _impl->_qualityMipDrop.load( std::memory_order_relaxed ) );
        }
        if ( bRead && bReloaded == false )
        {
            SW_LOG_ERROR_ID( "TextureCache.HotReloadFailedTexture", "Hot-Reload failed for Texture %#", key.c_str() );
            _impl->pointKeptSRVAtMissingChecker( *pDevice, *pTexture, key ); // 다음 업로드가 그 번호를 다시 묶는다
        }
        _impl->clearLoadingFlag( key, pDevice );
        _impl->_arrivalCount.fetch_add( 1, std::memory_order_release );
        _impl->_generation.fetch_add( 1, std::memory_order_release );
        return bReloaded ? ReloadResult::Reloaded : ReloadResult::Failed;
    }

    // 렌더 타깃 크기를 받는 쪽: 카메라(컴포넌트 모델 코어, Graphics 아래 층)가 인터페이스로 찾는다. 캐시는 에셋 매니저와 수명이 같다. 공장이 그 매니저를 받으므로 매니저 공장이 먼저 돈다.
    SW_ENGINE_SUBSYSTEM( IRenderTargetDeclarationSink, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        AssetManager& assetManager = scope.get<AssetManager>();
        (void)scope.exposeMember( assetManager, assetManager.getAssetCache<TextureCache>().getRenderTargetDeclarationSink() ); // 주인은 캐시를 가진 에셋 매니저다
    } );

    Texture2D* AssetRefCache<Texture2D>::load( string_view path )
    {
        return engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().acquire( path );
    }

    TextureHandle AssetRefCache<Texture2D>::request( string_view path )
    {
        return engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().request( path, TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream );
    }

    TextureStreamingCounters TextureStreamingCounters::read( FrameProfilerSubsystem& profiler )
    {
        const auto readCounter = [&profiler]( ProfileKey key )
        { return profiler.getLastFrameCount( profiler.registerScope( key.c_str() ) ); };

        TextureStreamingCounters counters;
        counters._textureCount     = readCounter( ProfileKey::kTextureStreamingTextures );
        counters._belowWantedCount = readCounter( ProfileKey::kTextureStreamingBelowWanted );
        counters._missingMipCount  = readCounter( ProfileKey::kTextureStreamingMissingMips );
        counters._uploadsWaiting   = readCounter( ProfileKey::kTextureUploadWaiting );
        counters._residentBytes    = readCounter( ProfileKey::kTextureStreamingResidentBytes );
        counters._poolBytes        = readCounter( ProfileKey::kTextureStreamingPoolBytes );
        counters._bytesInFlight    = readCounter( ProfileKey::kTextureStreamingBytesInFlight );
        return counters;
    }
} // namespace sw

#include "TextureCache.cpp.gen.inl"
