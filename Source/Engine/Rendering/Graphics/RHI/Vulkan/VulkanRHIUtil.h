/**
 * @file VulkanRHIUtil.h
 * @brief Vulkan 백엔드의 여러 TU 가 함께 쓰는 내부 도우미와 플랫폼 헤더 모음입니다.
 * @details `VulkanRHIDevice.cpp` 가 초기화, 디스크립터, 렌더패스 조각으로 나뉘어 있고,
 *          그 조각들과 `VulkanRHIDeviceResources.cpp` 가 같은 도우미(`toVulkanTextureFormat`)와 같은 플랫폼 헤더 묶음을 씁니다.
 *          익명 네임스페이스에 두면 TU 마다 사본이 생겨 포맷을 더할 때 한쪽만 고치게 됩니다.
 * @note 백엔드 내부 전용입니다. RHI 경계 밖으로 나가면 안 됩니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIFrameFenceRing.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIBarrier.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanResultCheck.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include <vulkan/vulkan.h>

#if defined( SW_PLATFORM_WINDOWS )
    #include <vulkan/vulkan_win32.h>
#endif

namespace sw
{
    /** @brief Vulkan 백엔드 조각들이 함께 쓰는 순수 변환과 조회 도우미입니다. */
    struct VulkanRHIUtil
    {
        /** @brief 풀에서 기본(primary) 커맨드버퍼 `count` 개를 받는 할당 정보입니다. 백엔드의 모든 커맨드버퍼 할당이 이 한 곳을 지난다. */
        [[nodiscard]] static VkCommandBufferAllocateInfo makePrimaryCommandBufferAllocateInfo( VkCommandPool pool, uint32 count = 1 )
        {
            VkCommandBufferAllocateInfo info{};
            info.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            info.commandPool        = pool;
            info.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            info.commandBufferCount = count;
            return info;
        }

        /** @brief RHIFormat 하나의 Vulkan 값입니다. `Unknown` 은 첨부 없음이라 Vulkan 에 대응 값이 없다. */
        struct TextureFormatRow
        {
            VkFormat _vkFormat;
        };

        static constexpr auto kArrTextureFormatRow = EnumArray<RHIFormat, TextureFormatRow>::makeKeyed( {
            {       RHIFormat::R8G8B8A8_UNORM,            { VK_FORMAT_R8G8B8A8_UNORM }},
            {       RHIFormat::B8G8R8A8_UNORM,            { VK_FORMAT_B8G8R8A8_UNORM }},
            {   RHIFormat::R16G16B16A16_FLOAT,       { VK_FORMAT_R16G16B16A16_SFLOAT }},
            {    RHIFormat::D24_UNORM_S8_UINT,         { VK_FORMAT_D24_UNORM_S8_UINT }},
            {      RHIFormat::R32G32B32_FLOAT,          { VK_FORMAT_R32G32B32_SFLOAT }},
            {         RHIFormat::R32G32_FLOAT,             { VK_FORMAT_R32G32_SFLOAT }},
            {            RHIFormat::R32_FLOAT,                { VK_FORMAT_R32_SFLOAT }},
            {              RHIFormat::Unknown,                 { VK_FORMAT_UNDEFINED }},
            {            RHIFormat::BC1_UNORM,      { VK_FORMAT_BC1_RGBA_UNORM_BLOCK }},
            {            RHIFormat::BC2_UNORM,           { VK_FORMAT_BC2_UNORM_BLOCK }},
            {            RHIFormat::BC3_UNORM,           { VK_FORMAT_BC3_UNORM_BLOCK }},
            {            RHIFormat::BC4_UNORM,           { VK_FORMAT_BC4_UNORM_BLOCK }},
            {            RHIFormat::BC5_UNORM,           { VK_FORMAT_BC5_UNORM_BLOCK }},
            {            RHIFormat::BC7_UNORM,           { VK_FORMAT_BC7_UNORM_BLOCK }},
            {            RHIFormat::BC6H_UF16,         { VK_FORMAT_BC6H_UFLOAT_BLOCK }},
            {             RHIFormat::R8_UNORM,                  { VK_FORMAT_R8_UNORM }},
            {         RHIFormat::R16G16_SNORM,              { VK_FORMAT_R16G16_SNORM }},
            {       RHIFormat::ASTC_4x4_UNORM,      { VK_FORMAT_ASTC_4x4_UNORM_BLOCK }},
            {     RHIFormat::ETC2_RGBA8_UNORM, { VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK }},
            {        RHIFormat::EAC_R11_UNORM,       { VK_FORMAT_EAC_R11_UNORM_BLOCK }},
            {       RHIFormat::EAC_RG11_UNORM,    { VK_FORMAT_EAC_R11G11_UNORM_BLOCK }},
            {   RHIFormat::R32G32B32A32_FLOAT,       { VK_FORMAT_R32G32B32A32_SFLOAT }},
            {         RHIFormat::R16G16_FLOAT,             { VK_FORMAT_R16G16_SFLOAT }},
            {    RHIFormat::R10G10B10A2_UNORM,  { VK_FORMAT_A2B10G10R10_UNORM_PACK32 }},
            // sRGB 짝은 Vulkan 1.0 코어 형식이다. 압축 짝은 선형 짝과 같은 기능(textureCompressionBC · ASTC_LDR · ETC2)에 묶이고, 지원은 `supportsTextureFormat` 이 형식마다 묻는다.
            {  RHIFormat::R8G8B8A8_UNORM_SRGB,             { VK_FORMAT_R8G8B8A8_SRGB }},
            {  RHIFormat::B8G8R8A8_UNORM_SRGB,             { VK_FORMAT_B8G8R8A8_SRGB }},
            {       RHIFormat::BC1_UNORM_SRGB,       { VK_FORMAT_BC1_RGBA_SRGB_BLOCK }},
            {       RHIFormat::BC2_UNORM_SRGB,            { VK_FORMAT_BC2_SRGB_BLOCK }},
            {       RHIFormat::BC3_UNORM_SRGB,            { VK_FORMAT_BC3_SRGB_BLOCK }},
            {       RHIFormat::BC7_UNORM_SRGB,            { VK_FORMAT_BC7_SRGB_BLOCK }},
            {  RHIFormat::ASTC_4x4_UNORM_SRGB,       { VK_FORMAT_ASTC_4x4_SRGB_BLOCK }},
            {RHIFormat::ETC2_RGBA8_UNORM_SRGB,  { VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK }},
        } );
        static_assert( RHIFormatInfo::isEverySRGBRowDistinct( kArrTextureFormatRow, &TextureFormatRow::_vkFormat, VK_FORMAT_UNDEFINED ), "kArrTextureFormatRow: an sRGB row reuses its linear VkFormat" );

        static inline VkFormat toVulkanTextureFormat( RHIFormat format )
        {
            return format < RHIFormat::Count ? kArrTextureFormatRow[format]._vkFormat : VK_FORMAT_UNDEFINED;
        }

        static constexpr auto kArrBlendFactor = EnumArray<BlendFactor, VkBlendFactor>::makeKeyed( {
            {               BlendFactor::Zero,                VK_BLEND_FACTOR_ZERO},
            {                BlendFactor::One,                 VK_BLEND_FACTOR_ONE},
            {           BlendFactor::SrcColor,           VK_BLEND_FACTOR_SRC_COLOR},
            {     BlendFactor::InvSourceColor, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR},
            {           BlendFactor::SrcAlpha,           VK_BLEND_FACTOR_SRC_ALPHA},
            {     BlendFactor::InvSourceAlpha, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA},
            {           BlendFactor::DstColor,           VK_BLEND_FACTOR_DST_COLOR},
            {BlendFactor::InvDestinationColor, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR},
            {           BlendFactor::DstAlpha,           VK_BLEND_FACTOR_DST_ALPHA},
            {BlendFactor::InvDestinationAlpha, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA},
            {   BlendFactor::SrcAlphaSaturate,  VK_BLEND_FACTOR_SRC_ALPHA_SATURATE},
        } );
        static constexpr auto kArrBlendOp     = EnumArray<BlendOp, VkBlendOp>::makeKeyed( {
            {            BlendOp::Add,              VK_BLEND_OP_ADD},
            {       BlendOp::Subtract,         VK_BLEND_OP_SUBTRACT},
            {BlendOp::ReverseSubtract, VK_BLEND_OP_REVERSE_SUBTRACT},
            {            BlendOp::Min,              VK_BLEND_OP_MIN},
            {            BlendOp::Max,              VK_BLEND_OP_MAX},
        } );
        static constexpr auto kArrCompareOp   = EnumArray<CompareOp, VkCompareOp>::makeKeyed( {
            {       CompareOp::Never,            VK_COMPARE_OP_NEVER},
            {        CompareOp::Less,             VK_COMPARE_OP_LESS},
            {       CompareOp::Equal,            VK_COMPARE_OP_EQUAL},
            {   CompareOp::LessEqual,    VK_COMPARE_OP_LESS_OR_EQUAL},
            {     CompareOp::Greater,          VK_COMPARE_OP_GREATER},
            {    CompareOp::NotEqual,        VK_COMPARE_OP_NOT_EQUAL},
            {CompareOp::GreaterEqual, VK_COMPARE_OP_GREATER_OR_EQUAL},
            {      CompareOp::Always,           VK_COMPARE_OP_ALWAYS},
        } );
        static constexpr auto kArrStencilOp   = EnumArray<StencilOp, VkStencilOp>::makeKeyed( {
            {          StencilOp::Keep,                VK_STENCIL_OP_KEEP},
            {          StencilOp::Zero,                VK_STENCIL_OP_ZERO},
            {       StencilOp::Replace,             VK_STENCIL_OP_REPLACE},
            {StencilOp::IncrementClamp, VK_STENCIL_OP_INCREMENT_AND_CLAMP},
            {StencilOp::DecrementClamp, VK_STENCIL_OP_DECREMENT_AND_CLAMP},
            {        StencilOp::Invert,              VK_STENCIL_OP_INVERT},
            { StencilOp::IncrementWrap,  VK_STENCIL_OP_INCREMENT_AND_WRAP},
            { StencilOp::DecrementWrap,  VK_STENCIL_OP_DECREMENT_AND_WRAP},
        } );
        static constexpr auto kArrLoadOp      = EnumArray<RHIRenderPassLoadOp, VkAttachmentLoadOp>::makeKeyed( {
            {   RHIRenderPassLoadOp::Clear,     VK_ATTACHMENT_LOAD_OP_CLEAR},
            {    RHIRenderPassLoadOp::Load,      VK_ATTACHMENT_LOAD_OP_LOAD},
            {RHIRenderPassLoadOp::DontCare, VK_ATTACHMENT_LOAD_OP_DONT_CARE},
        } );
        static constexpr auto kArrStoreOp     = EnumArray<RHIRenderPassStoreOp, VkAttachmentStoreOp>::makeKeyed( {
            {   RHIRenderPassStoreOp::Store,     VK_ATTACHMENT_STORE_OP_STORE},
            {RHIRenderPassStoreOp::DontCare, VK_ATTACHMENT_STORE_OP_DONT_CARE},
        } );

        static VkBlendFactor       toVulkanBlendFactor( BlendFactor factor ) { return kArrBlendFactor[factor]; }
        static VkBlendOp           toVulkanBlendOp( BlendOp op ) { return kArrBlendOp[op]; }
        static VkCompareOp         toVulkanCompareOp( CompareOp func ) { return kArrCompareOp[func]; }
        static VkStencilOp         toVulkanStencilOp( StencilOp op ) { return kArrStencilOp[op]; }
        static VkAttachmentLoadOp  toVulkanLoadOp( RHIRenderPassLoadOp loadOp ) { return kArrLoadOp[loadOp]; }
        static VkAttachmentStoreOp toVulkanStoreOp( RHIRenderPassStoreOp storeOp ) { return kArrStoreOp[storeOp]; }

        static bool hasExtension( const vector<VkExtensionProperties>& listAvailableExt, const utf8* pName )
        {
            return ContainerUtil::containsIf( listAvailableExt, [&]( const VkExtensionProperties& ext )
            { return StringUtil::equals( ext.extensionName, pName ); } );
        }

        /** @brief 물리 장치 @p device 의 큐 패밀리 속성을 패밀리 번호 차례로 돌려줍니다(개수를 묻고 채우는 두 번 호출이 한 곳이다). */
        static vector<VkQueueFamilyProperties> getQueueFamilies( VkPhysicalDevice device )
        {
            uint32 familyCount{ 0 };
            vkGetPhysicalDeviceQueueFamilyProperties( device, &familyCount, nullptr );
            vector<VkQueueFamilyProperties> listFamily( familyCount );
            vkGetPhysicalDeviceQueueFamilyProperties( device, &familyCount, listFamily.data() );
            return listFamily;
        }
    };
    /** @brief 확장 함수 포인터를 조회해 디버그 메신저를 만듭니다(없으면 EXTENSION_NOT_PRESENT). */
    inline VkResult CreateDebugUtilsMessengerEXT(
        VkInstance instance, const VkDebugUtilsMessengerCreateInfoEXT* pCreateInfo,
        const VkAllocationCallbacks* pAllocator, VkDebugUtilsMessengerEXT* pDebugMessenger )
    {
        PFN_vkCreateDebugUtilsMessengerEXT func = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>( vkGetInstanceProcAddr( instance, "vkCreateDebugUtilsMessengerEXT" ) );
        if ( func != nullptr )
            return func( instance, pCreateInfo, pAllocator, pDebugMessenger );
        return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    // 디버그 메신저를 놓는 길은 `VulkanHandleRelease::destroy( VkInstance, VkDebugUtilsMessengerEXT )` 하나다(`VulkanOwned`).
} // namespace sw
