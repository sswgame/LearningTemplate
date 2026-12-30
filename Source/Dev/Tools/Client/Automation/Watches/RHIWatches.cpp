/**
 * @file RHIWatches.cpp
 * @brief RHI 장치 · 화면 출력 · 텍스처 변형의 자동화 감시 값(`RHI.*` · `Display.*` · `Texture.FormatVariantActive`)입니다.
 * @details 렌더러가 올린 값(`RendererWatches.cpp`)과 읽는 서비스가 달라(장치 · 엔진 렌더러 · 텍스처 캐시) 따로 둔다.
 */
#include "pch.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Rendering/Graphics/RHI/BindlessIndexValidationLayer.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/EngineRenderer.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FrameVirtualShadow.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 이 파일이 읽는 비공개 멤버입니다(`PrivateField`). */
        template <typename TName>
        constexpr UnboundPrivateField kRHIWatchField{};
        template <>
        constexpr PrivateField<&IRHIDevice::_copyQueueSubmitCount> kRHIWatchField<struct CopyQueueSubmitCount>{};
        template <>
        constexpr PrivateField<&IRHIDevice::_gpuIdleWaitCount> kRHIWatchField<struct GPUIdleWaitCount>{};

        struct RHIWatchesInternal
        {
            /** @brief 감시 값 `Display.SDRFallback` 입니다 — 마지막 화면 출력 요청이 HDR 인데 백엔드 · 모니터가 받지 않아 SDR 로 떨어졌으면 1 입니다. */
            [[nodiscard]] static bool tryGetDisplaySDRFallback( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                EngineRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<EngineRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return false;
                outValue = pSubsystem->getEngineRenderer().getDisplayOutput().isFallenBackToSDR() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 지금 RHI 의 장치입니다. RHI 서비스 · 장치가 없으면(전용 서버 · 헤드리스) nullptr 이라 장치 감시 값은 값이 없다. */
            [[nodiscard]] static const IRHIDevice* findDevice()
            {
                const RHISubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                return pRHI != nullptr && pRHI->hasDevice() ? &pRHI->getDevice() : nullptr;
            }

            /** @brief 장치 감시 값의 공통 몸통입니다 — 장치가 없으면 false, 있으면 @p read( 장치 ) 의 float64 를 @p outValue 에 씁니다. */
            template <typename TRead>
            [[nodiscard]] static bool readFromDevice( float64& outValue, TRead read )
            {
                const IRHIDevice* const pDevice = findDevice();
                if ( pDevice == nullptr )
                    return false;
                outValue = read( *pDevice );
                return true;
            }

            /** @brief 감시 값 `RHI.GeometryStage` · `RHI.TessellationStages` · `RHI.MaterialTessellation` · `RHI.CopyQueue` · `RHI.VertexPipelineShaderWrites` 입니다. 그 능력이 있는 장치면 1 입니다(`RHICapabilities` 의 같은 이름 칸). */
            template <uint8 RHICapabilities::* kField>
            [[nodiscard]] static bool tryGetCapability( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromDevice( outValue, []( const IRHIDevice& device )
                { return device.getCapabilities().*kField != SW_FALSE ? 1.0 : 0.0; } );
            }

            /** @brief 감시 값 `Texture.FormatVariantActive` 입니다. 이 장치가 임포트한 DDS 가 아닌 쿠킹 변형을 읽으면 1 입니다(데스크톱 대상은 0 — 그림이 바뀌지 않는다는 뜻이다). */
            [[nodiscard]] static bool tryGetFormatVariantActive( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const TextureCache* const pTextures = AssetManager::findAssetCache<TextureCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
                if ( pTextures == nullptr )
                    return false;
                outValue = pTextures->getFormatVariantSuffix().empty() ? 0.0 : 1.0;
                return true;
            }

            /** @brief 감시 값 `RHI.GPUIdleWaits` 입니다. 장치가 없으면(전용 서버 · 헤드리스) 읽지 못합니다. */
            [[nodiscard]] static bool tryGetGPUIdleWaits( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromDevice( outValue, []( const IRHIDevice& device )
                { return static_cast<float64>( kRHIWatchField<GPUIdleWaitCount>.read( device ).get() ); } );
            }

            /** @brief 감시 값 `RHI.CopyQueueSubmits` 입니다. 업로드를 복사 큐에 낸 누적 횟수다(`_bCopyQueue` 가 거짓인 장치는 늘 0). */
            [[nodiscard]] static bool tryGetCopyQueueSubmitCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromDevice( outValue, []( const IRHIDevice& device )
                { return static_cast<float64>( kRHIWatchField<CopyQueueSubmitCount>.read( device ).get() ); } );
            }

            /** @brief 감시 값 `RHI.ForcedSurfaceTransform` · `RHI.ForcedHDROutput` 입니다. 개발 강제 회전(`-gv_forceScreenRotation`) · 강제 HDR 출력(`-gv_forceHDROutput`)을 받는 장치면 1 입니다. */
            template <bool ( IRHIDevice::*kQuery )() const>
            [[nodiscard]] static bool tryGetDeviceSupport( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromDevice( outValue, []( const IRHIDevice& device )
                { return ( device.*kQuery )() ? 1.0 : 0.0; } );
            }

            /** @brief 감시 값 `RHI.VirtualShadowPool` 입니다(`FrameVirtualShadow::isSupported`). */
            [[nodiscard]] static bool tryGetVirtualShadowPool( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromDevice( outValue, []( const IRHIDevice& device )
                { return FrameVirtualShadow::isSupported( device.getBackendType() ) ? 1.0 : 0.0; } );
            }

            /** @brief 감시 값 `RHI.SupportsBC7` 입니다. 네 데스크톱 백엔드가 모두 1 이어야 합니다(`IRHIDevice::supportsTextureFormat` 의 실제 장치 답). */
            [[nodiscard]] static bool tryGetSupportsBC7( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromDevice( outValue, []( const IRHIDevice& device )
                { return device.supportsTextureFormat( RHIFormat::BC7_UNORM ) ? 1.0 : 0.0; } );
            }

            /** @brief 감시 값 `Display.HDROutput` 입니다. 주 스왑체인이 HDR 색 공간(HDR10 · scRGB)이라 `FrameDisplayEncode` 가 화면에 쓰면 1 입니다. */
            [[nodiscard]] static bool tryGetHDROutput( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromDevice( outValue, []( const IRHIDevice& device )
                { return device.getBackBufferColorSpace() != RHIColorSpace::SRGBNonLinear ? 1.0 : 0.0; } );
            }

            /** @brief 감시 값 `RHI.BindlessValidator` 입니다. bindless 검사가 켜져 있으면 1 입니다(검증 개발 기능 `DevFeature_RHIValidation`). 장치가 없어도 읽는다. */
            [[nodiscard]] static bool tryGetBindlessValidator( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = BindlessIndexValidationLayer::get().isActive() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( displaySDRFallback, "Display.SDRFallback", "1 when the requested HDR display output (-gv_displayOutput, display.hdr) fell back to SDR because the backend or monitor does not take it",
                         &RHIWatchesInternal::tryGetDisplaySDRFallback, Render );
    SW_AUTOMATION_WATCH( rhiGPUIdleWaits, "RHI.GPUIdleWaits", "Times waitIdle stalled for the whole GPU (cumulative) - scene activation and asset hot reload must not raise it", &RHIWatchesInternal::tryGetGPUIdleWaits, Render );
    SW_AUTOMATION_WATCH( rhiForcedSurfaceTransform, "RHI.ForcedSurfaceTransform",
                         "1 when this device takes the development screen rotation (-gv_forceScreenRotation: DX11, DX12, OpenGL) - 0 on Vulkan and WebGPU", &RHIWatchesInternal::tryGetDeviceSupport<&IRHIDevice::supportsForcedSurfaceTransform>, Render );
    SW_AUTOMATION_WATCH( rhiForcedHDROutput, "RHI.ForcedHDROutput", "1 when this device takes the development HDR output (-gv_forceHDROutput: DX11, DX12) - 0 on Vulkan, OpenGL and WebGPU",
                         &RHIWatchesInternal::tryGetDeviceSupport<&IRHIDevice::supportsForcedHDROutput>, Render );
    SW_AUTOMATION_WATCH( displayHDROutput, "Display.HDROutput", "1 when the main swap chain is in an HDR color space (HDR10, scRGB) and the HDR encode pass writes the screen",
                         &RHIWatchesInternal::tryGetHDROutput, Render );
    SW_AUTOMATION_WATCH( rhiSupportsBC7, "RHI.SupportsBC7", "1 when this device can sample BC7 textures", &RHIWatchesInternal::tryGetSupportsBC7, Render );
    SW_AUTOMATION_WATCH( rhiMaterialTessellation, "RHI.MaterialTessellation", "1 when this device draws displaced materials (hull and domain stages on material shaders) - 0 on OpenGL and WebGPU",
                         &RHIWatchesInternal::tryGetCapability<&RHICapabilities::_bMaterialTessellation>, Render );
    SW_AUTOMATION_WATCH( rhiGeometryStage, "RHI.GeometryStage", "1 when pipeline passes can add a geometry stage - 0 on WebGPU and on Vulkan devices without geometryShader",
                         &RHIWatchesInternal::tryGetCapability<&RHICapabilities::_bGeometryStage>, Render );
    SW_AUTOMATION_WATCH( rhiCopyQueue, "RHI.CopyQueue", "1 when first texture uploads go to a dedicated copy queue - DX12, and Vulkan devices with a transfer-only queue family; 0 elsewhere",
                         &RHIWatchesInternal::tryGetCapability<&RHICapabilities::_bCopyQueue>, Render );
    SW_AUTOMATION_WATCH( rhiCopyQueueSubmits, "RHI.CopyQueueSubmits", "Texture uploads sent to the copy queue (cumulative) - stays 0 when RHI.CopyQueue is 0",
                         &RHIWatchesInternal::tryGetCopyQueueSubmitCount, Render );
    SW_AUTOMATION_WATCH( rhiTessellationStages, "RHI.TessellationStages", "1 when pipeline passes can add hull and domain stages - 0 on WebGPU and on Vulkan devices without tessellationShader (dzn)",
                         &RHIWatchesInternal::tryGetCapability<&RHICapabilities::_bTessellationStages>, Render );
    SW_AUTOMATION_WATCH( rhiVertexPipelineShaderWrites, "RHI.VertexPipelineShaderWrites", "1 when vertex, hull, domain and geometry shaders can write buffers (shader messages from those stages) - 0 on WebGPU",
                         &RHIWatchesInternal::tryGetCapability<&RHICapabilities::_bVertexPipelineShaderWrites>, Render );
    SW_AUTOMATION_WATCH( rhiDrawIndirectCount, "RHI.DrawIndirectCount", "1 when indirect multi-draw reads its draw count from a GPU buffer (meshlet culling needs it) - 0 on DX11, WebGPU and devices without drawIndirectCount",
                         &RHIWatchesInternal::tryGetCapability<&RHICapabilities::_bDrawIndirectCount>, Render );
    SW_AUTOMATION_WATCH( rhiVirtualShadowPool, "RHI.VirtualShadowPool", "1 when the lighting shaders of this backend can read the virtual shadow page pool - 0 on WebGPU (16 textures per stage)",
                         &RHIWatchesInternal::tryGetVirtualShadowPool, Render );
    SW_AUTOMATION_WATCH( rhiBindlessValidator, "RHI.BindlessValidator", "1 when bindless index validation is on", &RHIWatchesInternal::tryGetBindlessValidator, Render );
    SW_AUTOMATION_WATCH( textureFormatVariantActive, "Texture.FormatVariantActive", "1 when textures read a cooked format variant instead of the imported DDS (0 on the desktop target)", &RHIWatchesInternal::tryGetFormatVariantActive, Render );
} // namespace sw
