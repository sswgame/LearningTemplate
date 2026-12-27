/**
 * @file TextureCache.h
 * @brief 경로를 키로 Texture2D 소유권을 관리합니다(MaterialCache 와 같은 구조).
 * @details 게임이 보는 헤더라 `Texture2D`(GPU 텍스처 · SRV)를 앞선 선언으로만 안다 — 텍스처 몸체가 필요한 쪽(렌더러 · 에디터)이 `Texture2D.h` 를 include 한다.
 *          SRV 번호 형식은 `Engine/Base/RHIDescriptorIndex.h` 에서 받는다 — 게임 타깃 가드가 `Engine/Rendering/Graphics/RHI`(RHIHandle.h)를 막는다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/IRenderTargetDeclarationSink.h"
#include "Engine/Base/RHIDescriptorIndex.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Data/Asset/Image/TextureMipLayout.h"
#include "Engine/Rendering/Graphics/Texture/TextureLayerBakeRequest.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DDSImageData;
    struct TextureStreamingSettings;
    class FrameCountLimit; // 값은 Engine/Base/Frame/FrameTimeBudget.h — 부르는 쪽이 include 한다(이 헤더의 포함 상한)

    /**
     * @brief 텍스처가 밉 스트리밍(아래쪽 밉 먼저 · 예산 내리기)을 받는가입니다 — 언리얼 `TextureGroup` · `NeverStream`, 유니티 `streamingMipmaps` 자리. 요청하는 쪽이 정한다(기본값 없음).
     * @details 화면 크기를 알리는 길(`TextureStreamingSubsystem` — 메시 머티리얼)이 있는 텍스처만 `Streamable` 이다. 그 밖(UI · 스프라이트 · 폰트 · 렌더 타깃 소비자 · 굽기 · 도구)은 화면 크기를 몰라
     *          늘 "안 보임" 으로 잡히므로 `NeverStream` 으로 밉 전부를 올리고 내리지 않는다. 같은 텍스처를 둘이 요청하면 `NeverStream` 이 이긴다(누군가 밉 전부가 필요하다).
     */
    ENUM()
    enum class TextureStreamingGroup : uint8
    {
        Streamable,  ///< 메시 머티리얼 — 비동기 로드는 아래쪽 밉부터, 예산을 넘으면 정책이 내린다
        NeverStream, ///< 밉 전부를 올리고 내리지 않는다
    };

    /**
     * @brief 한 프레임의 텍스처 밉 스트리밍 예산입니다(`TextureCache::updateStreaming`). 값은 `RenderSettings`(Config/Engine/EngineConfig.json `_render`)가 정본이다.
     * @details 정책 칸(유휴 프레임 · 바꾸기 최소 간격 · 올리기 여유)은 설정을 그대로 가리킨다. 칸을 옮겨 적었다가 다시 설정 꼴로 옮겨 적지 않는다.
     */
    struct TextureStreamingBudget
    {
        uint64                          _poolBytes{ 0 };        ///< 위쪽 밉으로 올린 텍스처 바이트 합의 상한(`TextureStreamingPool`)
        uint64                          _maxBytesInFlight{ 0 }; ///< 범위로 읽는 중 · 제출을 기다리는 위쪽 밉 바이트 합의 상한(MR-2 — 하나가 이보다 크면 혼자일 때만 읽는다)
        uint32                          _viewHeightPixels{ 0 }; ///< 주 뷰의 높이(픽셀). 화면 크기를 필요한 밉으로 바꾼다(0 이면 화면을 모르므로 올리고 내리는 판단을 하지 않는다, R6-6)
        const TextureStreamingSettings& _settings;              ///< 정책이 읽는 설정(`TextureStreamingPolicy::decide`)
    };

    /**
     * @brief 한 프레임에 텍스처 하나가 받은 스트리밍 요구입니다(`TextureCache::recordStreamingDemand`) — 화면 크기와, 그 메시 자리의 스트리밍 우선순위(셀 로드와 같은 값).
     * @details 위쪽 밉 줄은 우선순위가 급한 것 → 화면에서 큰 것 차례다(언리얼 텍스처 스트리머의 wanted mip 에 World Partition 스트리밍 소스 우선순위를 앞에 둔 꼴).
     */
    struct TextureStreamingDemand
    {
        float32  _screenSize{ 0.0f };           ///< 가장 큰 뷰의 화면 크기 × UV 밀도(`TextureStreamingSubsystem`) — 클수록 위쪽 밉을 먼저
        Priority _priority{ Priority::Lowest }; ///< 그 메시 자리를 덮는 스트리밍 소스 중 가장 급한 것(`SceneStreamingSubsystem::computePriorityAt`)

        /** @brief 같은 텍스처를 여럿이 알리면 큰 화면 크기와 급한 우선순위를 남깁니다. */
        void merge( const TextureStreamingDemand& other )
        {
            _screenSize = _screenSize > other._screenSize ? _screenSize : other._screenSize;
            _priority   = other._priority > _priority ? other._priority : _priority;
        }
        /**
         * @brief 다음 프레임(바퀴)의 요구를 받도록 표를 되돌립니다. 지난번에 알림이 있던 열쇠는 남겨(글을 다시 만들지 않는다) 요구만 지우고, 없던 열쇠는 지웁니다.
         * @details 남은 빈 요구(화면 크기 0)는 `merge` 의 항등원이고, 읽는 쪽은 "알림 없음" 으로 본다.
         */
        static void resetTable( unordered_map<string, TextureStreamingDemand>& mapDemand );
        /** @brief 열쇠 @p cacheKey 의 요구에 @p demand 를 합칩니다. 처음 보는 열쇠만 글을 만듭니다. */
        static void mergeInto( unordered_map<string, TextureStreamingDemand>& mapDemand, string_view cacheKey, const TextureStreamingDemand& demand );

        static constexpr uint32 kRoundFrames           = 4;    ///< 요구 한 바퀴(모든 프리미티브의 화면 크기 재기)를 나누는 프레임 수
        static constexpr uint32 kMaxPrimitivesPerFrame = 2048; ///< 한 프레임에 재는 프리미티브 수의 상한. 넘는 씬은 바퀴가 `kRoundFrames` 보다 길다
        /**
         * @brief 요구 한 바퀴에서 이번 프레임에 잴 프리미티브 수입니다(`TextureStreamingRound`). 올림 나누기라 `kRoundFrames` 프레임에 끝나고, `kMaxPrimitivesPerFrame` 을 넘지 않습니다.
         * @details @p bWholeRound 면 나누지 않고 상한까지 잰다 — 첫 바퀴(요구를 늦추지 않는다)와 결정적 실행(캡처가 나누기 전과 같은 프레임에 요구를 받는다)이다.
         */
        static uint32 computeSliceCount( uint32 primitiveCount, bool bWholeRound )
        {
            const uint32 quarter = primitiveCount / kRoundFrames + ( primitiveCount % kRoundFrames != 0 ? 1u : 0u );
            const uint32 wanted  = bWholeRound ? primitiveCount : quarter;
            return wanted < kMaxPrimitivesPerFrame ? wanted : kMaxPrimitivesPerFrame;
        }
    };

    /**
     * @brief 프레임에 나눠 재는 텍스처 요구의 바퀴입니다(`TextureStreamingSubsystem`) — 잴 구간과, 알리는 요구를 듭니다.
     * @details 올라가는 요구는 잰 프레임에 바로 알리고, 내려가는 요구만 바퀴 끝에 반영합니다. 바퀴 끝에만 알리면 새로 보이는 텍스처가 낡은 요구로 내려가거나 늦게 올라갑니다.
     */
    struct SW_API TextureStreamingRound
    {
        /** @brief 이번 프레임에 잴 칸 [`_begin`, `_begin` + `_count`) 입니다. */
        struct Slice
        {
            uint32 _begin{ 0 };
            uint32 _count{ 0 };
        };

        unordered_map<string, TextureStreamingDemand> _mapRound;     ///< 진행 중인 바퀴의 텍스처 캐시 열쇠별 요구
        unordered_map<string, TextureStreamingDemand> _mapPublished; ///< 알리는 요구 — 지난 바퀴에 이번 바퀴의 더 큰 요구를 합친 것
        uint32                                        _cursor{ 0 };  ///< 다음에 잴 칸
        uint32                                        _slotCount{ 0 };
        bool                                          _bFirstRound{ true }; ///< 비운 뒤 칸이 있는 바퀴를 아직 끝내지 않았다

        /** @brief 칸 @p slotCount 개 가운데 이번 몫을 정합니다. @p bFinishEachFrame(결정적 실행)이면 나누지 않고 상한까지 잽니다. */
        [[nodiscard]] Slice beginSlice( uint32 slotCount, bool bFinishEachFrame );
        /** @brief 이번 몫에서 잰 요구를 바퀴와 알리는 요구에 함께 합칩니다. */
        void record( string_view cacheKey, const TextureStreamingDemand& demand );
        /** @brief 몫을 마칩니다. 바퀴가 끝났으면 그 바퀴의 값이 알리는 요구가 됩니다. */
        void endSlice();
        /** @brief 뷰 컷 — 다음 몫이 처음부터 모든 칸을 잽니다(옛 시점의 차례를 잇지 않는다). 알리는 요구는 둡니다. */
        void restart()
        {
            _cursor      = 0;
            _bFirstRound = true;
        }
        /** @brief 진행 중인 바퀴와 알리는 요구를 버립니다. */
        void clear();
    };

    /** @brief 텍스처 밉 스트리밍 줄의 한때 사본입니다(개발 명령 `world.streamqueue` · 감시 값 `Texture.StreamingQueueCount`). */
    struct TextureStreamingQueueSnapshot
    {
        vector<TextureMipRequest> _listWaiting;         ///< 읽기를 기다리는 밉 요청(줄 차례 — 지난 정렬의 우선순위가 적혀 있다)
        uint32                    _readingCount{ 0 };   ///< 범위를 읽는 중이거나 제출을 기다리는 요청 수
        uint32                    _uploadingCount{ 0 }; ///< 업로드를 제출해 끝남을 기다리는 텍스처 수
    };

    class IRHIDevice;
    class Texture2D;
    class TextureLoadOperation;
    enum class TextureResidency : uint8; // 값은 Texture2D.h — 로드 작업이 칸으로만 든다

    /** @brief 텍스처 로드 핸들입니다. 핸들이 살아 있는 동안 준비된 텍스처의 참조 하나를 쥡니다(놓으면 `release` 와 같다). */
    using TextureHandle = AssetHandle<TextureLoadOperation>;

    /**
     * @class TextureCache
     * @brief 리소스 상대 경로를 키로 Texture2D 를 소유합니다. 머티리얼은 포인터만 빌립니다.
     * @note 디바이스 수명은 이 캐시의 일이 아닙니다. `Texture2D` 가 `RHIRenderResource` 라서 스스로 통보받습니다.
     * @note 공용 표(`AssetLoadTable`) 밖에 둔다. 항목을 지울지는 참조 수와 올리는 중 · 밉 올리는 중 · CPU 고정 표시가 함께 정하고, 그 표시는 업로드 펌프 · 스트리밍이
     *       같은 맵 잠금 아래에서 바꾼다. 표에 얹으면 `acquire` · `find` 가 표의 잠금과 이 잠금을 둘 다 잡는다(찾기 경로의 잠금이 는다).
     * @note `MaterialCache` 와 구조가 같습니다. 갈라지는 부분은 그쪽 헤더에 적어 두었습니다. 두 벌이
     *       어긋나 있던 적이 있으므로, 다음에 한쪽을 고칠 때 다른 쪽도 같이 보십시오.
     * @note 렌더 텍스처: `rendertarget/` 로 시작하는 경로는 파일이 아니라 렌더 타깃입니다(`Texture2D::createRenderTarget`). 카메라가 그 경로로
     *       그리고(`CameraRenderOutput`), 머티리얼은 DDS 와 같은 경로(`acquire`)로 빌려 읽습니다. 크기는 처음 만들 때 정해집니다. 카메라가
     *       `declareRenderTarget` 으로 먼저 알리면 그 크기, 아니면 `kDefaultRenderTargetSize` 입니다.
     * @note 렌더 타깃 크기를 받는 인터페이스(`IRenderTargetDeclarationSink`)는 상속하지 않는다. 캐시가 가진 어댑터 멤버가 구현해 이 캐시로 넘기고,
     *       `getRenderTargetDeclarationSink` 가 그 멤버를 준다(언리얼 `IModularFeatures` 도 기능 구현을 따로 된 객체로 건다).
     */
    REFLECT( DevOnly )
    class SW_API TextureCache final : public AssetCacheBase
    {
    public:
        REFLECT_BODY( DevOnly );
        /** @brief 캐시 진입점(요청 · 렌더 타깃 크기 · 다시 읽기)이 거는 할당 태그입니다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Texture;
        /** @brief 레지스트리의 종류 이름입니다. `AssetManager::getAssetCache<T>()` 가 이것으로 찾습니다. 종류 정의(`Texture2D::kAssetType`)와 같은 이름 하나를 읽는다(종류 헤더를 끌면 이 헤더의 포함 수 상한을 넘는다). */
        static constexpr const utf8* kAssetTypeName = IRenderTargetDeclarationSink::kTextureAssetName;
        /// @brief 렌더 텍스처 경로의 접두사입니다.
        static constexpr const utf8* kRenderTargetPrefix = IRenderTargetDeclarationSink::kPathPrefix;
        /// @brief 크기를 알리지 않은 렌더 텍스처의 한 변(px)입니다.
        static constexpr uint32 kDefaultRenderTargetSize = 256;
        /// @brief CPU 텍스처 경로의 접두사입니다(`createCPUTexture`).
        static constexpr const utf8* kCPUTexturePrefix = "cpu/";
        /** @brief 기억하는 최근 굽기 수입니다(`wasLayerBakedAfter`). 프레임마다 묻는 쪽이 놓치지 않을 만큼 크다. */
        static constexpr uint32 kBakeHistoryCount = 256;
        /** @brief 빈 캐시로 만듭니다. */
        TextureCache();
        /** @brief 캐시를 해제합니다. */
        ~TextureCache() override;
        TextureCache( const TextureCache& )            = delete;
        TextureCache& operator=( const TextureCache& ) = delete;
        /**
         * @brief 텍스처 품질(`-gv_textureMipDrop` — 사용자 설정 graphics.textureQuality)의 사본을 지금 변수 값으로 다시 뜹니다. 게임 스레드 전용(Debug 단언)입니다.
         * @details 로드 워커 · 렌더 스레드(업로드 펌프 · 스트리밍)는 변수 대신 이 사본을 읽는다. 만들 때 한 번, 그 뒤 게임 스레드가 패킷을 짓기 시작할 때마다 부른다(`RenderPacketBuilder::beginPacket`).
         */
        void refreshQualitySettings();
        /** @brief 이 캐시가 다루는 에셋 종류의 이름입니다. */
        const utf8* getAssetTypeName() const override { return kAssetTypeName; }

        /**
         * @brief 경로의 텍스처 로드를 요청합니다. 이미 올라가 있으면 `Ready` 핸들, 같은 경로를 읽는 중이면 그 로드의 핸들, 아니면 새 로드입니다.
         * @details 로드는 두 단계다. DDS 읽기와 확인은 워커에서(`Texture2D::readImage`), GPU 업로드는 디바이스를 쓰는 스레드에서 한다 — DX11 은 즉시 컨텍스트로,
         *          GL 은 스레드에 묶인 컨텍스트로 올리므로 워커에서 올릴 수 없다. 업로드는 렌더 스레드가 프레임마다 `completePendingLoads` 로 하거나, 그 스레드에서
         *          `wait()` 한 쪽이 그 자리에서 한다. 렌더 텍스처 · CPU 텍스처는 읽을 파일이 없어 업로드 단계만 있다.
         *          수명 계약: 핸들이 준비된 텍스처의 참조 하나를 쥐고, 마지막 핸들이 사라질 때 놓는다.
         *          SRV 번호 계약(R-6): 새로 읽는 항목은 시작할 때 번호를 예약해 로드 중 텍스처를 가리키게 하고(`IRHIDevice::reserveBindlessTexture`), 업로드가 끝나면
         *          같은 번호를 진짜 텍스처로, 실패하면 누락 체커로 다시 묶는다. 받은 쪽은 `TextureLoadOperation::getStableSRV` 를 한 번 받아 쥐면 된다 — 밉 올리기 · 핫 리로드 ·
         *          크기 변경도 같은 번호를 다시 묶는다(언리얼 `FD3D12BindlessDescriptorManager` 도 번호 할당은 스레드 안전이고 디스크립터 갱신은 렌더 스레드가 나중에 한다).
         *          자리 텍스처(엔진 기본 에셋의 로드 중 텍스처 · 누락 체커)는 처음 비동기 요청이 동기로 올려 둔다. 엔진 서비스가 없으면(도구 · 테스트) 예약하지 않는다.
         *          같은 경로를 읽는 중인 로드를 받으면 그 로드가 올릴 디바이스를 @p pDevice 로 바꾼다 — 앞서 요청한 디바이스는 이미 내려갔을 수 있다.
         * @param placement 새 로드의 로드 단계(디스크 읽기)를 어디서 시작하는가입니다. `CallingThread` 여도 업로드는 `wait()` 나 펌프가 한다.
         * @details 디바이스는 받지 않는다 — 엔진이 붙인 디바이스(`linkDevice`)에 올린다. 게임 스레드 · 에디터는 RHI 를 모른다(언리얼 `UTexture` 게임 스레드 API 와 같다).
         *          예전에는 디바이스를 인자로 받아 에디터 패널 · 인스펙터 · 게임 인터페이스까지 디바이스가 관통했다.
         */
        /// @param group 밉 스트리밍을 받는가(`TextureStreamingGroup`) — 메시 머티리얼만 `Streamable` 이다. 같은 텍스처를 `NeverStream` 으로 요청하면 그것이 이긴다.
        TextureHandle request( string_view relativePath, TaskExecutionThread placement, TextureStreamingGroup group );
        /** @brief 올릴 디바이스를 붙이거나(엔진이 RHI 를 세울 때) 뗍니다(nullptr, 내릴 때). 붙은 디바이스가 없으면 `request` 는 실패 핸들을 돌려준다. */
        void linkDevice( IRHIDevice* pDevice );
        /** @brief 붙은 디바이스입니다(`linkDevice`). 없으면 nullptr 입니다. */
        IRHIDevice* getBoundDevice() const;
        /** @brief 캐시가 쥔 자리 텍스처 참조를 놓고 자리를 비웁니다(붙은 디바이스에서). 다음 `ensurePlaceholderTextures` 가 다시 올린다. 그 디바이스를 떼기 전에 부른다. */
        void releasePlaceholderTextures();
        /**
         * @brief 자리 텍스처(로드 중 텍스처 · 누락 체커)를 올려 둡니다. 엔진 서비스가 없으면 아무것도 하지 않는다.
         * @details 동기 `acquire` 로 올리므로 디스크를 읽는다. 엔진은 장치를 묶은 게임 스레드에서 한 번 부른다(`SceneRHISubsystem`). 첫 비동기 요청이 렌더 스레드 패킷(VFX 텍스처)에서
         *          오면 그 안은 디스크 읽기가 금지다. 비동기 요청도 부르지만 이미 올라 있으면 바로 돌아간다. 디바이스 교체로 GPU 자원을 잃었으면 다시 올린다.
         */
        void ensurePlaceholderTextures();
        /**
         * @brief 붙은 장치가 지원하는 첫 형식 묶음의 파일 접미사입니다(`TextureFormatFamily`, `linkDevice` 가 정한다). BC(데스크톱)는 빈 글이고 임포트한 DDS 를 그대로 읽습니다. 어느 스레드에서든 부릅니다.
         */
        string getFormatVariantSuffix() const;
        /**
         * @brief 경로의 텍스처를 확보하고 GPU 에 업로드합니다(렌더 텍스처 경로면 렌더 타깃을 만듭니다). 실패하면 nullptr 입니다.
         * @details `request` 와 같은 로드 작업을 기다린다(새 로드는 이 자리에서 읽는다) — 디바이스를 쓰는 스레드에서만 부른다(업로드를 그 자리에서 한다).
         *          수명 계약: 성공하면 참조를 하나 셉니다. 돌려준 포인터는 짝이 되는 `release` 까지 살아 있습니다(객체는 `unique_ptr` 이라
         *          맵이 원소를 옮겨도 주소가 그대로입니다). 같은 경로를 동시에 원한 스레드는 같은 로드를 기다려 받습니다.
         */
        Texture2D* acquire( string_view relativePath );
        /**
         * @brief 워커가 읽기를 마친 텍스처를 @p pDevice 에 올립니다(렌더 스레드, 프레임 기록 전 한 번, `FrameRenderer::updateTextureUploads`). 끝낸(bindless 에 등록해 공개한) 수를 반환합니다.
         * @details 업로드는 세 단계다(RHIAsyncUploads U8) — 워커 읽기 → 이 함수가 `beginUpload`(텍스처 생성 · 제출, 기다리지 않는다) → 이후 프레임의 이 함수가 `finishUpload`
         *          (`pollTransfer` 가 `Complete` 면 bindless 등록과 공개). 같은 호출이 이미 제출한 로드의 끝남 확인을 먼저 하고, @p maxCount 는 새로 제출하는 수에 적용한다
         *          (확인은 값싸다). `Busy` 면 그 프레임의 나머지 제출을 미루고 다음 프레임에 다시 낸다. 블로킹이 아닌 길이라 `wait()` 한 쪽이 있으면 그쪽이 먼저 끝낸다.
         *          한 프레임에 @p maxCount 개까지만 제출한다 — 한꺼번에 도착한 수백 장이 한 프레임을 늘리지 않게(언리얼 텍스처 스트리밍의 프레임당 예산과 같다).
         *          요청한 디바이스가 아니라 지금 올리는 디바이스로 올린다 — 요청 뒤 디바이스가 내려가고(백엔드 교체 · 테스트의 디바이스 차례) 새로 섰으면 옛 주소는 죽었다.
         */
        uint32 completePendingLoads( IRHIDevice* pDevice, FrameCountLimit maxCount );
        /**
         * @brief `completePendingLoads` 의 차단 판입니다 — 기다리는 로드를 상한 없이 모두 제출하고 업로드 끝남까지 기다립니다(결정적 실행, `DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`).
         * @details 스테이징이 차서 `Busy` 로 돌아간 로드는 앞 업로드가 끝난 뒤 다시 낸다 — 두 목록이 빌 때까지 되풀이한다. 끝낸 수를 반환합니다.
         */
        uint32 flushPendingLoads( IRHIDevice* pDevice );
        /**
         * @brief 아래쪽 밉만 올린 텍스처(비동기 로드, `TextureResidency::StreamingBase`)의 위쪽 밉을 업로드합니다(렌더 스레드, 기록 전, `completePendingLoads` 뒤). 바꿔 끼운 수를 반환합니다.
         * @details 텍스처 밉 스트리밍(계획 PreloadAndLOD P6)이다 — 첫 화면은 작은 밉으로 빨리 나오고 위쪽 밉은 한 프레임에 @p maxUpgrades 개씩 들어온다(먼저 읽힌 것부터).
         *          새 GPU 텍스처로 바꿔 끼우고 SRV 번호는 그대로 다시 묶는다(R-6 — 머티리얼은 다시 받지 않는다). 옛 텍스처는 게임 스레드가 해제한다(`releaseRetiredTextures`).
         *          그 사이 놓인 텍스처 · 다른 디바이스의 텍스처는 건너뛴다(다시 업로드할 때 밉 전부가 올라간다).
         *          풀 예산(`TextureStreamingBudget::_poolBytes`)을 넘는 승급은 내지 않는다 — 그 텍스처부터 줄에 남아 아래쪽 밉 그대로다(예약은 `TextureStreamingPool`).
         *          줄은 밉 요청(`TextureMipRequest`)만 든다(MR-2): 꺼낼 때 그 밉 구간을 IO 스레드가 범위로 읽고(`AssetIO::readBinaryAssetAsync`), 다 읽은 것을 다음 호출이
         *          제출한다. 읽는 중 · 제출 대기 바이트의 합은 `TextureStreamingBudget::_maxBytesInFlight` 아래다. 읽는 사이 마지막 참조가 놓여도 올린다(유예 중에 다시 잡는다).
         *          내리기(R6-6): 알린 화면 크기를 필요한 밉으로 바꿔 항목에 적고, 풀 예산을 넘으면 `TextureStreamingPolicy` 가 고른 텍스처를 작은 밉 사슬로 다시 만들어 같은 SRV 번호에
         *          다시 묶는다(읽기 · 제출은 올리기와 같은 줄). 내린 텍스처가 다시 보이고 예산이 남으면 필요한 밉까지 다시 올린다.
         *          결정적 실행(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`)이면 앞 프레임에 낸 위쪽 밉 읽기와 제출한 업로드의 끝남을 이 자리에서 기다리고 업로드 바이트 예산을 풀어, 밉이 오는 때가
         *          IO · GPU 속도 대신 프레임 수로만 정해진다(DX11 은 첫 단계에서 늦게 와 같은 시나리오가 체인 위치에 따라 다른 사진을 냈다).
         */
        uint32 updateStreaming( IRHIDevice* pDevice, const TextureStreamingBudget& budget, FrameCountLimit maxUpgrades );
        /**
         * @brief 이번 프레임 텍스처마다의 스트리밍 요구(화면 크기 · 스트리밍 우선순위)를 알립니다(게임 스레드). 열쇠는 `AssetIndex::toCacheKey` 를 이미 거친 것이고, 화면 크기가 0 이하인 줄은 알리지 않습니다.
         * @details 텍스처 밉 요청 우선순위다(계획 PreloadAndLOD P10 — 언리얼 텍스처 스트리머의 wanted mip · 보이는 것부터). 같은 프레임에 여러 번 부르면 합친다(`TextureStreamingDemand::merge`).
         *          `updateStreaming` 이 위쪽 밉을 기다리는 줄을 우선순위가 급한 것 → 화면 크기의 내림차순(알리지 않은 것은 `Lowest` · 0, 같으면 먼저 읽힌 순)으로 정렬해 쓰고 알림을 비운다 — 한 프레임 안의 값이다.
         *          우선순위는 그대로 밉 구간 읽기의 IO 우선순위다(셀 내용 읽기와 같은 큐 · 같은 규칙).
         */
        void recordStreamingDemand( const unordered_map<string, TextureStreamingDemand>& mapDemand );
        /** @brief 밉 스트리밍 줄의 사본입니다(게임 스레드 · 개발 도구 — 잠금 하나 동안 복사한다). */
        [[nodiscard]] TextureStreamingQueueSnapshot captureStreamingQueue() const;
        /**
         * @brief 스트리밍이 바꿔 끼운 옛 GPU 자원을 해제합니다(게임 스레드, 프레임마다 — `Engine`). `releaseHandle` 이 이미 만든 패킷이 끝날 때까지 미룬다.
         * @details 렌더 스레드에서 바로 해제하면 옛 SRV 번호를 값으로 가진(게임 스레드가 이미 만든) 패킷이 끝나기 전에 그 번호가 다른 텍스처에 다시 쓰인다.
         */
        void releaseRetiredTextures( IRHIDevice* pDevice );
        /**
         * @brief 읽거나 올리는 중인 텍스처 수입니다(어느 스레드든). 위쪽 밉을 기다리는 텍스처와 아직 굽지 않은 층 굽기도 셉니다.
         * @details 시나리오의 스크린샷이 로드 중 텍스처 · 아직 작은 밉을 찍지 않게 기다릴 때 씁니다(`AutomationRunner`).
         */
        uint32 countLoadsInFlight() const;
        /** @brief 올라와 있는 파일 텍스처의 GPU 바이트 합입니다(어느 스레드든, 올라온 밉만). 진단 읽기다(감시 값 `Texture.ResidentMegabytes`). */
        [[nodiscard]] uint64 computeResidentBytes() const;
        /**
         * @brief 지금까지 도착한 텍스처 수입니다(어느 스레드든). 첫 로드가 끝나거나 다시 읽은(핫 리로드) 뒤 오릅니다 — 그때 안정 SRV 번호는 이미 새 텍스처를 가리킵니다.
         * @details 안정 번호(R-6)라 도착이 머티리얼 · 프리미티브를 더럽히지 않는다. 도착 전 그림을 캐시하는 쪽(그림자 캐시)이 이 수로 다시 그린다.
         *          밉 올리기 · 내리기는 세지 않는다 — 카메라가 움직일 때마다 바뀌어 캐시가 늘 버려진다(모양은 작은 밉과 같다).
         */
        [[nodiscard]] uint64 getLoadedCount() const;
        /**
         * @brief 키가 가리키는 텍스처나 그 GPU 자원(핸들)이 바뀔 때마다 오르는 세대입니다(어느 스레드든). 로드 끝 · 다시 읽기 · 렌더 텍스처 다시 만들기 · 밉 올리기 · 내리기 끝 · 장치 교체 · 비우기에서 오른다.
         * @details 옛 핸들이 해제 줄로 가는 세 곳(`_retired.add`)이 모두 올린다. `find` 로 찾은 텍스처의 핸들을 쥔 쪽(에디터 썸네일)이 같은 세대면 다시 찾지 않는다.
         */
        [[nodiscard]] uint64 getGeneration() const;
        /** @brief 렌더 텍스처 경로(`rendertarget/...`)이면 true 입니다. */
        static bool isRenderTargetPath( string_view relativePath );
        /** @brief CPU 텍스처 경로(`cpu/...`)이면 true 입니다. */
        static bool isCPUTexturePath( string_view relativePath );
        /**
         * @brief CPU 픽셀(RGBA8 밉 하나, 행 사이에 빈틈 없음)을 원본으로 하는 텍스처를 @p relativePath(`cpu/...`)에 만듭니다(게임 스레드). GPU 자원은 첫 `acquire` 가 업로드합니다.
         * @details 언리얼 랜드스케이프 가중치 맵이나 유니티 `TerrainData` 알파맵처럼 한 소유자만 쓰는 텍스처입니다(지형마다의 스플랫). 원본은 캐시가 보관하고
         *          `requestRegionUpdate` 가 고치므로 디바이스를 다시 만들어도 칠한 내용이 남습니다. 항목은 `releaseCPUTexture` 까지 남습니다(참조가 0 이면 GPU 자원만 해제합니다).
         * @return 경로가 `cpu/` 가 아니거나, 이미 있거나, 크기가 틀리면 false 입니다.
         */
        [[nodiscard]] bool createCPUTexture( string_view relativePath, uint32 width, uint32 height, vector<uint8> rgbaBytes );
        /** @brief 이 캐시에서 겹치지 않는 CPU 텍스처 경로(`cpu/<stem><번호>`)를 새로 냅니다. 놓인 경로를 다시 쓰지 않도록 번호는 늘기만 한다 — 번호 공간의 주인은 경로 공간의 주인(이 캐시)이다. */
        [[nodiscard]] string makeUniqueCPUTexturePath( string_view stem );
        /** @brief `createCPUTexture` 로 만든 항목을 놓습니다(게임 스레드). 빌린 머티리얼이 남아 있으면 그쪽의 마지막 `release` 가 지웁니다. */
        void releaseCPUTexture( string_view relativePath );
        /** @brief `IRenderTargetDeclarationSink::declareRenderTarget` 이 남긴 크기 · 색 공간을 지웁니다. 이미 만든 텍스처는 건드리지 않고, 다음 선언은 처음 선언처럼 받는다. */
        void removeRenderTargetDeclaration( string_view relativePath );
        /**
         * @brief 렌더 텍스처의 크기와 색 공간을 받는 객체입니다(게임 스레드, 카메라가 붙을 때). 수명은 이 캐시와 같습니다. 선언 몸통은 이 객체 하나입니다 — 캐시에 같은 이름의 함수를 따로 두지 않는다.
         * @details 크기는 이미 만들어진 것에 걸지 않습니다(다음에 새로 만들 때부터). 머티리얼이 카메라보다 먼저 빌려도 같은 크기로 만들어지게 한다. 렌더러는 항상 텍스처의 실제 크기로 그립니다.
         *          색 공간은 이미 만든 텍스처에도 건다. 먼저 알린 것과 다르면 오류를 남기고 먼저 알린 것을 지킨다.
         *          카메라(아래 층)는 엔진 범위의 `IRenderTargetDeclarationSink` 로 찾아 부른다(등록 줄이 이 객체를 그 타입으로 건다).
         */
        IRenderTargetDeclarationSink& getRenderTargetDeclarationSink() { return _renderTargetDeclarationSink; }
        /**
         * @brief 이미 만든 렌더 텍스처를 새 크기로 다시 만듭니다(렌더 스레드, 기록 전에). 크기가 같거나 아직 없으면 크기만 알리고 false 입니다.
         * @details 언리얼 `UTextureRenderTarget2D::ResizeTarget` 에 해당합니다. 위젯이 그리기 크기를 바꾼 캔버스 대상처럼, 먼저 만든 크기가 낡은 경우에 씁니다.
         *          `Texture2D` 객체는 그대로 두고 GPU 자원만 바꿉니다(빌린 포인터가 그대로 유효합니다). SRV 번호는 지켜 새 타깃으로 다시 묶으므로(R-6)
         *          머티리얼은 다시 받지 않는다. 만들지 못하면 그 번호를 누락 체커로 다시 묶는다. 옛 타깃은 해제 줄로 가므로 기다리지 않는다.
         * @return 다시 만들었으면 true 입니다. 실패는 로그를 남깁니다.
         */
        bool resizeRenderTarget( string_view relativePath, uint32 width, uint32 height, IRHIDevice* pDevice );
        /**
         * @brief 경로의 텍스처를 디스크에서 다시 읽어 GPU 에 업로드합니다(에디터 핫 리로드).
         * @details 캐시에 없으면 아무 일도 하지 않습니다. 아무도 안 쓰는 것을 업로드할 이유가 없습니다.
         *          `Texture2D` 객체는 그대로 두고 내용만 교체합니다. 머티리얼이 포인터를
         *          빌려 가 있으므로 객체를 바꾸면 빌린 쪽이 해제된 것을 가리킵니다.
         *          파일을 GPU 자원을 놓기 전에 읽는다 — 읽지 못하면(깨진 DDS · 반쯤 쓰인 파일) 옛 텍스처를 그대로 두고 Failed 입니다.
         */
        [[nodiscard]] ReloadResult reload( const AssetID& assetID );
        /**
         * @brief 이미 가진 텍스처를 참조 수를 바꾸지 않고 찾습니다. 없거나 처음 업로드하는 중이면 nullptr 입니다.
         * @warning 빌린 포인터입니다. 누군가 `acquire` 로 참조를 잡고 있는 동안만 유효하고, 마지막 `release` 나 `clear` 뒤에는 해제된 객체입니다.
         *          저장하지 말고 그 자리에서 쓰십시오. 오래 보관해야 하면 `acquire` 와 `release` 짝으로 빌립니다.
         */
        const Texture2D* find( string_view relativePath ) const;
        /**
         * @brief 이미 가진 텍스처의 사각형 구간을 새 픽셀로 바꿔 달라고 맡깁니다(게임 스레드, 지형 스플랫 칠하기). 실제 업로드는 렌더 스레드의 `flushRegionUpdates` 가 합니다.
         * @details @p rgbaBytes 는 RGBA8 순서의 빈틈없는 행(`width × 4` 바이트) × @p height 입니다. 텍스처가 BGRA8 이면 렌더 스레드가 채널을 바꿔 업로드하고,
         *          다른 포맷이거나 그때 캐시에 없으면 버립니다(경고). 밉 0 만 업로드하므로 밉이 없는 텍스처(지형 스플랫 같은 CPU 텍스처)용입니다.
         *          업로드는 호출당 비용이 들므로 부르는 쪽이 한 프레임의 변경을 사각형 하나로 모아 한 번 부릅니다. 디스크의 DDS 는 바꾸지 않으므로
         *          디바이스를 다시 만들거나(`initRHI`) `reload` 하면 디스크 내용으로 돌아갑니다. 내용이 남아야 하면 CPU 텍스처(`createCPUTexture`)에 씁니다.
         *          CPU 텍스처는 GPU 에 없어도 원본을 고칩니다.
         */
        void requestRegionUpdate( string_view relativePath, uint32 x, uint32 y, uint32 width, uint32 height, vector<uint8> rgbaBytes );
        /**
         * @brief 맡겨 둔 구간 업로드를 냅니다(렌더 스레드, 프레임 기록 전 한 번, `FrameRenderer::updateTextureUploads`). GPU 완료를 기다리지 않습니다.
         * @details @p pDevice 가 nullptr 이면 CPU 텍스처의 원본만 고치고 나머지는 버립니다(GPU 없는 테스트).
         *          RHI 가 `Busy` 를 돌려주면 그 구간부터 이번 차례의 나머지를 다음 프레임으로 미루고(순서 유지), `Rejected` 는 오류를 남기고 버립니다.
         * @return 반영한 구간 수입니다(원본만 고친 것과 받아들여진 제출).
         */
        uint32 flushRegionUpdates( IRHIDevice* pDevice );
        /**
         * @brief UV 공간 층 굽기를 맡깁니다(게임 스레드). 렌더 스레드가 다음 프레임 프리패스에서 그린다(`takeLayerBakes`). 같은 결과 타깃(`_albedoTarget`)의 앞 요청은 대체한다.
         * @details 요청이 짚는 텍스처(밑 · 마스크 · 번짐 · 타깃)는 부르는 쪽이 핸들로 쥐고 있어야 한다 — 렌더 스레드는 `find` 로 읽고, 아직 없으면 다음 프레임으로 미룬다(`deferLayerBake`).
         *          구간 갱신(`requestRegionUpdate`)과 같은 맡김 줄이다 — 렌더 타깃의 내용을 바꾸는 주인이 경로 공간의 주인(이 캐시)이다.
         */
        void requestLayerBake( TextureLayerBakeRequest request );
        /** @brief 그리지 못한 굽기를 다음 프레임으로 돌려놓습니다(렌더 스레드). 그 사이 같은 결과의 새 요청이 들어왔으면 버립니다. */
        void deferLayerBake( TextureLayerBakeRequest request );
        /**
         * @brief 맡겨 둔 굽기 가운데 텍스처가 모두 와 있는 것을 이번 프레임에 그릴 것으로 옮깁니다(렌더 스레드, 이번 프레임의 로드를 끝내기 전 — `FrameRenderer::updateTextureUploads`).
         * @details 예약한 SRV 번호의 다시 묶기는 다음 프레임부터 셰이더에 보인다. 이번 프레임에 끝난 텍스처로 구우면 로드 중 텍스처가 결과에 굳는다 — 굽기는 한 번뿐이다.
         */
        void selectReadyLayerBakes();
        /** @brief `selectReadyLayerBakes` 가 고른 굽기를 모두 가져갑니다(렌더 스레드, 프레임 프리패스). @p outListRequest 는 비우고 채운다. */
        void takeLayerBakes( vector<TextureLayerBakeRequest>& outListRequest );
        /** @brief 결과 타깃 @p albedoTarget 의 굽기를 기록했다고 적습니다(렌더 스레드). 머티리얼이 그 프레임 뒤의 그리기에서 읽으면 구운 내용이다(같은 큐의 제출 순서). */
        void recordLayerBaked( const string& albedoTarget );
        /** @brief 지금까지 그린 굽기 번호입니다(게임 스레드가 맡길 때 적어 두고 `wasLayerBakedAfter` 에 넘긴다). */
        uint32 getLayerBakeSerial() const;
        /**
         * @brief @p albedoTarget 의 굽기가 번호 @p serial 뒤에 그려졌으면 true 입니다(게임 스레드 — 새 결과로 머티리얼을 바꿀 때를 고른다. 바꾸기 전에는 옛 결과를 그린다).
         * @details 같은 결과를 여러 캐릭터가 기다려도 모두 본다(지우지 않는다). 최근 `kBakeHistoryCount` 개만 기억한다 — 맡긴 쪽은 프레임마다 묻는다.
         */
        bool wasLayerBakedAfter( string_view albedoTarget, uint32 serial ) const;
        /** @brief 참조를 하나 놓습니다. 0 이 되면 파일 텍스처는 `collectUnused` 가 유예 뒤에, 렌더 · CPU · 덜 올라온 텍스처는 그 자리에서 GPU 자원까지 해제합니다(붙은 디바이스에서). */
        void release( string_view relativePath );
        /** @brief 놓인 지 오래된(`AssetCacheBase::collectUnused`) 텍스처를 GPU 자원까지 해제합니다. 게임 스레드가 부릅니다. */
        size_t collectUnused( uint32 graceFrames ) override;
        void   dropRetention() override;
        /** @brief 그 경로를 지금 캐시가 보관하고 있는지 반환합니다(`MaterialCache::isCached` 와 같은 뜻). */
        bool isCached( string_view relativePath ) const override;
        /** @brief 지금 보관 중인 항목 수입니다. */
        size_t getCachedCount() const override;
        /** @brief 쥔 에셋마다 한 줄입니다(`AssetCacheBase::collectMemoryEntries`). */
        void collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const override;
        /** @brief 캐시를 비웁니다(GPU 자원은 이미 해제되어 있어야 합니다). 종료 때만 부르며, 그 뒤 `acquire`, `find` 로 받은 포인터는 모두 무효입니다. */
        void clear() override;

    private:
        /** @brief 렌더 타깃 크기 수신 능력입니다. 선언 몸통이 여기 있고 캐시의 선언 표(`_mapRenderTargetDeclaration`)를 고칩니다(수명은 캐시와 같다). */
        class RenderTargetDeclarationSink final : public IRenderTargetDeclarationSink
        {
        public:
            explicit RenderTargetDeclarationSink( TextureCache& owner )
                : _owner{ owner }
            {
            }

            void declareRenderTarget( string_view relativePath, uint32 width, uint32 height, RenderTargetColorSpace colorSpace ) override;

        private:
            TextureCache& _owner;
        };

        friend class TextureLoadOperation; // 로드 작업이 항목 표(`Impl`)에 결과를 적고 참조를 놓는다
        struct Impl;

    public:
        /** @brief `declareRenderTarget` 이 알린 렌더 타깃의 크기 · 색 공간입니다(값 구조체라 공개다 — 테스트가 선언 표의 형식 이름을 쓴다). */
        struct RenderTargetDeclaration
        {
            uint32                 _width{ kDefaultRenderTargetSize };
            uint32                 _height{ kDefaultRenderTargetSize };
            RenderTargetColorSpace _colorSpace{ RenderTargetColorSpace::Undeclared };
        };

    private:
        /**
         * @brief 이번 프레임의 요구(@p mapFrameDemand — 화면 크기)를 항목의 필요한 밉 · 유휴 프레임에 적고, `TextureStreamingPolicy` 가 고른 내리기 · 다시 올리기를 줄 앞에 넣습니다(R6-6).
         * @details 내리기로 한 키를 @p outMapDemotionKey 에 담는다 — `updateStreaming` 이 줄에서 먼저 낸다. 바꾸는 중인 항목은 바이트만 세고 결정에서 뺀다.
         */
        void collectStreamingDecisions( const unordered_map<string, TextureStreamingDemand>& mapFrameDemand, const TextureStreamingBudget& budget, unordered_map<string, uint8>& outMapDemotionKey );
        /** @brief `completePendingLoads` · `flushPendingLoads` 의 본체입니다 — 제출한 로드의 끝남 확인(@p asyncWait 가 `Block` 이면 끝날 때까지) 뒤 @p maxCount 개까지 새로 제출합니다. */
        uint32 processPendingLoads( IRHIDevice* pDevice, uint32 maxCount, AsyncWait asyncWait );

    private:
        shared_ptr<Impl> _impl; ///< 로드 작업이 약한 참조로 가리킨다 — 캐시가 먼저 사라지면 로드 작업은 놓을 것이 없다
        /// @brief 엔진 범위에 `IRenderTargetDeclarationSink` 로 거는 객체입니다(`getRenderTargetDeclarationSink`).
        RenderTargetDeclarationSink _renderTargetDeclarationSink;
        atomic<uint32>              _cpuTextureSerial; ///< `makeUniqueCPUTexturePath` 의 다음 번호
        /// @brief 키(`AssetIndex::toCacheKey`) → 알린 크기 · 색 공간. 잠금은 `Impl::_mutex` 이다(항목 표와 같은 잠금 구간에서 읽고 쓴다).
        PROPERTY( Transient )
        unordered_map<string, RenderTargetDeclaration> _mapRenderTargetDeclaration;
    };

    /**
     * @class TextureLoadOperation
     * @brief 텍스처 로드 하나의 공유 상태입니다. 로드 단계(워커)는 DDS 를 읽고, 완료 단계(디바이스 스레드)는 GPU 에 올려 항목을 공개합니다.
     * @details 준비되면 참조 하나를 쥐고 소멸할 때 놓는다. 로드 단계의 실패(파일 없음 · 포맷)도 완료 단계에서 드러낸다 — 항목 표의 "올리는 중" 표시를
     *          내리는 곳을 완료 단계 하나로 두어, 실패한 로드가 표시를 남기는 길이 없게 한다.
     */
    class SW_API TextureLoadOperation final : public AssetLoadOperation
    {
    private:
        /** @brief 생성자를 `create` 만 부르게 하는 열쇠입니다(`make_shared` 가 부르려면 생성자가 공개여야 한다). */
        using CreateKey = OwnerKey<TextureLoadOperation>;

    public:
        using AssetType = Texture2D;

        /** @brief 항목이 무엇으로 올라가는지입니다. */
        ENUM()
        enum class Source : uint8
        {
            File = 0,     ///< DDS 파일
            RenderTarget, ///< `rendertarget/` — 알린 크기의 렌더 타깃
            CPUBytes,     ///< `cpu/` — 캐시가 보관한 CPU 원본
        };

        /** @brief 로드 작업을 만들고 자기 참조(`_pSelf`)를 채웁니다. 만드는 길은 이것 하나입니다(`getAsset` · 대기 목록이 자기를 공유 포인터로 되받는다). */
        static shared_ptr<TextureLoadOperation> create( string_view key, IRHIDevice* pDevice, Source source, Texture2D* pTexture, weak_ptr<TextureCache::Impl> pCache );
        TextureLoadOperation( const CreateKey&, string_view key, IRHIDevice* pDevice, Source source, Texture2D* pTexture, weak_ptr<TextureCache::Impl> pCache );
        /** @brief 쥔 참조를 놓습니다(`TextureCache::release` 와 같은 길). */
        ~TextureLoadOperation() override;

        /** @brief 준비된 텍스처입니다. 로드 작업(곧 참조)을 쥔 채 텍스처를 가리킵니다 — 받은 쪽이 쥐는 동안 참조가 남습니다. */
        shared_ptr<Texture2D> getAsset() const;
        /** @brief 텍스처 객체입니다(`Ready` 가 아니면 쓰지 않는다). 핸들이 살아 있는 동안 유효합니다. */
        Texture2D* getTexture() const { return _pTexture; }
        /**
         * @brief 올라간 GPU 텍스처의 정체(`Texture2D::getResidencySerial`)입니다. 준비 전이거나 올라가 있지 않으면 0 입니다.
         * @details 디바이스 교체 · 크기 바꾸기로 값이 바뀐다 — 게임 코드는 같은지만 본다(RHI 형식 · `Texture2D.h` 를 모르고 다시 구울지 정한다).
         */
        uint64 getResidentIdentity() const;
        /**
         * @brief 이 로드의 텍스처를 가리키는 bindless 번호입니다 — 머티리얼이 한 번 받아 쥔다(R-6). 로드 중이면 로드 중 텍스처, 끝나면 진짜 텍스처, 실패하면 누락 체커를 가리킨다.
         * @details 어느 스레드에서든 부른다. 예약하지 못한 로드(엔진 서비스 없음 · 표가 참)와 시작 전에 실패한 로드는 kInvalidDescriptorIndex 다 — 받는 쪽이 누락 체커를 따로 빌린다.
         */
        RHITextureSRVIndex getStableSRV() const;

    protected:
        [[nodiscard]] expected<void> runLoad() override;
        bool                         hasCompletion() const override { return true; }

        /** @brief 완료 1단계 — 텍스처를 만들고 업로드를 제출합니다(`Texture2D::beginUploadFromImage`). 블로킹이면 이어서 끝까지 기다립니다. */
        [[nodiscard]] expected<AssetCompletionStep> beginCompletion( AsyncWait asyncWait ) override;

        /** @brief 완료 2단계 — 업로드가 끝났는지 보고 bindless 에 등록해 항목을 공개합니다(`Texture2D::finishUpload`). */
        [[nodiscard]] expected<AssetCompletionStep> pollCompletion( AsyncWait asyncWait ) override;
        void                                        onAwaitingCompletion() override;
        void                                        onUploadSubmitted() override;

    private:
        /** @brief 스트리밍 로드의 읽기입니다(워커) — 머리로 밉 구간을 구하고 꼬리 밉(스트리밍 기반이 올리는 밉부터 끝까지)만 읽는다(MR-3). 읽은 바이트 수를 돌려줍니다. */
        [[nodiscard]] expected<uint64> readHeadAndTail();
        /** @brief 두 대기 목록에서 이 로드 작업을 뺍니다(다른 스레드가 먼저 집었거나 끝났을 때). */
        void removeFromPollLists( TextureCache::Impl& cache );
        /** @brief 업로드가 끝난(또는 실패한) 뒤의 마무리입니다 — 항목을 공개하고 결과를 단계 결과로 바꿉니다. */
        [[nodiscard]] expected<AssetCompletionStep> finalizeLoad( TextureCache::Impl& cache, bool bReady );

    private:
        friend class TextureCache;                    // 캐시 적중은 단계를 거치지 않고 참조를 쥔 `Ready` 로 만든다 · 렌더 타깃 크기를 적는다
        unique_ptr<DDSImageData>       _pImage;       ///< 로드 단계가 읽은 그림(파일만). 완료 단계가 올리고 버린다
        string                         _readPath;     ///< 로드 단계가 실제로 읽은 파일(형식 변형이면 변형 파일) — 위쪽 밉을 범위로 다시 읽는다(MR-2)
        TextureMipLayout               _mipLayout;    ///< 머리로 구한 밉 구간(스트리밍 로드만 — MR-3)
        vector<uint8>                  _tailBytes;    ///< 머리 + 꼬리로 읽은 꼬리 밉 바이트(스트리밍 로드만 — `_pImage` 대신). 완료 단계가 올리고 버린다
        uint32                         _tailFirstMip; ///< 꼬리의 가장 큰 밉
        string                         _loadError;    ///< 로드 단계의 실패 이유 — 완료 단계가 드러낸다
        weak_ptr<TextureCache::Impl>   _pCache;
        weak_ptr<TextureLoadOperation> _pSelf;    ///< 자기 자신(`create` 가 채운다) — 별칭 포인터 · 대기 목록이 쥘 공유 포인터를 얻는다
        atomic<IRHIDevice*>            _pDevice;  ///< 올릴 디바이스 — 마지막으로 요청한 쪽 · 펌프가 자기 것으로 바꾼다(처음 요청한 디바이스는 이미 내려갔을 수 있다)
        Texture2D*                     _pTexture; ///< 항목의 텍스처 객체(항목이 소유한다)
        uint32                         _renderTargetWidth;
        uint32                         _renderTargetHeight;
        Source                         _source;
        TextureResidency               _residency;           ///< 파일을 업로드할 밉 범위 — 비동기 로드는 아래쪽 밉부터(`TextureCache::request`)
        atomic<RHITextureSRVIndex>     _failedSRV;           ///< 실패한 로드가 맡은 번호(누락 체커를 가리킨다) — 이 로드 작업이 사라질 때 놓는다
        atomic<IRHIDevice*>            _pFailedSRVDevice;    ///< `_failedSRV` 를 받은 디바이스 — 놓을 때 아직 붙은 디바이스인지 본다
        uint8                          _bHoldsReference : 1; ///< 항목의 참조 하나를 쥐었는가(완료에 성공했거나 캐시 적중)
    };

    /// 기본 몸체는 `AssetRef.h` — 특수화에는 선언만 있으면 되어 이 헤더가 공유 에셋 캐시 사슬을 끌어오지 않는다.
    template <typename T>
    struct AssetRefCache;

    /** @brief `AssetRef<Texture2D>` 는 텍스처 캐시로 간다. 소유권은 캐시가 갖고 받은 쪽이 `release` 한다(`TextureCache::acquire`). */
    template <>
    struct SW_API AssetRefCache<Texture2D>
    {
        static Texture2D*    acquire( string_view path );
        static TextureHandle request( string_view path );
    };
} // namespace sw
