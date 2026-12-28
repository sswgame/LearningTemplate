/**
 * @file Texture2D.h
 * @brief DDS 파일을 GPU 텍스처로 업로드하고 bindless SRV 인덱스를 보관하는 텍스처 에셋입니다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/vector.h"

#include "Engine/Base/IRenderTargetDeclarationSink.h"
#include "Engine/Base/RHIDescriptorIndex.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIRenderResource.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferTicket.h"
#include "Engine/Rendering/Graphics/Texture/Texture2DAssetType.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct DDSImageData;
    struct RHITextureDesc;
    struct RHITextureRegionUploadDesc;
    struct RHITextureUploadDesc;
    struct TextureMipLayout;

    /** @brief 텍스처 품질이 읽을 때 버리는 위쪽 밉입니다(`Texture2D::computeMipDrop`). */
    struct Texture2DMipDrop
    {
        uint32 _mipCount{ 0 };     ///< 버리는 밉 수
        uint64 _skippedBytes{ 0 }; ///< 페이로드 앞에서 건너뛸 바이트(버린 밉들의 크기 합)
    };

    /**
     * @enum TextureResidency
     * @brief DDS 를 GPU 에 업로드할 때 밉 사슬을 어디까지 올리는지입니다(텍스처 밉 스트리밍, 계획 PreloadAndLOD P6).
     */
    ENUM()
    enum class TextureResidency : uint8
    {
        Full = 0,      ///< 품질 설정(`-gv_textureMipDrop`)이 남긴 밉 사슬 전부
        StreamingBase, ///< 아래쪽 밉만(밉 0 의 짧은 변이 `Texture2D::kMinMipDropExtent` 근처) — 위쪽 밉은 `beginUploadMips` 가 뒤에 올린다
    };

    /** @brief `Texture2D` 의 업로드 1단계(`beginUploadFromImage` · `beginUploadTail` · `beginRenderTarget` · `beginUploadFromCPUBytes` · `beginUploadMips`)의 결과입니다. */
    ENUM()
    enum class Texture2DUploadStep : uint8
    {
        Submitted = 0,   ///< 텍스처를 만들고 업로드를 냈다. `finishUpload` 가 끝남을 확인하고 bindless 에 등록한다
        Busy,            ///< 스테이징이 차서 못 냈다(만든 텍스처는 지웠다). 다음 프레임에 다시 부른다
        Failed,          ///< 되풀이해도 안 된다(오류를 남겼고 만든 것은 지웠다)
        AlreadyResident, ///< 이미 산 SRV 번호로 올라가 있어 아무것도 바꾸지 않았다. 내용을 바꾸려면 `detachRHIKeepingSRV` 로 뗀 뒤 다시 부른다(R-6)
    };

    class IRHIDevice;
    class IRHIPassCommandList;

    /**
     * @class Texture2D
     * @brief 에셋 경로의 DDS 를 읽어 createTexture + uploadTexture2DAndWait + registerBindlessTexture 까지 한 번에 하는 에셋입니다.
     * @details 셰이더는 SRV 인덱스만 받습니다(MaterialCB 의 uint 슬롯). 머티리얼이 Texture2D 프로퍼티의 assetPath 로
     *          이 에셋을 얻어 인덱스를 패킹합니다. 소유권은 TextureCache 가 갖습니다.
     */
    class SW_API Texture2D final : public RHIRenderResource
    {
    public:
        /** @brief 텍스처 에셋 종류입니다 — 정의는 RHI 없이 읽히는 `Texture2DAssetType.h` 한 곳이다(등록은 `Texture2D.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr const AssetTypeDesc& kAssetType = Texture2DAssetType::kAssetType;

        /** @brief 빈 텍스처로 만듭니다. */
        Texture2D();
        /** @brief GPU 자원이 남아 있으면 경고만 남깁니다. 해제는 releaseRHI 로 명시합니다. */
        ~Texture2D() override;
        Texture2D( const Texture2D& )            = delete;
        Texture2D& operator=( const Texture2D& ) = delete;

        /** @brief 리소스 상대 경로(전역 id, 예: engine/textures/surfaces/grass/grass.dds)의 DDS 를 GPU 에 업로드합니다(`readImage` 다음 `loadFromImage`). */
        [[nodiscard]] bool loadFromAsset( IRHIDevice* pDevice, const AssetID& assetID, int32 qualityMipDrop );
        /**
         * @brief 리소스의 DDS 를 읽고 이 엔진이 올릴 수 있는 형식인지 확인합니다. 디바이스를 쓰지 않으므로 어느 스레드에서든 부릅니다(비동기 로드의 워커 단계).
         * @return 읽지 못했거나 포맷 · 차원이 맞지 않으면 오류를 남기고 false 를 반환합니다.
         */
        [[nodiscard]] static bool readImage( const AssetID& assetID, DDSImageData& outImage );
        /** @brief `readImage` 가 실제로 읽는 경로입니다 — 붙은 장치가 고른 형식 변형이 쿠킹돼 있으면 그 경로, 아니면 @p assetID 그대로다(밉 범위 읽기가 같은 파일을 읽게). */
        [[nodiscard]] static string findReadPath( const AssetID& assetID );
        /**
         * @brief 읽은 이미지의 밉마다 파일 구간입니다(`DDSImageData::_dataOffset` 부터 큰 밉 순. DDS 는 큰 밉부터 이어진다). 픽셀은 쥐지 않는다(MR-2, 올리기 줄이 범위로 다시 읽는다).
         * @details 머리를 다시 풀지 않고 업로드와 같은 밉 배치(`RHITextureMipSpan::computeLayout`)로 센다 — 업로드가 읽는 구간과 어긋날 수 없다.
         */
        [[nodiscard]] static TextureMipLayout makeMipLayout( const DDSImageData& image );
        /** @brief 위쪽 밉 올리기가 읽기 시작할 밉입니다 — 텍스처 품질 @p qualityMipDrop(`gv_textureMipDrop` 의 `TextureCache` 사본)이 버리는 밉 수다(`beginUploadFromImage` 의 품질 버리기와 같은 식). */
        [[nodiscard]] static uint32 computeStreamInFirstMip( const TextureMipLayout& layout, int32 qualityMipDrop );
        /** @brief 스트리밍 기반(`StreamingBase`)이 처음 올리는 가장 큰 밉입니다 — 버릴 수 있는 만큼 버린 밉(`beginUploadFromImage` 의 같은 식). 첫 로드는 이 밉부터 끝까지(꼬리)만 읽는다(MR-3). */
        [[nodiscard]] static uint32 computeResidentFirstMip( const TextureMipLayout& layout );
        /**
         * @brief 첫 로드를 꼬리 밉(@p firstMip 부터 끝까지)만으로 올리는 1단계입니다(MR-3 — 비동기 스트리밍 로드는 머리와 꼬리 구간만 읽는다). `beginUploadFromImage` 의 꼬리 판이다.
         * @details @p tailBytes 는 그 구간의 파일 바이트(`TextureMipLayout::getRange`)다. 끝나면 그대로 돌려준다(`Busy` 면 같은 바이트로 다시 낸다). 위쪽 밉 수는 `firstMip - 품질이 버리는 밉` 이다.
         */
        [[nodiscard]] Texture2DUploadStep beginUploadTail( IRHIDevice* pDevice, string_view relativePath, const TextureMipLayout& layout, uint32 firstMip, vector<uint8>& tailBytes,
                                                           int32 qualityMipDrop, AsyncWait asyncWait );
        /**
         * @brief `readImage` 가 읽은 이미지를 GPU 에 업로드합니다. 디바이스를 쓰는 스레드에서만 부릅니다(DX11 즉시 컨텍스트 · GL 컨텍스트는 스레드에 묶인다).
         * @param residency `StreamingBase` 면 아래쪽 밉만 업로드합니다 — 위쪽 밉은 `beginUploadMips` 가 범위로 읽은 바이트로 뒤에 업로드합니다(`isFullyResident`).
         */
        [[nodiscard]] bool loadFromImage( IRHIDevice* pDevice, string_view relativePath, const DDSImageData& image, TextureResidency residency, int32 qualityMipDrop );
        /**
         * @brief 새 업로드의 1단계입니다 — GPU 텍스처를 만들고 밉 사슬 업로드를 제출합니다. `Poll` 이면 기다리지 않습니다. 디바이스를 쓰는 스레드에서만 부릅니다.
         * @details 세 단계(워커 읽기 → `beginUploadFromImage` → 이후 프레임의 `finishUpload`)의 가운데다(RHIAsyncUploads U8). 제출한 텍스처는 `finishUpload` 가 `Ready` 를 돌려주기 전에는
         *          bindless 에 등록하지 않는다(전송 계약 1 · 8) — 그 사이 `isRHIValid` 는 거짓이다.
         * @param qualityMipDrop 텍스처 품질이 버리는 위쪽 밉 수(`TextureCache` 가 기동 때 뜬 `gv_textureMipDrop` 사본, 다시 시작해야 바뀐다).
         * @param asyncWait `Block` 이면 `Busy` 를 기다려 넘긴다(블로킹 헬퍼, 동기 `acquire` 의 `wait()`). `Poll` 이면 `Busy` 를 그대로 돌려준다.
         */
        [[nodiscard]] Texture2DUploadStep beginUploadFromImage( IRHIDevice* pDevice, string_view relativePath, const DDSImageData& sourceImage, TextureResidency residency, int32 qualityMipDrop,
                                                                AsyncWait asyncWait );
        /**
         * @brief 제출한 업로드(`beginUploadFromImage` · `beginUploadFromCPUBytes`)가 끝났는지 보고, 끝났으면 bindless 에 등록합니다.
         * @param asyncWait `Block` 이면 끝날 때까지 기다립니다(10 초 상한 — 넘으면 오류와 `Failed`). `Poll` 이면 `Pending` 을 그대로 돌려줍니다.
         * @details 제출한 업로드가 없거나(장치 교체로 `clearRHI` · `releaseRHI` 가 지움) 다른 디바이스면 `Failed` 입니다. 실패하면 만든 GPU 텍스처를 지운다.
         */
        [[nodiscard]] AsyncLoadState finishUpload( IRHIDevice* pDevice, AsyncWait asyncWait );
        /** @brief 제출했고 아직 `finishUpload` 가 끝내지 않은 업로드가 있으면 true 입니다. */
        bool hasUploadInFlight() const { return _uploadTicket.isValid(); }
        /**
         * @brief 밉 @p firstMip 부터 끝까지를 새 GPU 텍스처로 올리는 1단계입니다 — 새 텍스처를 만들고 업로드를 제출합니다(렌더 스레드, 기록 전).
         *        @p firstMip 이 지금 가장 큰 밉보다 작으면 올리기(위쪽 밉 스트리밍), 크면 내리기다(R6-6 — 같은 번호를 작은 텍스처로 다시 묶는다, 언리얼 `FTexture2DStreamOut`).
         * @details 첫 업로드와 같은 세 단계다(RHIAsyncUploads U8): 이 함수 → 이후 프레임의 `finishStreamIn`. 그 사이 이 텍스처는 아래쪽 밉 그대로 그려진다. 실패하면 아래쪽 밉 그대로
         *          남는다(오류를 남긴다). 이미 올리는 중이거나 올릴 것이 없으면 `Failed` 다(오류 없음).
         *          @p mipBytes 는 그 밉들의 파일 구간(`TextureMipLayout::getRange`)을 범위로 읽은 바이트다(MR-2 — 줄은 바이트를 쥐지 않는다). 함수가 끝나면 그대로 돌려준다
         *          (`Busy` 면 부르는 쪽이 같은 바이트로 다음 프레임에 다시 낸다 — 스테이징이 복사했으므로 `Submitted` 뒤에는 버려도 된다).
         * @param asyncWait `Block` 이면 `Busy` 를 기다려 넘긴다. `Poll` 이면 `Busy` 를 그대로 돌려줍니다(만든 텍스처는 지웠다).
         */
        [[nodiscard]] Texture2DUploadStep beginUploadMips( IRHIDevice* pDevice, const TextureMipLayout& layout, uint32 firstMip, vector<uint8>& mipBytes, int32 qualityMipDrop, AsyncWait asyncWait );
        /**
         * @brief `beginUploadMips` 가 낸 업로드가 끝났는지 보고, 끝났으면 새 텍스처를 bindless 에 등록해 바꿔 끼웁니다(렌더 스레드).
         * @details 옛 자원은 @p outRetired 로 내놓는다: 게임 스레드가 이미 만든 패킷이 옛 SRV 번호를 값으로 가지고 있으므로 그 패킷이 끝난 뒤에 해제한다(`TextureCache::releaseRetiredTextures`).
         *          SRV 번호는 그대로 새 텍스처로 다시 묶는다(R-6) — 머티리얼은 다시 받지 않는다.
         * @return `Ready` 면 바꿔 끼웠다. `Failed` 면 아래쪽 밉 그대로이고 새 텍스처는 지웠다(장치 교체로 낸 업로드가 사라진 경우 포함).
         */
        [[nodiscard]] AsyncLoadState finishStreamIn( IRHIDevice* pDevice, AsyncWait asyncWait, RHIBindlessTexture& outRetired );
        /**
         * @brief 옛 텍스처만 @p outRetired 로 떼고 SRV 번호는 지킵니다. 다음 업로드의 `finishUpload` 가 그 번호를 새 텍스처로 다시 묶는다(`rebindBindlessTexture`).
         * @details 렌더 타깃 크기 변경 · 핫 리로드가 쓴다 — 번호가 그대로라 그 번호를 쥔 머티리얼을 다시 묶지 않는다(감사 R-6). 번호는 그동안 옛 텍스처를 가리키고, 옛 텍스처는 해제 줄이 펜스 뒤에 지운다.
         */
        void detachRHIKeepingSRV( IRHIDevice* pDevice, RHIBindlessTexture& outRetired );
        /** @brief `releaseRHI` 와 같지만 지키던 번호는 남깁니다(올리다 실패 — 부르는 쪽이 그 번호를 누락 체커로 다시 묶는다). 산 번호는 놓는다. */
        void releaseRHIKeepingSRV( IRHIDevice* pDevice );
        /** @brief 품질 설정이 남긴 밉 사슬이 모두 GPU 에 있으면 true 입니다(스트리밍이 아직 위쪽 밉을 올리지 않았으면 false). */
        bool isFullyResident() const { return _streamedMipCount == 0; }
        /** @brief 아직 GPU 에 없는 위쪽 밉 수입니다(품질 설정이 버린 밉은 세지 않는다). */
        uint32 getPendingMipCount() const { return _streamedMipCount; }
        /** @brief GPU 에 있는 밉 수입니다(가장 큰 밉부터 끝 밉까지). 파일의 밉 수에서 빼면 지금 가장 큰 밉의 번호다(`TextureCache` 의 올리기 · 내리기). */
        uint32 getMipCount() const { return _mipCount; }
        /** @brief 지금 GPU 에 있는 가장 큰 밉의 번호입니다(파일의 밉 수 - `getMipCount`). 올라간 밉 수가 @p layout 의 밉 수 이하일 때만 부른다. */
        uint32 getFirstResidentMip( const TextureMipLayout& layout ) const;
        /**
         * @brief 그리고 읽는 렌더 타깃으로 만듭니다(렌더 텍스처: CCTV 모니터, 백미러). 경로는 이름입니다(`rendertarget/<이름>`, 파일이 아닙니다).
         * @details 렌더러가 카메라의 이미지를 여기에 그리고, 머티리얼은 DDS 텍스처와 같은 SRV 로 읽습니다. 디바이스가 바뀌면 같은 크기로 다시 만듭니다(내용은 비어 있습니다).
         */
        [[nodiscard]] bool createRenderTarget( IRHIDevice* pDevice, string_view name, uint32 width, uint32 height, RHIFormat format, RenderTargetColorSpace colorSpace );
        /**
         * @brief `createRenderTarget` 의 1단계입니다 — 렌더 타깃을 만들고 0 채우기를 제출합니다(`beginUploadFromImage` 와 같은 규칙). SRV 는 `finishUpload` 가 완료를 본 뒤에 등록한다.
         * @details 0 채우기는 그려지기 전에 샘플링될 수 있는 타깃을 셰이더 읽기 상태로 둔다(Vulkan 은 UNDEFINED 레이아웃 샘플링이 검증 Error 다). 그 전송은 진행 중인 프레임 뒤에 실행되므로(전송 계약 3)
         *          기다리면 앞 프레임의 GPU 일을 기다리는 셈이다 — 비동기 로드(`TextureLoadOperation`)는 기다리지 않고 이후 프레임의 펌프가 끝낸다.
         */
        [[nodiscard]] Texture2DUploadStep beginRenderTarget( IRHIDevice* pDevice, string_view name, uint32 width, uint32 height, RHIFormat format, RenderTargetColorSpace colorSpace,
                                                             AsyncWait asyncWait );
        /**
         * @brief CPU 픽셀(RGBA8, 밉 하나)을 원본으로 둡니다(CPU 텍스처: 지형마다의 스플랫). GPU 자원은 만들지 않습니다(`loadFromCPUBytes`).
         * @details 원본은 이 객체가 보관해 디바이스가 바뀌어도 칠한 내용이 남습니다. 공개 전(게임 스레드, `TextureCache::createCPUTexture`)에만 부릅니다.
         */
        void setCPUBytes( string_view name, uint32 width, uint32 height, vector<uint8> rgbaBytes );
        /** @brief CPU 픽셀 원본을 GPU 에 업로드합니다(렌더 스레드). 이미 업로드되어 있으면 true 입니다. */
        [[nodiscard]] bool loadFromCPUBytes( IRHIDevice* pDevice );
        /** @brief CPU 픽셀 원본 업로드의 1단계입니다(`beginUploadFromImage` 와 같은 규칙). 호출 전에 `isRHIValid` 로 이미 올라간 텍스처를 거릅니다. 원본이 없으면 `Failed` 입니다. */
        [[nodiscard]] Texture2DUploadStep beginUploadFromCPUBytes( IRHIDevice* pDevice, AsyncWait asyncWait );
        /**
         * @brief CPU 픽셀 원본의 사각형을 @p desc(RGBA8 행)로 바꾸고, GPU 에 올라가 있으면 그 구간의 업로드를 냅니다(렌더 스레드). GPU 완료를 기다리지 않습니다.
         * @return 원본만 고쳤거나 업로드가 받아들여졌으면 `Accepted` 입니다. `Busy` 면 원본은 고쳤고 GPU 구간은 못 냈으므로 호출자가 다음 프레임에 같은 호출을 다시 합니다.
         *         원본이 없거나 범위나 크기가 틀리거나 RHI 가 거절하면 `Rejected` 입니다.
         */
        [[nodiscard]] RHISubmitResult writeCPUBytes( IRHIDevice* pDevice, const RHITextureRegionUploadDesc& desc );
        /**
         * @brief GPU 자원을 새로 만들 때마다 오르는 번호입니다(처음 올리기 · 장치 교체 · 크기 바꾸기 — 위쪽 밉 올리기는 아니다). 어느 스레드든 읽습니다.
         * @details 렌더 타깃에 한 번 구운 쪽이 "내용이 사라졌는가" 를 이 값으로 안다. 핸들 값은 쓰지 않는다 — 새 장치의 핸들 표는 처음부터 다시 세어 같은 값이 나올 수 있다.
         */
        [[nodiscard]] uint32 getResidencySerial() const { return _residencySerial.load( std::memory_order_acquire ); }
        /** @brief CPU 픽셀 원본을 가진 텍스처이면 true 입니다. */
        bool                 hasCPUBytes() const { return _cpuBytes.empty() == false; }
        const vector<uint8>& getCPUBytes() const { return _cpuBytes; }
        /** @brief (RHIRenderResource) 살아 있는 디바이스에 텍스처를 돌려줍니다. */
        void releaseRHI( IRHIDevice* pDevice ) override;
        /** @brief (RHIRenderResource) 디바이스가 이미 없을 때 부릅니다. 핸들만 잊습니다. */
        void clearRHI( IRHIDevice* pDevice ) override;
        /**
         * @brief (RHIRenderResource) 새 디바이스에 같은 경로의 DDS 를 다시 업로드합니다(렌더 타깃이면 같은 크기로 다시 만듭니다).
         * @details CPU 텍스처는 여기서 업로드하지 않습니다. 빌린 머티리얼이 디바이스 교체 때 놓았다가 다시 빌리면 `TextureCache::acquire` 가 업로드합니다.
         *          참조가 0 인 CPU 텍스처는 GPU 자원이 없다는 캐시의 불변식을 지키기 위해서입니다.
         * @return 새 장치가 텍스처를 거절했을 때만 false 입니다. 파일이 사라져 읽지 못한 것(`prepareRHI` 가 오류를 남긴다)은 올리지 않은 채 true 입니다.
         */
        [[nodiscard]] bool initRHI( IRHIDevice* pDevice ) override;
        /** @brief 아무도 쓰지 않아 GPU 자원을 내립니다(캐시의 참조가 0 — CPU 텍스처는 원본이 남는다). 장치 통보(`releaseRHI`)와 달리 새 장치에서 되살리지 않습니다. */
        void releaseUnused( IRHIDevice* pDevice );
        /** @brief 디바이스가 바뀔 때 파일을 다시 읽어야 하는 텍스처(DDS)면 워커에서 미리 읽어 둡니다(`RHIRenderResource::prepareRHI`). */
        void prepareRHI() override;

        bool isRHIValid() const { return getHandle() != nullptr && getSRV() != kInvalidDescriptorIndex; }
        /** @brief GPU 텍스처 핸들입니다. 스트리밍이 렌더 스레드에서 바꿔 끼우므로 원자값으로 읽는다(`finishStreamIn`). */
        RHITextureHandle getHandle() const { return _handle.load( std::memory_order_acquire ); }
        /** @brief bindless SRV 번호입니다. 게임 스레드(머티리얼)가 읽는 동안 렌더 스레드가 바꿔 끼울 수 있어 원자값으로 읽는다. */
        RHITextureSRVIndex getSRV() const { return _srv.load( std::memory_order_acquire ); }
        /**
         * @brief 수명 내내 같은 SRV 번호입니다 — 올라왔으면 그 번호, 올리는 중이면 지키는 번호(로드 중 텍스처 · 옛 텍스처 · 누락 체커를 가리킨다)입니다(R-6).
         * @details 머티리얼은 이 번호를 한 번 받아 쥔다 — 첫 업로드 · 밉 올리기 · 크기 변경 · 핫 리로드가 같은 번호를 다시 묶으므로 다시 받지 않는다.
         */
        RHITextureSRVIndex getStableSRV() const
        {
            const RHITextureSRVIndex srv = getSRV();
            if ( srv != kInvalidDescriptorIndex )
                return srv;
            const RHITextureSRVIndex kept = _keptSRV.load( std::memory_order_acquire );
            return kept != kInvalidDescriptorIndex ? kept : getSRV(); // 둘을 읽는 사이 업로드가 끝났으면(산 번호를 먼저 적고 지키던 번호를 지운다) 산 번호가 있다
        }
        /** @brief @p pDevice 에서 로드를 시작할 때 예약한 번호 @p index 를 맡습니다(`IRHIDevice::reserveBindlessTexture` — 로드 중 텍스처를 가리킨다). 업로드가 끝나면 이 번호로 다시 묶는다. */
        void attachReservedSRV( RHITextureSRVIndex index, IRHIDevice* pDevice )
        {
            _pKeptSRVDevice.store( pDevice, std::memory_order_release );
            _keptSRV.store( index, std::memory_order_release );
        }
        /** @brief 지키던 번호를 넘겨줍니다(실패한 로드의 번호를 로드 작업이 맡는다). */
        RHITextureSRVIndex takeKeptSRV() { return _keptSRV.exchange( kInvalidDescriptorIndex, std::memory_order_acq_rel ); }
        /** @brief 지키는 번호입니다(없으면 kInvalidDescriptorIndex). */
        RHITextureSRVIndex getKeptSRV() const { return _keptSRV.load( std::memory_order_acquire ); }
        uint32             getWidth() const { return _width; }
        uint32             getHeight() const { return _height; }
        RHIFormat          getFormat() const { return _format; }
        const string&      getPath() const { return _path; }
        /** @brief 렌더 타깃(`createRenderTarget`)으로 만든 텍스처이면 true 입니다. */
        bool isRenderTarget() const { return _bRenderTarget == SW_TRUE; }
        /** @brief 렌더 타깃이 담는 색 공간입니다(파일 · CPU 텍스처는 `Undeclared`). 게임 스레드의 알림(`IRenderTargetDeclarationSink::declareRenderTarget`)이 바꾸고 렌더 스레드가 읽어 원자값이다. */
        RenderTargetColorSpace getRenderTargetColorSpace() const { return _renderTargetColorSpace.load( std::memory_order_acquire ); }
        void                   setRenderTargetColorSpace( RenderTargetColorSpace colorSpace ) { _renderTargetColorSpace.store( colorSpace, std::memory_order_release ); }
        /**
         * @brief 샘플한 값이 선형이면 true 입니다. 감마 공간 UI(Canvas · ImGui)가 칸마다 이것 하나로 다시 부호화할지 정한다(`CommonMath::toGammaSpaceTexel`).
         * @details sRGB 형식은 샘플러가 선형으로 풀고, 선형 렌더 타깃은 담은 값이 선형이다. 색 공간을 알리지 않은 렌더 타깃이면 오류를 남기고 false(담긴 값 그대로)다.
         */
        [[nodiscard]] bool isSampledLinear() const;
        /** @brief `isSampledLinear` 의 판정입니다. 텍스처 객체 없이 핸들만 받는 쪽(ImGui)이 부른다 — 렌더 타깃이 아니면 @p renderTargetSpace 는 `Undeclared` 다. */
        [[nodiscard]] static bool isSampledLinear( RHIFormat format, RenderTargetColorSpace renderTargetSpace );
        /**
         * @brief 머티리얼 텍스처 칸 @p ordinal 로 읽는 셰이더에 넘길 번호입니다. 머티리얼 · 데칼 · 렌즈 플레어처럼 기록 전에 값을 정하는 자리의 유일한 입구다.
         * @details 네이티브 bindless 면 @p srv, 에뮬(DX11 · GL)이면 @p ordinal 이고, @p pTexture 가 표시 신호 렌더 타깃이면 표지(`shaderslot::kMaterialTextureDisplaySignalBit`)를 얹는다.
         *          색 공간을 알린 렌더 타깃이면서 `isSampledLinear` 가 false 일 때만 얹는다. 셰이더가 그 칸을 샘플한 뒤 sRGB 를 푼다(`MaterialTexture::decodeDisplaySignal`).
         *          알리기 전(`Undeclared`)이면 얹지 않는다. 담은 쪽이 `isAwaitingColorSpace` 로 알림을 기다렸다가 다시 담는다. @p srv 가 없으면 kInvalidDescriptorIndex 그대로다.
         * @param pTexture @p srv 가 가리키는 텍스처. 누락 체커 · 실패한 로드처럼 모르면 nullptr(표지 없음)
         */
        [[nodiscard]] static uint32 getMaterialTextureIndex( const IRHIDevice& device, RHITextureSRVIndex srv, uint32 ordinal, const Texture2D* pTexture );
        /** @brief 기록 중에 머티리얼 칸 @p ordinal 에 @p srv 를 걸고(에뮬) `getMaterialTextureIndex` 와 같은 번호를 돌려줍니다(입자 · 층 굽기). PSO 를 건 뒤 부릅니다. */
        [[nodiscard]] static uint32 bindMaterialTexture( IRHIPassCommandList& cmd, RHITextureSRVIndex srv, uint32 ordinal, const Texture2D* pTexture );
        /**
         * @brief 렌더 타깃 경로 @p path 에서 빌린 @p pTexture 가 아직 색 공간 알림을 받지 못했으면 true 입니다. 그동안 표지를 정할 수 없다.
         * @details 머티리얼이 위젯 · 카메라보다 먼저 렌더 타깃을 빌리면 생긴다. 담은 쪽(머티리얼 · 인스턴스)은 이것이 false 가 될 때까지 완료 감시(`MaterialPendingLoadTracker`)에 남아 다시 담는다.
         */
        [[nodiscard]] static bool isAwaitingColorSpace( const string& path, const Texture2D* pTexture );
        /** @brief 색 공간을 알린 렌더 타깃이고 샘플한 값이 표시 신호(sRGB 부호)라 셰이더가 풀어야 하면 true 입니다. 번호에 얹는 것은 `getMaterialTextureIndex` 가 한다. */
        [[nodiscard]] bool isDisplaySignal() const;

        /** @brief DDS 가 알려 주는 DXGI 포맷 번호를 RHIFormat 으로 바꿉니다. 대응이 없으면 Unknown 입니다. */
        static RHIFormat toRHIFormatFromDXGI( uint32 dxgiFormat );
        /**
         * @brief 세 채널 실수(`R32G32B32_FLOAT`) 이미지를 네 채널(`R32G32B32A32_FLOAT`, 알파 1)로 폅니다. 밉 · 층의 바이트가 이어져 있어 텍셀마다 한 번이면 된다.
         * @details 세 채널 실수 텍스처는 D3D · 데스크톱 Vulkan 에만 있고 모바일 Vulkan 은 대개, WebGPU 는 늘 없다 — 그런 장치에 올릴 때 쓴다(`docs/agents/Platform.md`).
         *          언리얼도 `PF_R32G32B32F` 를 플랫폼이 못 쓰면 `PF_A32B32G32R32F` 로 올린다(기억).
         * @return 원본이 세 채널 실수가 아니거나 바이트가 텍셀 크기의 배수가 아니면 false 이고 @p outImage 는 건드리지 않습니다.
         */
        [[nodiscard]] static bool expandToFourChannels( const DDSImageData& image, DDSImageData& outImage );
        /**
         * @brief 텍스처 품질(`-gv_textureMipDrop`)로 버릴 위쪽 밉을 고릅니다. 밉 사슬이 있는 텍스처만 줄이고, 남은 밉 0 은 `kMinMipDropExtent` 이상이고
         *        블록 크기의 배수여야 합니다(BC 는 4 의 배수 — 아니면 백엔드가 만들지 못한다). 마지막 밉 하나는 늘 남깁니다.
         * @details 밉이 하나뿐인 텍스처(UI 아이콘 · 글꼴 아틀라스 · 룩업 표)는 줄이지 않는다. 화면에 1:1 로 그리는 것이라 밉을 만들지 않기 때문이다.
         */
        static Texture2DMipDrop computeMipDrop( RHIFormat format, uint32 width, uint32 height, uint32 mipCount, int32 requestedDrop );

        /** @brief 밉을 버린 뒤 밉 0 의 짧은 변이 이보다 작아지지 않습니다(작은 텍스처는 버려도 얻는 메모리가 없다). */
        static constexpr uint32 kMinMipDropExtent = 64;

    private:
        /**
         * @brief 만든 텍스처 @p handle 에 @p upload 를 제출합니다. `Accepted` 면 @p outTicket 에 티켓을 담습니다. `Busy`(비차단일 때) · 거절 · 시간 초과면 텍스처를 지우고 그 결과를 돌려줍니다.
         * @details 첫 업로드 두 갈래(밉 사슬 · CPU 원본)가 같은 정리를 쓴다 — 따로 쓰면 한쪽만 지우기를 빠뜨린다.
         */
        [[nodiscard]] static Texture2DUploadStep submitCreatedTexture( IRHIDevice& device, RHITextureHandle handle, const RHITextureUploadDesc& upload, AsyncWait asyncWait,
                                                                       string_view label, RHITransferTicket& outTicket );
        /** @brief @p device 가 @p image 의 형식을 받으면 그대로, 세 채널 실수인데 못 받으면 네 채널로 편 @p outExpanded 를 돌려줍니다(`expandToFourChannels`). */
        static const DDSImageData& selectDeviceImage( const IRHIDevice& device, const DDSImageData& image, DDSImageData& outExpanded );
        /** @brief 임시 값은 받지 않습니다 — 돌려주는 참조가 @p image 를 가리킬 수 있다. */
        static const DDSImageData& selectDeviceImage( const IRHIDevice& device, DDSImageData&& image, DDSImageData& outExpanded ) = delete;
        /**
         * @brief 새 GPU 텍스처를 만들고 위쪽 @p drop 밉을 뺀 사슬의 업로드를 제출합니다(SRV 는 등록하지 않는다). 실패하면 오류를 남기고 만든 것을 지우며 @p outHandle 은 0 입니다.
         * @details 처음 업로드(`beginUploadFromImage`)와 스트리밍의 바꿔 끼우기(`beginUploadMips`)가 같은 순서를 쓴다 — 둘이 따로 쓰면 한쪽만 실패 정리를 빠뜨린다.
         */
        [[nodiscard]] static Texture2DUploadStep createAndSubmitMips( IRHIDevice& device, string_view relativePath, const DDSImageData& image, RHIFormat format,
                                                                      const Texture2DMipDrop& drop, AsyncWait asyncWait, RHITextureDesc& outDesc, RHITextureHandle& outHandle,
                                                                      RHITransferTicket& outTicket );
        /**
         * @brief 밉 @p firstMip 부터 끝까지 읽은 바이트 @p mipBytes 로 새 텍스처를 만들고 업로드를 제출합니다(`createAndSubmitMips`). 바이트는 옮겨 쓰고 끝나면 돌려줍니다.
         * @details 꼬리 첫 로드(`beginUploadTail`)와 밉 바꿔 끼우기(`beginUploadMips`)가 쓴다. 읽은 크기가 밉 구간과 다르면 오류를 남기고 `Failed` 다.
         * @param requiredFormat 장치에 맞춘 형식이 이것이어야 합니다(바꿔 끼우기는 지금 형식). Unknown 이면 아는 형식이면 됩니다.
         */
        [[nodiscard]] static Texture2DUploadStep submitMipRange( IRHIDevice& device, string_view relativePath, const TextureMipLayout& layout, uint32 firstMip, vector<uint8>& mipBytes,
                                                                 RHIFormat requiredFormat, AsyncWait asyncWait, RHITextureDesc& outDesc, RHITextureHandle& outHandle,
                                                                 RHITransferTicket& outTicket );
        /** @brief 제출한 첫 업로드의 텍스처 @p handle 을 넘겨받습니다(SRV 는 `finishUpload` 가 등록한다). 첫 업로드 네 갈래가 이 한 곳으로 적는다. */
        void attachSubmittedTexture( IRHIDevice* pDevice, string_view path, const RHITextureDesc& desc, RHITextureHandle handle, RHITransferTicket ticket, uint32 streamedMipCount );
        /** @brief 디바이스에 묶인 상태(핸들 · 번호 · 낸 업로드)를 비웁니다. `clearRHI` · `releaseRHI` 의 같은 끝이다. */
        void resetDeviceState();
        /**
         * @brief 새 업로드 앞 정리입니다. 산 SRV 번호가 있으면 아무것도 하지 않고 false 를, 아니면 남은 핸들(낸 업로드 · 실패한 업로드)을 지키던 번호만 남기고 놓은 뒤 true 를 돌려줍니다.
         * @details 첫 업로드 네 갈래가 이 한 곳을 거친다. 산 번호는 머티리얼 · 데칼이 한 번 받아 쥔 값이라(`getStableSRV`), 다시 올리며 놓으면 그 번호가 해제된 칸이 된다
         *          (장치 교체의 `initRHI` 가 먼저 올린 텍스처에 읽던 로드가 다시 올리던 길, `RHI.BindlessIndexDead`). 언리얼 `FTexture2DResource` 도 산 RHI 텍스처를 업데이트로만 바꾼다.
         */
        [[nodiscard]] bool clearForNewUpload( IRHIDevice* pDevice );

        /** @brief 제출했고 끝나지 않은 위쪽 밉 업로드입니다(`beginUploadMips`). 새 텍스처는 `finishStreamIn` 가 등록해 바꿔 끼운다. */
        struct PendingStreamIn
        {
            RHITextureHandle  _handle{ 0 };
            RHITransferTicket _ticket{};
            uint32            _width{ 0 };
            uint32            _height{ 0 };
            uint32            _mipCount{ 0 };
            uint32            _streamedMipCount{ 0 }; ///< 바꿔 끼운 뒤 아직 GPU 에 없는 위쪽 밉 수(올리기는 품질까지면 0, 내리기는 내린 밉 수)
        };

    private:
        /** @brief 이 텍스처를 업로드한 디바이스입니다. 통보가 내 것인지 가릴 때 씁니다. */
        IRHIDevice*                _pDevice;
        string                     _path;
        atomic<RHITextureHandle>   _handle;
        atomic<RHITextureSRVIndex> _srv;
        /// @brief 올리는 동안 지키는 SRV 번호입니다 — 로드를 시작할 때 예약한 번호(`attachReservedSRV`)이거나 다시 만드는 텍스처의 번호(`detachRHIKeepingSRV`)다.
        ///        다음 `finishUpload` 가 새 텍스처로 다시 묶는다(R-6). 게임 스레드가 `getStableSRV` 로 읽으므로 원자값이다.
        atomic<RHITextureSRVIndex> _keptSRV{ kInvalidDescriptorIndex };
        /// @brief `_keptSRV` 를 낸 디바이스입니다 — 다시 만드는 동안은 `_pDevice` 가 비므로 따로 둔다. 그 디바이스가 내려가면(`clearRHI` · `releaseRHI`) 번호도 버린다.
        atomic<IRHIDevice*>            _pKeptSRVDevice{ nullptr };
        RHITransferTicket              _uploadTicket{}; ///< 제출했고 `finishUpload` 가 끝내지 않은 업로드의 티켓(무효면 없음). 디바이스를 쓰는 스레드만 만지는 값이다
        PendingStreamIn                _upgrade{};      ///< 제출했고 `finishStreamIn` 가 끝내지 않은 위쪽 밉 업로드(티켓이 무효면 없음). 디바이스를 쓰는 스레드만 만진다
        uint32                         _width;
        uint32                         _height;
        uint32                         _mipCount;
        uint32                         _streamedMipCount;    ///< 아직 GPU 에 없는 위쪽 밉 수(`TextureResidency::StreamingBase` 로 올렸을 때). 0 이면 다 올라와 있다
        int32                          _qualityMipDrop{ 0 }; ///< 마지막 업로드가 받은 텍스처 품질(버린 위쪽 밉 수) — 장치를 다시 세울 때(`initRHI`) 같은 품질로 다시 올린다
        RHIFormat                      _format;
        uint8                          _bRenderTarget;                                                ///< `createRenderTarget` 으로 만들었다. 다시 만들 때 DDS 를 읽지 않는다
        atomic<RenderTargetColorSpace> _renderTargetColorSpace{ RenderTargetColorSpace::Undeclared }; ///< 렌더 타깃이 담는 색 공간(`isSampledLinear`)
        vector<uint8>                  _cpuBytes;                                                     ///< CPU 텍스처의 원본(RGBA8 밉 0). 비었으면 DDS 또는 렌더 타깃이다
        unique_ptr<DDSImageData>       _pPreparedImage;                                               ///< `prepareRHI` 가 워커에서 읽어 둔 DDS(다음 `initRHI` 가 올리고 놓는다)
        atomic<uint32>                 _residencySerial{ 0 };                                         ///< 업로드가 끝날 때마다 오른다(`getResidencySerial`)
        uint8                          _bRestoreCPUTexture{ SW_FALSE };                               ///< CPU 텍스처가 올라가 있던 채 장치가 내려갔다 — `initRHI` 가 새 장치에 다시 올린다
        uint8                          _bPrepareFailed{ SW_FALSE };                                   ///< `prepareRHI` 가 읽지 못했다(까닭은 그때 로그로 남겼다) - `initRHI` 가 다시 읽지 않는다
    };
} // namespace sw
