/**
 * @file VulkanRHIRenderPassCache.h
 * @brief Vulkan 에만 있는 렌더패스와 프레임버퍼 캐시입니다. PSO 호환 렌더패스, 합성 프레임버퍼(MRT, 컬러+깊이), desc 로 만든 렌더패스를 보관합니다.
 * @details 다른 API 는 렌더타깃을 그때그때 바인딩하지만 Vulkan 은 렌더패스와 프레임버퍼를 미리 만들어 두고 호환되는 것을
 *          골라 써야 합니다. 그 "만들어 둔 것"의 키, 레코드, 맵, 뮤텍스와 파괴 순서를 이 클래스 하나가 소유합니다.
 *
 *          스왑체인 렌더패스(CLEAR/LOAD 변종)와 공용 오프스크린 렌더패스는 캐시가 아니라 디바이스 상태라 여기 없습니다.
 *          그것들은 스왑체인과 텍스처 레코드의 수명을 따릅니다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/MemoryTag.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanOwned.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIHandle.h"

#include <tuple>

namespace sw
{
    /**
     * @class VulkanRHIRenderPassCache
     * @brief 키로 찾고 없으면 만듭니다. 파괴는 `destroyAll` 한 곳이고, 소유가 아닌 스왑체인 렌더패스만 건너뜁니다.
     */
    class VulkanRHIRenderPassCache
    {
    public:
        /** @brief 두 표의 칸을 세는 용도입니다. PSO 를 만든 쪽(렌더러 · 에디터 UI 백엔드)의 태그로 세지 않는다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::RenderCPU;

        /**
         * @brief VkRenderPass 하나의 디스크립터입니다. 렌더패스를 만드는 모든 곳이 이것을 채워 `createFromKey` 에 넘깁니다.
         * @details 스왑체인(CLEAR/LOAD), 공용 오프스크린, 포맷별 오프스크린, PSO 호환용, 합성 프레임버퍼, desc 기반 생성이
         *          모두 이것으로 `VkAttachmentDescription` 과 서브패스 의존성을 만듭니다(곳마다 손으로 적으면 의존성 마스크가
         *          조금씩 달라지고 한 곳을 고칠 때 나머지를 빠뜨립니다). 단일 서브패스이고,
         *          곳마다 다른 것(포맷, 샘플 수, loadOp, storeOp, 레이아웃)만 필드입니다. 모든 첨부의 샘플 수가 같습니다. 깊이 첨부의 스텐실은 깊이와 같은 loadOp · storeOp 입니다.
         */
        struct VulkanRenderPassKey
        {
            uint32 _colorCount{ 0 };
            uint32 _sampleCount{ 1 };                              ///< 첨부의 샘플 수(`RHITextureDesc::_sampleCount`)
            uint32 _arrColorFormat[kMaxColorAttachments]{};        ///< VkFormat
            uint32 _arrColorLoadOp[kMaxColorAttachments]{};        ///< VkAttachmentLoadOp
            uint32 _arrColorStoreOp[kMaxColorAttachments]{};       ///< VkAttachmentStoreOp
            uint32 _arrColorInitialLayout[kMaxColorAttachments]{}; ///< VkImageLayout
            uint32 _arrColorFinalLayout[kMaxColorAttachments]{};   ///< VkImageLayout
            uint32 _depthFormat{ 0 };                              ///< VkFormat; 0 = 깊이 없음
            uint32 _depthLoadOp{ 0 };                              ///< VkAttachmentLoadOp
            uint32 _depthStoreOp{ 0 };                             ///< VkAttachmentStoreOp. 기본 0 은 STORE 이고, 다르게 쓰려면 `setDepth` 뒤에 고칩니다
            uint32 _depthInitialLayout{ 0 };                       ///< VkImageLayout
            uint32 _depthFinalLayout{ 0 };                         ///< VkImageLayout

            /** @brief 컬러 첨부 하나를 덧붙입니다(storeOp 은 STORE. 다르게 쓰려면 `_arrColorStoreOp` 을 뒤에 고칩니다). */
            void addColor( uint32 vkFormat, uint32 loadOp, uint32 initialLayout, uint32 finalLayout );
            /** @brief 깊이 첨부를 둡니다. */
            void setDepth( uint32 vkFormat, uint32 loadOp, uint32 initialLayout, uint32 finalLayout );
        };

        /// @brief 합성 프레임버퍼 캐시 키입니다(컬러와 깊이 핸들 + loadOp).
        struct CompositeKey
        {
            RHITextureHandle _arrColor[kMaxColorAttachments]{};
            uint32           _colorCount{ 0 };
            RHITextureHandle _depth{ 0 };
            uint8            _arrColorLoadOp[kMaxColorAttachments]{};
            uint8            _depthLoadOp{ 0 };
            uint8            _arrColorStoreOp[kMaxColorAttachments]{}; ///< `RHIRenderPassStoreOp`
            uint8            _depthStoreOp{ 0 };                       ///< `RHIRenderPassStoreOp`
            uint16           _arrColorSlice[kMaxColorAttachments]{};   ///< 첨부마다 그릴 면
            uint16           _depthSlice{ 0 };
            uint8            _arrColorMip[kMaxColorAttachments]{}; ///< 첨부마다 그릴 밉(R-10)
            uint8            _depthMip{ 0 };

            /** @brief 키가 같으면 true 를 반환합니다. */
            bool operator==( const CompositeKey& other ) const;
            /** @brief 키의 해시를 반환합니다(`DefaultHash` 가 부른다). */
            size_t computeHash() const;

        private:
            /** @brief 해시와 비교가 함께 쓰는 칸 나열입니다(깊이 쪽). 칸을 더하면 여기만 고친다. */
            auto getHeadKey() const { return std::make_tuple( _depth.getPacked(), _colorCount, _depthLoadOp, _depthStoreOp, _depthSlice, _depthMip ); }

            /** @brief 같은 나열의 색 첨부 하나입니다. */
            auto getColorKey( uint32 colorIndex ) const
            {
                return std::make_tuple( _arrColor[colorIndex].getPacked(), _arrColorLoadOp[colorIndex], _arrColorStoreOp[colorIndex], _arrColorSlice[colorIndex], _arrColorMip[colorIndex] );
            }
        };

        /// @brief 캐시된 합성 프레임버퍼를 가리키는 값입니다(빌린 핸들). 소유는 캐시의 `CompositeEntry` 에 있습니다.
        struct CompositeRecord
        {
            VkRenderPass  _renderPass{ nullptr };
            VkFramebuffer _framebuffer{ nullptr };
            uint32        _width{ 0 };
            uint32        _height{ 0 };
        };

        /// @brief 캐시가 소유한 합성 프레임버퍼입니다. 선언의 역순(프레임버퍼 → 렌더패스)으로 놓입니다.
        struct CompositeEntry
        {
            VulkanOwned<VkRenderPass>  _renderPass;
            VulkanOwned<VkFramebuffer> _framebuffer;
            uint32                     _width{ 0 };
            uint32                     _height{ 0 };

            /** @brief 기록 문맥에 넘길 빌린 핸들 값입니다. */
            CompositeRecord makeRecord() const { return CompositeRecord{ _renderPass.get(), _framebuffer.get(), _width, _height }; }
        };

        /**
         * @brief 합성 프레임버퍼의 크기를 첨부에서 모읍니다. 색 첨부끼리는 크기가 같아야 하고, 깊이는 색보다 작으면 안 된다.
         * @details Vulkan 은 프레임버퍼 크기가 모든 첨부 이하이기만 요구한다(VUID-VkFramebufferCreateInfo-flags-04533 · 04534,
         *          https://registry.khronos.org/vulkan/specs/latest/man/html/VkFramebufferCreateInfo.html). 크기가 다른 색 첨부를 받으면 렌더 영역이 작은 첨부를 넘으므로 거절한다.
         *          색보다 큰 깊이(크기가 다른 타깃이 나눠 쓰는 깊이)는 Vulkan 이 허용하므로 받는다.
         */
        struct CompositeExtent
        {
            uint32 _width{ 0 }; ///< 0 이면 아직 첨부가 없다(첨부 크기는 밉을 내려도 1 이상이다)
            uint32 _height{ 0 };

            /** @brief 색 첨부 하나의 크기를 더합니다. 앞 색 첨부와 다르면 false 입니다. */
            [[nodiscard]] bool addColor( uint32 width, uint32 height )
            {
                if ( _width != 0 )
                    return _width == width && _height == height;
                _width  = width;
                _height = height;
                return true;
            }
            /** @brief 깊이 첨부 크기를 더합니다(색 뒤에 부른다). 색이 없으면 깊이가 크기를 정하고, 있으면 깊이가 색보다 작을 때 false 입니다. */
            [[nodiscard]] bool addDepth( uint32 width, uint32 height )
            {
                if ( _width != 0 )
                    return width >= _width && height >= _height;
                _width  = width;
                _height = height;
                return true;
            }
        };

        /// @brief PSO 에 연결된 렌더패스 포맷 키입니다. 파이프라인은 이것과 "호환되는" 렌더패스 어디서든 쓰입니다.
        struct PipelineKey
        {
            uint32 _colorCount{ 1 };
            uint32 _arrColorFormat[kMaxColorAttachments]{}; ///< VkFormat
            uint32 _depthFormat{ 0 };                       ///< VkFormat; 0 = 깊이 없음
            uint32 _sampleCount{ 1 };                       ///< 샘플 수가 다른 렌더패스는 호환되지 않는다

            /** @brief 키가 같으면 true 를 반환합니다. */
            bool operator==( const PipelineKey& other ) const;
            /** @brief 키의 해시를 반환합니다(`DefaultHash` 가 부른다). */
            size_t computeHash() const;

        private:
            /** @brief 해시와 비교가 함께 쓰는 칸 나열입니다(색 형식 밖). 칸을 더하면 여기만 고친다. */
            auto getHeadKey() const { return std::make_tuple( _depthFormat, _colorCount, _sampleCount ); }
        };

        VulkanRHIRenderPassCache();
        ~VulkanRHIRenderPassCache() = default;

        VulkanRHIRenderPassCache( const VulkanRHIRenderPassCache& )            = delete;
        VulkanRHIRenderPassCache& operator=( const VulkanRHIRenderPassCache& ) = delete;

        /** @brief 서술대로 VkRenderPass 를 만듭니다. 실패하면 VK_NULL_HANDLE 입니다. 캐시하지 않고, 부르는 쪽이 소유합니다. */
        static VkRenderPass createFromKey( VkDevice device, const VulkanRenderPassKey& passKey );

        /** @brief PSO 호환 렌더패스를 키로 찾고, 없으면 passKey 로 만들어 넣습니다. 실패하면 VK_NULL_HANDLE 입니다. */
        VkRenderPass ensurePipelineRenderPass( VkDevice device, const PipelineKey& key, const VulkanRenderPassKey& passKey );

        /** @brief 캐시된 합성 프레임버퍼를 키로만 찾습니다(첨부 뷰를 풀지 않는다). 없으면 false 입니다. */
        [[nodiscard]] bool tryGetComposite( const CompositeKey& key, CompositeRecord& outRecord ) const;
        /**
         * @brief 합성 프레임버퍼를 키로 찾고, 없으면 passKey 와 첨부 뷰로 렌더패스와 프레임버퍼를 만들어 넣습니다.
         * @details 조회와 생성이 한 임계 구역입니다. RenderGraph::executeParallel 이 여러 스레드에서 동시에 beginRenderPass 를
         *          부르므로, 나눠 놓으면 같은 키를 둘이 만들어 하나가 누수됩니다. 첨부 뷰는 부르는 쪽이 미리 찾아서 넘깁니다.
         */
        [[nodiscard]] bool ensureComposite( VkDevice device, const CompositeKey& key, const VulkanRenderPassKey& passKey, const VkImageView* pAttachmentView,
                                            uint32 attachmentCount, uint32 width, uint32 height, CompositeRecord& outRecord );
        /**
         * @brief 이 텍스처를 쓰는 합성 프레임버퍼를 캐시에서 분리해 반환합니다. 파괴는 부르는 쪽이 GPU 펜스 뒤로 미룹니다.
         * @details 실행 중인 커맨드버퍼가 아직 참조할 수 있어 여기서 바로 부수면 안 됩니다(게임뷰 리사이즈가 대표 경로).
         */
        void detachCompositesUsing( RHITextureHandle texture, vector<CompositeEntry>& outListDetached );

        /** @brief 모두 파괴하고 비웁니다(디바이스가 살아 있을 때 — 장치 종료가 부른다). */
        void destroyAll();

    private:
        /// @brief 합성 프레임버퍼 캐시를 보호합니다. 여러 스레드가 동시에 beginRenderPass 를 부릅니다.
        mutable mutex                                             _compositeMutex;
        unordered_map<CompositeKey, CompositeEntry> _mapComposite SW_GUARDED_BY( _compositeMutex );
        /// @brief PSO 호환 렌더패스 맵을 보호합니다(PSO 생성이 워커 스레드에서 불릴 수 있다).
        mutable mutex                                                                _pipelineMutex;
        unordered_map<PipelineKey, VulkanOwned<VkRenderPass>> _mapPipelineRenderPass SW_GUARDED_BY( _pipelineMutex );
    };
} // namespace sw
