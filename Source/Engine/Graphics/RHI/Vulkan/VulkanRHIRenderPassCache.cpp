#include "pch.h"

#include "Engine/Graphics/RHI/Vulkan/VulkanRHIRenderPassCache.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Hash/RandomMix.h"

#include "Engine/Graphics/RHI/Vulkan/VulkanRHIUtil.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanResultCheck.h"

#include <vulkan/vulkan.h>

namespace sw
{
    void VulkanRHIRenderPassCache::VulkanRenderPassKey::addColor( uint32 vkFormat, uint32 loadOp, uint32 initialLayout, uint32 finalLayout )
    {
        if ( _colorCount >= kMaxColorAttachments )
            return;
        _arrColorFormat[_colorCount]        = vkFormat;
        _arrColorLoadOp[_colorCount]        = loadOp;
        _arrColorStoreOp[_colorCount]       = VK_ATTACHMENT_STORE_OP_STORE;
        _arrColorInitialLayout[_colorCount] = initialLayout;
        _arrColorFinalLayout[_colorCount]   = finalLayout;
        ++_colorCount;
    }

    void VulkanRHIRenderPassCache::VulkanRenderPassKey::setDepth( uint32 vkFormat, uint32 loadOp, uint32 initialLayout, uint32 finalLayout )
    {
        _depthFormat        = vkFormat;
        _depthLoadOp        = loadOp;
        _depthInitialLayout = initialLayout;
        _depthFinalLayout   = finalLayout;
    }

    bool VulkanRHIRenderPassCache::CompositeKey::operator==( const CompositeKey& other ) const
    {
        const bool bCompositeKeyMismatch = _colorCount != other._colorCount || _depth != other._depth || _depthLoadOp != other._depthLoadOp || _depthStoreOp != other._depthStoreOp || _depthSlice != other._depthSlice ||
                                           _depthMip != other._depthMip;
        if ( bCompositeKeyMismatch )
            return false;
        for ( uint32 colorIndex = 0; colorIndex < _colorCount; ++colorIndex )
        {
            const bool bSameAttachment = _arrColor[colorIndex] == other._arrColor[colorIndex] && _arrColorLoadOp[colorIndex] == other._arrColorLoadOp[colorIndex] && _arrColorStoreOp[colorIndex] == other._arrColorStoreOp[colorIndex] &&
                                         _arrColorSlice[colorIndex] == other._arrColorSlice[colorIndex] && _arrColorMip[colorIndex] == other._arrColorMip[colorIndex];
            if ( bSameAttachment == false )
                return false;
        }
        return true;
    }

    size_t VulkanRHIRenderPassCache::CompositeKey::computeHash() const
    {
        size_t hash = static_cast<size_t>( _depth.getPacked() ) * 1315423911u;
        hash ^= static_cast<size_t>( _colorCount ) + RandomMix::kGoldenRatio32;
        hash ^= static_cast<size_t>( _depthLoadOp ) + RandomMix::kGoldenRatio32;
        hash ^= ( static_cast<size_t>( _depthStoreOp ) << 3 ) + RandomMix::kGoldenRatio32;
        hash ^= static_cast<size_t>( _depthSlice ) * 2654435761u;
        hash ^= static_cast<size_t>( _depthMip ) + RandomMix::kGoldenRatio32; // 밉은 같음 비교가 가른다 — 해시는 퍼뜨리기만 한다
        for ( uint32 colorIndex = 0; colorIndex < _colorCount; ++colorIndex )
        {
            hash = static_cast<size_t>( RandomMix::deriveSeed( hash, static_cast<uint64>( _arrColor[colorIndex].getPacked() ) ) );
            hash ^= static_cast<size_t>( _arrColorLoadOp[colorIndex] ) + RandomMix::kGoldenRatio32;
            hash ^= ( static_cast<size_t>( _arrColorStoreOp[colorIndex] ) << 3 ) + RandomMix::kGoldenRatio32;
            hash ^= static_cast<size_t>( _arrColorSlice[colorIndex] ) * 2246822519u;
        }
        return hash;
    }

    bool VulkanRHIRenderPassCache::PipelineKey::operator==( const PipelineKey& other ) const
    {
        if ( _colorCount != other._colorCount || _depthFormat != other._depthFormat )
            return false;
        for ( uint32 colorIndex = 0; colorIndex < _colorCount; ++colorIndex )
        {
            if ( _arrColorFormat[colorIndex] != other._arrColorFormat[colorIndex] )
                return false;
        }
        return true;
    }

    size_t VulkanRHIRenderPassCache::PipelineKey::computeHash() const
    {
        size_t hash = static_cast<size_t>( _depthFormat ) * 1315423911u;
        hash ^= static_cast<size_t>( _colorCount ) + RandomMix::kGoldenRatio32;
        for ( uint32 colorIndex = 0; colorIndex < _colorCount; ++colorIndex )
        {
            hash = static_cast<size_t>( RandomMix::deriveSeed( hash, static_cast<uint64>( _arrColorFormat[colorIndex] ) ) );
        }
        return hash;
    }

    VulkanRHIRenderPassCache::VulkanRHIRenderPassCache()
        : _compositeMutex{}
        , _mapComposite{}
        , _pipelineMutex{}
        , _mapPipelineRenderPass{}
    {
    }

    VkRenderPass VulkanRHIRenderPassCache::createFromKey( VkDevice device, const VulkanRenderPassKey& passKey )
    {
        const bool bHasDepth     = passKey._depthFormat != 0;
        const bool bNoAttachment = passKey._colorCount == 0 && bHasDepth == false;
        if ( device == nullptr || bNoAttachment )
            return VK_NULL_HANDLE;

        VkAttachmentDescription arrAttachment[kMaxColorAttachments + 1]{};
        VkAttachmentReference   arrColorRef[kMaxColorAttachments]{};
        for ( uint32 colorIndex = 0; colorIndex < passKey._colorCount; ++colorIndex )
        {
            arrAttachment[colorIndex].format         = static_cast<VkFormat>( passKey._arrColorFormat[colorIndex] );
            arrAttachment[colorIndex].samples        = VK_SAMPLE_COUNT_1_BIT;
            arrAttachment[colorIndex].loadOp         = static_cast<VkAttachmentLoadOp>( passKey._arrColorLoadOp[colorIndex] );
            arrAttachment[colorIndex].storeOp        = static_cast<VkAttachmentStoreOp>( passKey._arrColorStoreOp[colorIndex] );
            arrAttachment[colorIndex].stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            arrAttachment[colorIndex].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            arrAttachment[colorIndex].initialLayout  = static_cast<VkImageLayout>( passKey._arrColorInitialLayout[colorIndex] );
            arrAttachment[colorIndex].finalLayout    = static_cast<VkImageLayout>( passKey._arrColorFinalLayout[colorIndex] );
            arrColorRef[colorIndex].attachment       = colorIndex;
            arrColorRef[colorIndex].layout           = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }

        VkAttachmentReference depthRef{};
        uint32                attachCount = passKey._colorCount;
        if ( bHasDepth )
        {
            arrAttachment[attachCount].format  = static_cast<VkFormat>( passKey._depthFormat );
            arrAttachment[attachCount].samples = VK_SAMPLE_COUNT_1_BIT;
            arrAttachment[attachCount].loadOp  = static_cast<VkAttachmentLoadOp>( passKey._depthLoadOp );
            arrAttachment[attachCount].storeOp = static_cast<VkAttachmentStoreOp>( passKey._depthStoreOp );
            // 스텐실은 깊이와 함께 다룬다 — 앞 패스가 쓴 스텐실 마스크를 뒤 패스가 읽는다. 스텐실이 없는 형식에서는 무시된다.
            arrAttachment[attachCount].stencilLoadOp  = static_cast<VkAttachmentLoadOp>( passKey._depthLoadOp );
            arrAttachment[attachCount].stencilStoreOp = static_cast<VkAttachmentStoreOp>( passKey._depthStoreOp );
            arrAttachment[attachCount].initialLayout  = static_cast<VkImageLayout>( passKey._depthInitialLayout );
            arrAttachment[attachCount].finalLayout    = static_cast<VkImageLayout>( passKey._depthFinalLayout );
            depthRef.attachment                       = attachCount;
            depthRef.layout                           = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            ++attachCount;
        }

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount    = passKey._colorCount;
        subpass.pColorAttachments       = passKey._colorCount > 0 ? arrColorRef : nullptr;
        subpass.pDepthStencilAttachment = bHasDepth ? &depthRef : nullptr;

        // 바깥(앞 패스 · 앞선 제출)의 첨부 쓰기 → 이 패스의 첨부 읽기(LOAD · 블렌드 · 깊이 테스트) · 쓰기. 같은 첨부에 이어 그리는 패스는 레이아웃이 같아 배리어가 없고(`transitionTextureLayouts`)
        // 이 의존성이 유일한 메모리 의존성이다 — 쓰기 접근을 적지 않으면 실행 순서만 서고 앞 패스의 쓰기가 보인다는 보장이 없다.
        // https://docs.vulkan.org/refpages/latest/refpages/source/VkSubpassDependency.html (접근 범위는 srcAccessMask · dstAccessMask 로 좁혀진다)
        // 이 마스크는 여기 한 곳에서만 정한다(자리마다 적으면 깊이 없는 패스에 깊이 단계를 걸거나 깊이 패스에 빼먹는다).
        // 단계 · 접근은 첨부 쓰임에서 같은 쓰임으로 가는 전이다(`VulkanRHIBarrier` — 앞 쪽은 쓰기 접근만).
        constexpr VulkanRHIBarrier::Transition kColorToColor = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::kColorAttachment, VulkanRHIBarrier::kColorAttachment );
        constexpr VulkanRHIBarrier::Transition kDepthToDepth = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::kDepthAttachment, VulkanRHIBarrier::kDepthAttachment );
        VkSubpassDependency                    dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        // 두 쪽 단계가 모두 프레임버퍼 공간(첨부 출력 · 깊이 테스트)이고 같은 첨부의 같은 픽셀만 기다린다 — 타일러가 타일마다 풀 수 있게 프레임버퍼 지역 의존성으로 건다.
        // VkSubpassDependency 의 VUID 는 바깥 의존성의 BY_REGION 을 막지 않는다(https://docs.vulkan.org/refpages/latest/refpages/source/VkSubpassDependency.html).
        dependency.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
        dependency.srcStageMask    = kColorToColor._sourceStages;
        dependency.srcAccessMask   = kColorToColor._sourceAccess;
        dependency.dstStageMask    = kColorToColor._destinationStages;
        dependency.dstAccessMask   = kColorToColor._destinationAccess;
        if ( bHasDepth )
        {
            dependency.srcStageMask |= kDepthToDepth._sourceStages;
            dependency.srcAccessMask |= kDepthToDepth._sourceAccess;
            dependency.dstStageMask |= kDepthToDepth._destinationStages;
            dependency.dstAccessMask |= kDepthToDepth._destinationAccess;
        }

        VkRenderPassCreateInfo rpInfo{};
        rpInfo.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpInfo.attachmentCount = attachCount;
        rpInfo.pAttachments    = arrAttachment;
        rpInfo.subpassCount    = 1;
        rpInfo.pSubpasses      = &subpass;
        rpInfo.dependencyCount = 1;
        rpInfo.pDependencies   = &dependency;

        VkRenderPass renderPass = VK_NULL_HANDLE;
        if ( isVkSuccess( vkCreateRenderPass( device, &rpInfo, nullptr, &renderPass ), "vkCreateRenderPass" ) == false )
            return VK_NULL_HANDLE;
        return renderPass;
    }

    VkRenderPass VulkanRHIRenderPassCache::ensurePipelineRenderPass( VkDevice device, const PipelineKey& key, const VulkanRenderPassKey& passKey )
    {
        ScopedLock<mutex> lock{ _pipelineMutex };
        const auto        existing = _mapPipelineRenderPass.find( key );
        if ( existing != _mapPipelineRenderPass.end() )
            return existing->second.get();

        VkRenderPass renderPass = createFromKey( device, passKey );
        if ( renderPass == VK_NULL_HANDLE )
            return VK_NULL_HANDLE;
        _mapPipelineRenderPass[key].attach( device, renderPass );
        return renderPass;
    }

    bool VulkanRHIRenderPassCache::tryFindComposite( const CompositeKey& key, CompositeRecord& outRecord ) const
    {
        ScopedLock<mutex> lock{ _compositeMutex };
        const auto        existing = _mapComposite.find( key );
        if ( existing == _mapComposite.end() )
            return false;
        outRecord = existing->second.makeRecord();
        return true;
    }

    bool VulkanRHIRenderPassCache::ensureComposite( VkDevice device, const CompositeKey& key, const VulkanRenderPassKey& passKey,
                                                    const VkImageView* pAttachmentView, uint32 attachmentCount, uint32 width, uint32 height,
                                                    CompositeRecord& outRecord )
    {
        ScopedLock<mutex> lock{ _compositeMutex };
        const auto        existing = _mapComposite.find( key );
        if ( existing != _mapComposite.end() )
        {
            // `tryFindComposite` 가 놓친 뒤 다른 스레드가 먼저 만든 경우다. 항목은 렌더패스와 프레임버퍼가 모두 있을 때만 들어간다.
            outRecord = existing->second.makeRecord();
            return true;
        }
        const bool bInvalidCompositeRequest = device == nullptr || attachmentCount == 0 || pAttachmentView == nullptr;
        if ( bInvalidCompositeRequest )
            return false;

        // 프레임버퍼를 만들지 못하면 `entry` 가 사라지며 렌더패스를 놓는다.
        CompositeEntry     entry{};
        const VkRenderPass renderPass = createFromKey( device, passKey );
        if ( renderPass == VK_NULL_HANDLE )
            return false;
        entry._renderPass.attach( device, renderPass );

        VkFramebufferCreateInfo fbInfo{};
        fbInfo.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbInfo.renderPass      = renderPass;
        fbInfo.attachmentCount = attachmentCount;
        fbInfo.pAttachments    = pAttachmentView;
        fbInfo.width           = width;
        fbInfo.height          = height;
        fbInfo.layers          = 1;

        VkFramebuffer framebuffer{ VK_NULL_HANDLE };
        if ( isVkSuccess( vkCreateFramebuffer( device, &fbInfo, nullptr, &framebuffer ), "vkCreateFramebuffer" ) == false )
            return false;
        entry._framebuffer.attach( device, framebuffer );
        entry._width  = width;
        entry._height = height;
        outRecord     = entry.makeRecord();
        _mapComposite.emplace( key, std::move( entry ) );
        return true;
    }

    void VulkanRHIRenderPassCache::detachCompositesUsing( RHITextureHandle texture, vector<CompositeEntry>& outListDetached )
    {
        if ( texture == nullptr )
            return;
        ScopedLock<mutex> lock{ _compositeMutex };
        for ( auto it = _mapComposite.begin(); it != _mapComposite.end(); )
        {
            bool bUses = ( it->first._depth == texture );
            for ( uint32 colorIndex = 0; colorIndex < it->first._colorCount && bUses == false; ++colorIndex )
            {
                bUses = ( it->first._arrColor[colorIndex] == texture );
            }
            if ( bUses )
            {
                outListDetached.push_back( std::move( it->second ) );
                it = _mapComposite.erase( it );
            }
            else
            {
                ++it;
            }
        }
    }

    void VulkanRHIRenderPassCache::destroyAll()
    {
        // 맵을 비우면 원소가 든 핸들이 함께 놓인다.
        {
            ScopedLock<mutex> lock{ _compositeMutex };
            _mapComposite.clear();
        }
        {
            ScopedLock<mutex> lock{ _pipelineMutex };
            _mapPipelineRenderPass.clear();
        }
    }
} // namespace sw
