/**
 * @file TextureCache.h
 * @brief 경로를 키로 Texture2D 소유권을 관리합니다(MaterialCache 와 같은 구조).
 * @details 게임이 보는 헤더라 `Texture2D`(GPU 텍스처 · SRV)를 앞선 선언으로만 안다 — 텍스처 몸체가 필요한 쪽(렌더러 · 에디터)이 `Texture2D.h` 를 include 한다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/IRenderTargetDeclarationSink.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Rendering/Graphics/Texture/TextureLoadOperation.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TextureCacheImpl;
    struct TextureStreamingDemand; // TextureStreamingPolicy.h — 요구를 알리는 쪽만 include 한다
    struct TextureStreamingSettings;
    class FrameCountLimit; // 값은 Engine/Base/Frame/FrameTimeBudget.h — 부르는 쪽이 include 한다(이 헤더의 포함 상한)

    class IRHIDevice;
    class Texture2D;
    class TextureLayerBakeQueue; // TextureLayerBakeRequest.h — 굽기를 맡기거나 그리는 쪽만 include 한다

    /** @brief 밉 올리기 대기 줄의 원소입니다 — 바이트를 쥘 칸이 없다(읽는 쪽이 꺼낼 때 범위로 읽는다). */
    struct TextureMipRequest
    {
        string _key;
        uint32 _firstMip{ 0 };
        uint32 _mipCount{ 0 };
        /// 읽기 차례 · IO 우선순위(`TextureCache::updateStreaming` 이 줄을 정렬할 때 그 프레임의 알림으로 적는다 — 알림이 없으면 `Lowest`). 셀 로드와 같은 값이다
        Priority _priority{ Priority::Lowest };
    };

    /**
     * @class TextureCache
     * @brief 리소스 상대 경로를 키로 Texture2D 를 소유합니다. 머티리얼은 포인터만 빌립니다.
     * @note 디바이스 수명은 이 캐시의 일이 아닙니다. `Texture2D` 가 `RHIRenderResource` 라서 스스로 통보받습니다.
     * @note 공용 표(`AssetLoadTable`) 밖에 둔다. 항목을 지울지는 참조 수와 올리는 중 · 밉 올리는 중 · CPU 고정 표시가 함께 정하고, 그 표시는 업로드 펌프 · 스트리밍이
     *       같은 맵 잠금 아래에서 바꾼다. 표에 얹으면 `request` · `find` 가 표의 잠금과 이 잠금을 둘 다 잡는다(찾기 경로의 잠금이 는다).
     * @note `MaterialCache` 와 구조가 같습니다. 갈라지는 부분은 그쪽 헤더에 적어 두었습니다. 두 벌이
     *       어긋나 있던 적이 있으므로, 다음에 한쪽을 고칠 때 다른 쪽도 같이 보십시오.
     * @note 렌더 텍스처: `rendertarget/` 로 시작하는 경로는 파일이 아니라 렌더 타깃입니다(`Texture2D::createRenderTarget`). 카메라가 그 경로로
     *       그리고(`CameraRenderOutput`), 머티리얼은 DDS 와 같은 경로(`request`)로 빌려 읽습니다. 크기는 처음 만들 때 정해집니다. 카메라가
     *       `declareRenderTarget` 으로 먼저 알리면 그 크기, 아니면 `kDefaultRenderTargetSize` 입니다.
     * @note 렌더 타깃 크기를 받는 인터페이스(`IRenderTargetDeclarationSink`)는 상속하지 않는다. 캐시가 가진 어댑터 멤버가 구현해 이 캐시로 넘기고,
     *       `getRenderTargetDeclarationSink` 가 그 멤버를 준다(언리얼 `IModularFeatures` 도 기능 구현을 따로 된 객체로 건다).
     */
    REFLECT( DevReflect )
    class SW_API TextureCache final : public AssetCacheBase
    {
    public:
        /**
         * @brief 한 프레임의 텍스처 밉 스트리밍 예산입니다(`TextureCache::updateStreaming`). 값은 `RenderSettings`(Config/Engine/EngineConfig.json `_render`)가 정본이다.
         * @details 정책 칸(유휴 프레임 · 바꾸기 최소 간격 · 올리기 여유)은 설정을 그대로 가리킨다. 칸을 옮겨 적었다가 다시 설정 꼴로 옮겨 적지 않는다.
         */
        struct StreamingBudget
        {
            uint64                          _poolBytes{ 0 };        ///< 위쪽 밉으로 올린 텍스처 바이트 합의 상한(`TextureStreamingPool`)
            uint64                          _maxBytesInFlight{ 0 }; ///< 범위로 읽는 중 · 제출을 기다리는 위쪽 밉 바이트 합의 상한(하나가 이보다 크면 혼자일 때만 읽는다)
            uint32                          _viewHeightPixels{ 0 }; ///< 주 뷰의 높이(픽셀). 화면 크기를 필요한 밉으로 바꾼다(0 이면 화면을 모르므로 올리고 내리는 판단을 하지 않는다, R6-6)
            const TextureStreamingSettings& _settings;              ///< 정책이 읽는 설정(`TextureStreamingPolicy::decide`)
        };

        /** @brief 텍스처 밉 스트리밍 줄의 한때 사본입니다(개발 명령 `world.streamqueue` · 감시 값 `Texture.StreamingQueueCount`). */
        struct StreamingQueueSnapshot
        {
            vector<TextureMipRequest> _listWaiting;         ///< 읽기를 기다리는 밉 요청(줄 차례 — 지난 정렬의 우선순위가 적혀 있다)
            uint32                    _readingCount{ 0 };   ///< 범위를 읽는 중이거나 제출을 기다리는 요청 수
            uint32                    _uploadingCount{ 0 }; ///< 업로드를 제출해 끝남을 기다리는 텍스처 수
        };

        REFLECT_BODY( DevReflect );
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
         *          수명 계약: 핸들이 준비된 텍스처의 참조 하나를 쥐고, 마지막 핸들이 사라질 때 놓는다. 0 이 되면 파일 텍스처는 `collectUnused` 가 유예 뒤에, 렌더 · CPU · 덜 올라온 텍스처는
         *          그 자리에서 GPU 자원까지 해제한다.
         *          SRV 번호 계약: 새로 읽는 항목은 시작할 때 번호를 예약해 로드 중 텍스처를 가리키게 하고(`IRHIDevice::reserveBindlessTexture`), 업로드가 끝나면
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
        /**
         * @brief 자리 텍스처(로드 중 텍스처 · 누락 체커)를 올려 둡니다. 엔진 서비스가 없으면 아무것도 하지 않는다.
         * @details 동기 요청으로 올리므로 디스크를 읽는다. 엔진은 장치를 묶은 게임 스레드에서 한 번 부른다(`SceneRHISubsystem`). 첫 비동기 요청이 렌더 스레드 패킷(VFX 텍스처)에서
         *          오면 그 안은 디스크 읽기가 금지다. 비동기 요청도 부르지만 이미 올라 있으면 바로 돌아간다. 디바이스 교체로 GPU 자원을 잃었으면 다시 올린다.
         */
        void ensurePlaceholderTextures();
        /**
         * @brief 붙은 장치가 지원하는 첫 형식 묶음의 파일 접미사입니다(`TextureFormatFamily`, `linkDevice` 가 정한다). BC(데스크톱)는 빈 글이고 임포트한 DDS 를 그대로 읽습니다. 어느 스레드에서든 부릅니다.
         */
        string getFormatVariantSuffix() const;
        /**
         * @brief 워커가 읽기를 마친 텍스처를 @p pDevice 에 올립니다(렌더 스레드, 프레임 기록 전 한 번, `FrameRenderer::updateTextureUploads`). 끝낸(bindless 에 등록해 공개한) 수를 반환합니다.
         * @details 업로드는 세 단계다 — 워커 읽기 → 이 함수가 `beginUpload`(텍스처 생성 · 제출, 기다리지 않는다) → 이후 프레임의 이 함수가 `finishUpload`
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
         * @details 텍스처 밉 스트리밍이다 — 첫 화면은 작은 밉으로 빨리 나오고 위쪽 밉은 한 프레임에 @p maxUpgrades 개씩 들어온다(먼저 읽힌 것부터).
         *          새 GPU 텍스처로 바꿔 끼우고 SRV 번호는 그대로 다시 묶는다(머티리얼은 다시 받지 않는다). 옛 텍스처는 게임 스레드가 해제한다(`releaseRetiredTextures`).
         *          그 사이 놓인 텍스처 · 다른 디바이스의 텍스처는 건너뛴다(다시 업로드할 때 밉 전부가 올라간다).
         *          풀 예산(`StreamingBudget::_poolBytes`)을 넘는 승급은 내지 않는다 — 그 텍스처부터 줄에 남아 아래쪽 밉 그대로다(예약은 `TextureStreamingPool`).
         *          줄은 밉 요청(`TextureMipRequest`)만 든다: 꺼낼 때 그 밉 구간을 IO 스레드가 범위로 읽고(`AssetIO::readBinaryAssetAsync`), 다 읽은 것을 다음 호출이
         *          제출한다. 읽는 중 · 제출 대기 바이트의 합은 `StreamingBudget::_maxBytesInFlight` 아래다. 읽는 사이 마지막 참조가 놓여도 올린다(유예 중에 다시 잡는다).
         *          내리기(R6-6): 알린 화면 크기를 필요한 밉으로 바꿔 항목에 적고, 풀 예산을 넘으면 `TextureStreamingPolicy` 가 고른 텍스처를 작은 밉 사슬로 다시 만들어 같은 SRV 번호에
         *          다시 묶는다(읽기 · 제출은 올리기와 같은 줄). 내린 텍스처가 다시 보이고 예산이 남으면 필요한 밉까지 다시 올린다.
         *          결정적 실행(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`)이면 앞 프레임에 낸 위쪽 밉 읽기와 제출한 업로드의 끝남을 이 자리에서 기다리고 업로드 바이트 예산을 풀어, 밉이 오는 때가
         *          IO · GPU 속도 대신 프레임 수로만 정해진다(DX11 은 첫 단계에서 늦게 와 같은 시나리오가 체인 위치에 따라 다른 사진을 냈다).
         */
        uint32 updateStreaming( IRHIDevice* pDevice, const StreamingBudget& budget, FrameCountLimit maxUpgrades );
        /**
         * @brief 이번 프레임 텍스처마다의 스트리밍 요구(화면 크기 · 스트리밍 우선순위)를 알립니다(게임 스레드). 열쇠는 `AssetIndex::toCacheKey` 를 이미 거친 것이고, 화면 크기가 0 이하인 줄은 알리지 않습니다.
         * @details 텍스처 밉 요청 우선순위다(언리얼 텍스처 스트리머의 wanted mip · 보이는 것부터). 같은 프레임에 여러 번 부르면 합친다(`TextureStreamingDemand::merge`).
         *          `updateStreaming` 이 위쪽 밉을 기다리는 줄을 우선순위가 급한 것 → 화면 크기의 내림차순(알리지 않은 것은 `Lowest` · 0, 같으면 먼저 읽힌 순)으로 정렬해 쓰고 알림을 비운다 — 한 프레임 안의 값이다.
         *          우선순위는 그대로 밉 구간 읽기의 IO 우선순위다(셀 내용 읽기와 같은 큐 · 같은 규칙).
         */
        void recordStreamingDemand( const unordered_map<string, TextureStreamingDemand>& mapDemand );
        /** @brief 밉 스트리밍 줄의 사본입니다(게임 스레드 · 개발 도구 — 잠금 하나 동안 복사한다). */
        [[nodiscard]] StreamingQueueSnapshot captureStreamingQueue() const;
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
         * @details 안정 번호라 도착이 머티리얼 · 프리미티브를 더럽히지 않는다. 도착 전 그림을 캐시하는 쪽(그림자 캐시)이 이 수로 다시 그린다.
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
        /**
         * @brief CPU 픽셀(RGBA8 밉 하나, 행 사이에 빈틈 없음)을 원본으로 하는 텍스처를 @p relativePath(`cpu/...`)에 만듭니다(게임 스레드). GPU 자원은 첫 요청이 업로드합니다.
         * @details 언리얼 랜드스케이프 가중치 맵이나 유니티 `TerrainData` 알파맵처럼 한 소유자만 쓰는 텍스처입니다(지형마다의 스플랫). 원본은 캐시가 보관하고
         *          `requestRegionUpdate` 가 고치므로 디바이스를 다시 만들어도 칠한 내용이 남습니다. 항목은 `releaseCPUTexture` 까지 남습니다(참조가 0 이면 GPU 자원만 해제합니다).
         * @return 경로가 `cpu/` 가 아니거나, 이미 있거나, 크기가 틀리면 false 입니다.
         */
        [[nodiscard]] bool createCPUTexture( string_view relativePath, uint32 width, uint32 height, vector<uint8> rgbaBytes );
        /** @brief 이 캐시에서 겹치지 않는 CPU 텍스처 경로(`cpu/<stem><번호>`)를 새로 냅니다. 놓인 경로를 다시 쓰지 않도록 번호는 늘기만 한다 — 번호 공간의 주인은 경로 공간의 주인(이 캐시)이다. */
        [[nodiscard]] string makeUniqueCPUTexturePath( string_view stem );
        /** @brief `createCPUTexture` 로 만든 항목을 놓습니다(게임 스레드). 빌린 머티리얼이 남아 있으면 그쪽의 마지막 핸들이 지웁니다. */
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
         *          `Texture2D` 객체는 그대로 두고 GPU 자원만 바꿉니다(빌린 포인터가 그대로 유효합니다). SRV 번호는 지켜 새 타깃으로 다시 묶으므로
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
         * @warning 빌린 포인터입니다. 누군가 핸들(`request`)로 참조를 잡고 있는 동안만 유효하고, 마지막 핸들이 사라지거나 `clear` 한 뒤에는 해제된 객체입니다.
         *          저장하지 말고 그 자리에서 쓰십시오. 오래 보관해야 하면 핸들을 쥡니다.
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
        /** @brief UV 공간 층 굽기 줄입니다(맡기기 · 그리기 · 그렸는지 묻기). 렌더 타깃의 내용을 바꾸는 주인이 경로 공간의 주인이라 이 캐시가 쥔다. */
        TextureLayerBakeQueue& getLayerBakes();
        /** @brief 놓인 지 오래된(`AssetCacheBase::collectUnused`) 텍스처를 GPU 자원까지 해제합니다. 게임 스레드가 부릅니다. */
        size_t collectUnused( uint32 graceFrames ) override;
        void   dropRetention() override;
        /** @brief `Critical` 이면 스트리밍 풀 상한을 `TextureStreamingSettings::_memoryPressurePoolMegabytes` 로 낮춥니다. 넘는 텍스처는 프레임이 도는 동안 정책이 내립니다. */
        // shortcut: 배경에서 온 통지는 프레임이 없어 돌아온 뒤에 밉이 내려간다, 배경 종료가 텍스처 메모리 때문으로 남으면 여기서 바로 내린다.
        void trimMemory( MemoryPressureLevel level ) override;
        /** @brief 메모리 부족으로 낮춘 풀 상한을 풉니다(다음 게임 인스턴스는 설정값으로 시작한다). 되돌리는 에셋 값은 없다. */
        size_t resetGameInstanceValues() override;
        /** @brief 그 경로를 지금 캐시가 보관하고 있는지 반환합니다(`MaterialCache::isCached` 와 같은 뜻). */
        bool isCached( string_view relativePath ) const override;
        /** @brief 지금 보관 중인 항목 수입니다. */
        size_t getCachedCount() const override;
        /** @brief 쥔 에셋마다 한 줄입니다(`AssetCacheBase::collectMemoryEntries`). */
        void collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const override;
        /** @brief 캐시를 비웁니다(GPU 자원은 이미 해제되어 있어야 합니다). 종료 때만 부르며, 그 뒤 핸들 · `find` 로 받은 포인터는 모두 무효입니다. */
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
         * @details 바꾸는 중인 항목은 바이트만 세고 결정에서 뺀다.
         */
        void collectStreamingDecisions( const unordered_map<string, TextureStreamingDemand>& mapFrameDemand, const StreamingBudget& budget );
        /** @brief `completePendingLoads` · `flushPendingLoads` 의 본체입니다 — 제출한 로드의 끝남 확인(@p asyncWait 가 `Block` 이면 끝날 때까지) 뒤 @p maxCount 개까지 새로 제출합니다. */
        uint32 processPendingLoads( IRHIDevice* pDevice, uint32 maxCount, AsyncWait asyncWait );
        /** @brief 붙은 디바이스입니다(`linkDevice`). 없으면 nullptr 입니다. */
        FUNCTION( TestCallable )
        IRHIDevice* getBoundDevice() const;
        /** @brief 캐시가 쥔 자리 텍스처 참조를 놓고 자리를 비웁니다(붙은 디바이스에서). 다음 `ensurePlaceholderTextures` 가 다시 올린다. 그 디바이스를 떼기 전에 부른다. */
        FUNCTION( TestCallable )
        void releasePlaceholderTextures();

    private:
        shared_ptr<TextureCacheImpl> _impl; ///< 로드 작업이 약한 참조로 가리킨다 — 캐시가 먼저 사라지면 로드 작업은 놓을 것이 없다
        /// @brief 엔진 범위에 `IRenderTargetDeclarationSink` 로 거는 객체입니다(`getRenderTargetDeclarationSink`).
        RenderTargetDeclarationSink _renderTargetDeclarationSink;
        atomic<uint32>              _cpuTextureSerial; ///< `makeUniqueCPUTexturePath` 의 다음 번호
        /// @brief 키(`AssetIndex::toCacheKey`) → 알린 크기 · 색 공간. 잠금은 `TextureCacheImpl::_mutex` 이다(항목 표와 같은 잠금 구간에서 읽고 쓴다).
        PROPERTY( NoSave )
        unordered_map<string, RenderTargetDeclaration> _mapRenderTargetDeclaration;
    };

    /// 기본 몸체는 `AssetRef.h` — 특수화에는 선언만 있으면 되어 이 헤더가 공유 에셋 캐시 사슬을 끌어오지 않는다.
    template <typename T>
    struct AssetRefCache;

    /** @brief `AssetRef<Texture2D>` 는 텍스처 캐시로 간다. `load` 는 읽기가 끝난(`Ready` 나 `Failed`) 핸들이라 디바이스를 쓰는 스레드에서만 부른다. */
    template <>
    struct SW_API AssetRefCache<Texture2D>
    {
        static TextureHandle load( string_view path );
        static TextureHandle request( string_view path );
    };
} // namespace sw
