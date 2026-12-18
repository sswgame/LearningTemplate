/**
 * @file RHIWatches.cpp
 * @brief RHI 장치 · 화면 출력 · 텍스처 변형의 자동화 감시 값(`RHI.*` · `Display.*` · `Texture.FormatVariantActive`)입니다.
 * @details 뷰 수집 감시 값(`RenderViewWatches.cpp`)과 읽는 서비스가 달라(장치 · 엔진 렌더러 · 텍스처 캐시) 따로 둔다. 엔진의 `RHISubsystem.cpp` · `EngineRenderer.cpp` 에서 옮긴 개발 등록이다(배포 엔진에 컴파일되지 않게).
 */
#include "pch.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHI.h"
#include "Engine/Graphics/RHI/RHICapabilities.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Renderer/EngineRenderer.h"
#include "Engine/Renderer/RHISubsystem.h"

namespace sw
{
    namespace
    {
        struct RHIWatchesInternal
        {
            /** @brief 감시 값 `Display.SDRFallback` 입니다 — 마지막 화면 출력 요청이 HDR 인데 백엔드 · 모니터가 받지 않아 SDR 로 떨어졌으면 1 입니다. */
            [[nodiscard]] static bool tryGetDisplaySDRFallback( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                EngineRendererSubsystem* const pSubsystem = engine::findSubsystem<EngineRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return false;
                outValue = pSubsystem->getEngineRenderer().isDisplayOutputFallenBackToSDR() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 지금 RHI 의 장치입니다. RHI 서비스 · 장치가 없으면(전용 서버 · 헤드리스) nullptr 이라 장치 감시 값은 값이 없다. */
            [[nodiscard]] static const IRHIDevice* findDevice()
            {
                const RHISubsystem* const pSubsystem = engine::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                return pRHI != nullptr && pRHI->hasDevice() ? &pRHI->getDevice() : nullptr;
            }

            /** @brief 감시 값 `RHI.GeometryStage` · `RHI.TessellationStages` 입니다. 패스 XML 의 선택 스테이지를 붙일 수 있는 장치면 1 입니다(`RHICapabilities` 의 같은 이름 칸). */
            [[nodiscard]] static bool tryGetCapability( uint8 RHICapabilities::* pField, float64& outValue )
            {
                const IRHIDevice* const pDevice = findDevice();
                if ( pDevice == nullptr )
                    return false;
                outValue = pDevice->getCapabilities().*pField != SW_FALSE ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Texture.FormatVariantActive` 입니다. 이 장치가 임포트한 DDS 가 아닌 쿠킹 변형을 읽으면 1 입니다(데스크톱 대상은 0 — 그림이 바뀌지 않는다는 뜻이다). */
            [[nodiscard]] static bool tryGetFormatVariantActive( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const TextureCache* const pTextures = AssetManager::findAssetCache<TextureCache>( engine::findSubsystem<AssetManager>() );
                if ( pTextures == nullptr )
                    return false;
                outValue = pTextures->getFormatVariantSuffix().empty() ? 0.0 : 1.0;
                return true;
            }

            /** @brief 감시 값 `RHI.GPUIdleWaits` 입니다. 장치가 없으면(전용 서버 · 헤드리스) 읽지 못합니다. */
            [[nodiscard]] static bool tryGetGPUIdleWaits( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const IRHIDevice* const pDevice = findDevice();
                if ( pDevice == nullptr )
                    return false;
                outValue = static_cast<float64>( pDevice->getGPUIdleWaitCount().get() );
                return true;
            }

            /** @brief 감시 값 `RHI.CopyQueueSubmits` 입니다. 업로드를 복사 큐에 낸 누적 횟수다(`_bCopyQueue` 가 거짓인 장치는 늘 0). */
            [[nodiscard]] static bool tryGetCopyQueueSubmitCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const IRHIDevice* const pDevice = findDevice();
                if ( pDevice == nullptr )
                    return false;
                outValue = static_cast<float64>( pDevice->getCopyQueueSubmitCount().get() );
                return true;
            }

            [[nodiscard]] static bool tryGetCopyQueue( const GameObjectManager* /*pManager*/, float64& outValue ) { return tryGetCapability( &RHICapabilities::_bCopyQueue, outValue ); }

            [[nodiscard]] static bool tryGetGeometryStage( const GameObjectManager* /*pManager*/, float64& outValue ) { return tryGetCapability( &RHICapabilities::_bGeometryStage, outValue ); }

            /** @brief 감시 값 `RHI.MaterialTessellation` 입니다. 변위 머티리얼을 그리는 장치면 1 입니다(`RHICapabilities::_bMaterialTessellation` — OpenGL · WebGPU 는 0). */
            [[nodiscard]] static bool tryGetMaterialTessellation( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetCapability( &RHICapabilities::_bMaterialTessellation, outValue );
            }

            /** @brief 감시 값 `RHI.ForcedSurfaceTransform` 입니다. 개발 강제 회전(`-gv_forceScreenRotation`)을 받는 장치면 1 입니다(`IRHIDevice::supportsForcedSurfaceTransform`). */
            [[nodiscard]] static bool tryGetForcedSurfaceTransform( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const IRHIDevice* const pDevice = findDevice();
                if ( pDevice == nullptr )
                    return false;
                outValue = pDevice->supportsForcedSurfaceTransform() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `RHI.ForcedHDROutput` 입니다. 개발 강제 HDR 출력(`-gv_forceHDROutput`)을 받는 장치면 1 입니다(`IRHIDevice::supportsForcedHDROutput`). */
            [[nodiscard]] static bool tryGetForcedHDROutput( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const IRHIDevice* const pDevice = findDevice();
                if ( pDevice == nullptr )
                    return false;
                outValue = pDevice->supportsForcedHDROutput() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `RHI.SupportsBC7` 입니다. 네 데스크톱 백엔드가 모두 1 이어야 합니다(`IRHIDevice::supportsTextureFormat` 의 실제 장치 답). */
            [[nodiscard]] static bool tryGetSupportsBC7( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const IRHIDevice* const pDevice = findDevice();
                if ( pDevice == nullptr )
                    return false;
                outValue = pDevice->supportsTextureFormat( RHIFormat::BC7_UNORM ) ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Display.HDROutput` 입니다. 주 스왑체인이 HDR 색 공간(HDR10 · scRGB)이라 `FrameDisplayEncode` 가 화면에 쓰면 1 입니다. */
            [[nodiscard]] static bool tryGetHDROutput( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const IRHIDevice* const pDevice = findDevice();
                if ( pDevice == nullptr )
                    return false;
                outValue = pDevice->getBackBufferColorSpace() != RHIColorSpace::SRGBNonLinear ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool tryGetTessellationStages( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetCapability( &RHICapabilities::_bTessellationStages, outValue );
            }

            /** @brief 감시 값 `RHI.BindlessValidatorLayers` 입니다. RHI bindless 검사 칸에 든 데코레이터 수다(검증 개발 기능 `DevFeature_RHIValidation` 이 붙으면 1, 바꾼 다음 프레임에 든다). 장치가 없어도 읽는다. */
            [[nodiscard]] static bool tryGetBindlessValidatorLayers( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RHISubsystem* const pSubsystem = engine::findSubsystem<RHISubsystem>();
                RHI* const                pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr )
                    return false;
                outValue = static_cast<float64>( pRHI->getBindlessIndexValidatorSlot().getBuiltCount() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( displaySDRFallback, "Display.SDRFallback", "1 when the requested HDR display output (-gv_displayOutput, display.hdr) fell back to SDR because the backend or monitor does not take it",
                         &RHIWatchesInternal::tryGetDisplaySDRFallback, Render );
    SW_AUTOMATION_WATCH( rhiGPUIdleWaits, "RHI.GPUIdleWaits", "Times waitIdle stalled for the whole GPU (cumulative) - scene activation and asset hot reload must not raise it", &RHIWatchesInternal::tryGetGPUIdleWaits, Render );
    SW_AUTOMATION_WATCH( rhiForcedSurfaceTransform, "RHI.ForcedSurfaceTransform",
                         "1 when this device takes the development screen rotation (-gv_forceScreenRotation: DX11, DX12, OpenGL) - 0 on Vulkan and WebGPU", &RHIWatchesInternal::tryGetForcedSurfaceTransform, Render );
    SW_AUTOMATION_WATCH( rhiForcedHDROutput, "RHI.ForcedHDROutput", "1 when this device takes the development HDR output (-gv_forceHDROutput: DX11, DX12) - 0 on Vulkan, OpenGL and WebGPU",
                         &RHIWatchesInternal::tryGetForcedHDROutput, Render );
    SW_AUTOMATION_WATCH( displayHDROutput, "Display.HDROutput", "1 when the main swap chain is in an HDR color space (HDR10, scRGB) and the HDR encode pass writes the screen",
                         &RHIWatchesInternal::tryGetHDROutput, Render );
    SW_AUTOMATION_WATCH( rhiSupportsBC7, "RHI.SupportsBC7", "1 when this device can sample BC7 textures", &RHIWatchesInternal::tryGetSupportsBC7, Render );
    SW_AUTOMATION_WATCH( rhiMaterialTessellation, "RHI.MaterialTessellation", "1 when this device draws displaced materials (hull and domain stages on material shaders) - 0 on OpenGL and WebGPU",
                         &RHIWatchesInternal::tryGetMaterialTessellation, Render );
    SW_AUTOMATION_WATCH( rhiGeometryStage, "RHI.GeometryStage", "1 when pipeline passes can add a geometry stage - 0 on WebGPU and on Vulkan devices without geometryShader",
                         &RHIWatchesInternal::tryGetGeometryStage, Render );
    SW_AUTOMATION_WATCH( rhiCopyQueue, "RHI.CopyQueue", "1 when first texture uploads go to a dedicated copy queue - DX12, and Vulkan devices with a transfer-only queue family; 0 elsewhere",
                         &RHIWatchesInternal::tryGetCopyQueue, Render );
    SW_AUTOMATION_WATCH( rhiCopyQueueSubmits, "RHI.CopyQueueSubmits", "Texture uploads sent to the copy queue (cumulative) - stays 0 when RHI.CopyQueue is 0",
                         &RHIWatchesInternal::tryGetCopyQueueSubmitCount, Render );
    SW_AUTOMATION_WATCH( rhiTessellationStages, "RHI.TessellationStages", "1 when pipeline passes can add hull and domain stages - 0 on WebGPU and on Vulkan devices without tessellationShader (dzn)",
                         &RHIWatchesInternal::tryGetTessellationStages, Render );
    SW_AUTOMATION_WATCH( rhiBindlessValidatorLayers, "RHI.BindlessValidatorLayers", "Decorators wrapped around the RHI bindless index validator slot (rebuilt at the next frame start after a change)",
                         &RHIWatchesInternal::tryGetBindlessValidatorLayers, Render );
    SW_AUTOMATION_WATCH( textureFormatVariantActive, "Texture.FormatVariantActive", "1 when textures read a cooked format variant instead of the imported DDS (0 on the desktop target)", &RHIWatchesInternal::tryGetFormatVariantActive, Render );
} // namespace sw
