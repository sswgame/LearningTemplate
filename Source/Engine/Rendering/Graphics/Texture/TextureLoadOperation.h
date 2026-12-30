/**
 * @file TextureLoadOperation.h
 * @brief 텍스처 로드 하나(`TextureLoadOperation`)와 그 핸들(`TextureHandle`), 요청에 적는 스트리밍 갈래(`TextureStreamingGroup`)입니다. 핸들만 드는 쪽(머티리얼 · 게임 컴포넌트)은 캐시(`TextureCache.h`) 대신 이 헤더만 읽는다.
 * @details 게임이 보는 헤더라 `Texture2D`(GPU 텍스처 · SRV)와 캐시의 안쪽 상태(`TextureCacheImpl`)를 앞선 선언으로만 안다. 몸통은 그 상태가 있는 `TextureCache.cpp` 에 있다.
 *          SRV 번호 형식은 `Engine/Base/RHIDescriptorIndex.h` 에서 받는다 — 게임 타깃 가드가 `Engine/Rendering/Graphics/RHI`(RHIHandle.h)를 막는다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/RHIDescriptorIndex.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/Image/TextureMipLayout.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DDSImageData;
    struct TextureCacheImpl; // 캐시의 안쪽 상태(TextureCache.cpp)
    class IRHIDevice;
    class Texture2D;
    class TextureLoadOperation;
    enum class TextureResidency : uint8; // 값은 Texture2D.h — 로드 작업이 칸으로만 든다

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

    /** @brief 텍스처 로드 핸들입니다. 핸들이 살아 있는 동안 준비된 텍스처의 참조 하나를 쥡니다(놓으면 `release` 와 같다). */
    using TextureHandle = AssetHandle<TextureLoadOperation>;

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
        static shared_ptr<TextureLoadOperation> create( string_view key, IRHIDevice* pDevice, Source source, Texture2D* pTexture, weak_ptr<TextureCacheImpl> pCache );
        TextureLoadOperation( const CreateKey&, string_view key, IRHIDevice* pDevice, Source source, Texture2D* pTexture, weak_ptr<TextureCacheImpl> pCache );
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
         * @brief 이 로드의 텍스처를 가리키는 bindless 번호입니다 — 머티리얼이 한 번 받아 쥔다. 로드 중이면 로드 중 텍스처, 끝나면 진짜 텍스처, 실패하면 누락 체커를 가리킨다.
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
        /** @brief 스트리밍 로드의 읽기입니다(워커) — 머리로 밉 구간을 구하고 꼬리 밉(스트리밍 기반이 올리는 밉부터 끝까지)만 읽는다. 읽은 바이트 수를 돌려줍니다. */
        [[nodiscard]] expected<uint64> readHeadAndTail();
        /** @brief 두 대기 목록에서 이 로드 작업을 뺍니다(다른 스레드가 먼저 집었거나 끝났을 때). */
        void removeFromPollLists( TextureCacheImpl& cache );
        /** @brief 업로드가 끝난(또는 실패한) 뒤의 마무리입니다 — 항목을 공개하고 결과를 단계 결과로 바꿉니다. */
        [[nodiscard]] expected<AssetCompletionStep> finalizeLoad( TextureCacheImpl& cache, bool bReady );

    private:
        friend class TextureCache;                    // 캐시 적중은 단계를 거치지 않고 참조를 쥔 `Ready` 로 만든다 · 렌더 타깃 크기를 적는다
        unique_ptr<DDSImageData>       _pImage;       ///< 로드 단계가 읽은 그림(파일만). 완료 단계가 올리고 버린다
        string                         _readPath;     ///< 로드 단계가 실제로 읽은 파일(형식 변형이면 변형 파일) — 위쪽 밉을 범위로 다시 읽는다
        TextureMipLayout               _mipLayout;    ///< 머리로 구한 밉 구간(스트리밍 로드만)
        vector<uint8>                  _tailBytes;    ///< 머리 + 꼬리로 읽은 꼬리 밉 바이트(스트리밍 로드만 — `_pImage` 대신). 완료 단계가 올리고 버린다
        uint32                         _tailFirstMip; ///< 꼬리의 가장 큰 밉
        string                         _loadError;    ///< 로드 단계의 실패 이유 — 완료 단계가 드러낸다
        weak_ptr<TextureCacheImpl>     _pCache;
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
} // namespace sw
