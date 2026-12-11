/**
 * @file RenderViewWatches.cpp
 * @brief 추가 뷰 수집의 자동화 감시 값 `RenderView.HiddenCount` · `RenderView.OverflowCount` 입니다.
 * @details 시나리오만 읽는 감시 값이라 수집 TU 가 아니라 이 파일에 둔다 — 값은 패킷 빌더의 뷰 설정이 든다(`RenderPacketBuilder::getLastHiddenViewCount`).
 */
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/PackEngineSettingsSubsystem.h"
#include "Engine/Base/DeterministicRunSubsystem.h"
#include "Engine/Base/EngineSubsystemHost.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/QuitRequestSubsystem.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Config/PackEngineSettings.h"
#include "Engine/Graphics/Material/MaterialCache.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHI.h"
#include "Engine/Graphics/RHI/RHIBackendRegistrySubsystem.h"
#include "Engine/Graphics/RHI/RHICapabilities.h"
#include "Engine/Graphics/RHI/RHIRenderResource.h"
#include "Engine/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Graphics/View/SimulationOnlyFrameCounterSubsystem.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Renderer/Capture/CaptureReadiness.h"
#include "Engine/Renderer/EngineRenderer.h"
#include "Engine/Renderer/Frame/FrameRenderer.h"
#include "Engine/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Renderer/Frame/Packet/RenderPacketBuilder.h"
#include "Engine/Renderer/RHISubsystem.h"
#include "Engine/Renderer/RenderThread.h"
#include "Engine/Renderer/RenderThreadSubsystem.h"
#include "Engine/Renderer/SceneRHISubsystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UserSettings/UserSettingsEngineHandlers.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Window/GenericWindow.h"
#include "Engine/Window/MainWindowSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 마지막 수집에서 보임 판정으로 쉰 추가 뷰 수입니다. 씬과 무관하다(주 렌더러의 패킷 빌더가 든다). 렌더러가 없는 실행에는 값이 없다. */
        [[nodiscard]] bool tryGetHiddenViewCount( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pFrameRenderer = engine::findSubsystem<FrameRendererSubsystem>();
            if ( pFrameRenderer == nullptr )
                return false;
            outValue = static_cast<float64>( pFrameRenderer->getPacketBuilder().getLastHiddenViewCount() );
            return true;
        }

        /** @brief 마지막 수집에서 자리(`RenderSettings::_maxExtraViewCount`)를 얻지 못해 빠진 추가 뷰 수입니다. 렌더러가 없는 실행에는 값이 없다. */
        [[nodiscard]] bool tryGetOverflowViewCount( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pFrameRenderer = engine::findSubsystem<FrameRendererSubsystem>();
            if ( pFrameRenderer == nullptr )
                return false;
            outValue = static_cast<float64>( pFrameRenderer->getPacketBuilder().getLastOverflowViewCount() );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( renderViewOverflowCount, "RenderView.OverflowCount", "Extra views that got no view slot last frame (more cameras than EngineConfig _render._maxExtraViewCount)",
                         &tryGetOverflowViewCount, Render );
    SW_AUTOMATION_WATCH( renderViewHiddenCount, "RenderView.HiddenCount", "Extra views the visibility test rested last frame (monitor off screen, behind a wall or too small)",
                         &tryGetHiddenViewCount, Render );
} // namespace sw

// Engine/Renderer/EngineRenderer.cpp 에서 옮긴 개발 등록(배포 엔진에 컴파일되지 않게).
namespace sw
{
    namespace
    {
        struct EngineRendererWatchesInternal
        {
            /** @brief 감시 값 `Display.SDRFallback` 입니다 — 마지막 화면 출력 요청이 HDR 인데 백엔드 · 모니터가 받지 않아 SDR 로 떨어졌으면 1 입니다. */
            [[nodiscard]] static bool tryGetDisplaySDRFallback( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                EngineRendererSubsystem* const pSubsystem = engine::isEveryEngineSubsystemBound() ? engine::findSubsystem<EngineRendererSubsystem>() : nullptr;
                if ( pSubsystem == nullptr )
                    return false;
                outValue = pSubsystem->getEngineRenderer().isDisplayOutputFallenBackToSDR() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( displaySDRFallback, "Display.SDRFallback", "1 when the requested HDR display output (-gv_displayOutput, display.hdr) fell back to SDR because the backend or monitor does not take it",
                         &EngineRendererWatchesInternal::tryGetDisplaySDRFallback, Render );
} // namespace sw

// Engine/Renderer/RHISubsystem.cpp 에서 옮긴 개발 등록(배포 엔진에 컴파일되지 않게).
namespace sw
{
    namespace
    {
        struct RHISubsystemWatchesInternal
        {
            /** @brief 감시 값 `RHI.GeometryStage` · `RHI.TessellationStages` 입니다. 패스 XML 의 선택 스테이지를 붙일 수 있는 장치면 1 입니다(`RHICapabilities` 의 같은 이름 칸). */
            [[nodiscard]] static bool tryGetCapability( uint8 RHICapabilities::* pField, float64& outValue )
            {
                const RHISubsystem* const pSubsystem = engine::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr || pRHI->hasDevice() == false )
                    return false;
                outValue = pRHI->getDevice().getCapabilities().*pField != SW_FALSE ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Texture.FormatVariantActive` 입니다. 이 장치가 임포트한 DDS 가 아닌 쿠킹 변형을 읽으면 1 입니다(데스크톱 대상은 0 — 그림이 바뀌지 않는다는 뜻이다). */
            [[nodiscard]] static bool tryGetFormatVariantActive( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                if ( engine::isEveryEngineSubsystemBound() == false )
                    return false;
                outValue = engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>().getFormatVariantSuffix().empty() ? 0.0 : 1.0;
                return true;
            }

            /** @brief 감시 값 `RHI.GPUIdleWaits` 입니다. 장치가 없으면(전용 서버 · 헤드리스) 읽지 못합니다. */
            [[nodiscard]] static bool tryGetGPUIdleWaits( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RHISubsystem* const pSubsystem = engine::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr || pRHI->hasDevice() == false )
                    return false;
                outValue = static_cast<float64>( pRHI->getDevice().getGPUIdleWaitCount().get() );
                return true;
            }

            /** @brief 감시 값 `RHI.CopyQueueSubmits` 입니다. 업로드를 복사 큐에 낸 누적 횟수다(`_bCopyQueue` 가 거짓인 장치는 늘 0). */
            [[nodiscard]] static bool tryGetCopyQueueSubmitCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RHISubsystem* const pSubsystem = engine::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr || pRHI->hasDevice() == false )
                    return false;
                outValue = static_cast<float64>( pRHI->getDevice().getCopyQueueSubmitCount().get() );
                return true;
            }

            [[nodiscard]] static bool tryGetCopyQueue( const GameObjectManager* /*pManager*/, float64& outValue ) { return tryGetCapability( &RHICapabilities::_bCopyQueue, outValue ); }

            [[nodiscard]] static bool tryGetGeometryStage( const GameObjectManager* /*pManager*/, float64& outValue ) { return tryGetCapability( &RHICapabilities::_bGeometryStage, outValue ); }

            /** @brief 감시 값 `RHI.MaterialTessellation` 입니다. 변위 머티리얼을 그리는 장치면 1 입니다(`RHICapabilities::_bMaterialTessellation` — OpenGL · WebGPU 는 0). */
            [[nodiscard]] static bool tryGetMaterialTessellation( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RHISubsystem* const pSubsystem = engine::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr || pRHI->hasDevice() == false )
                    return false;
                outValue = pRHI->getDevice().getCapabilities()._bMaterialTessellation != SW_FALSE ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `RHI.ForcedSurfaceTransform` 입니다. 개발 강제 회전(`-gv_forceScreenRotation`)을 받는 장치면 1 입니다(`IRHIDevice::supportsForcedSurfaceTransform`). */
            [[nodiscard]] static bool tryGetForcedSurfaceTransform( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RHISubsystem* const pSubsystem = engine::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr || pRHI->hasDevice() == false )
                    return false;
                outValue = pRHI->getDevice().supportsForcedSurfaceTransform() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `RHI.ForcedHDROutput` 입니다. 개발 강제 HDR 출력(`-gv_forceHDROutput`)을 받는 장치면 1 입니다(`IRHIDevice::supportsForcedHDROutput`). */
            [[nodiscard]] static bool tryGetForcedHDROutput( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RHISubsystem* const pSubsystem = engine::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr || pRHI->hasDevice() == false )
                    return false;
                outValue = pRHI->getDevice().supportsForcedHDROutput() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `RHI.SupportsBC7` 입니다. 네 데스크톱 백엔드가 모두 1 이어야 합니다(`IRHIDevice::supportsTextureFormat` 의 실제 장치 답). */
            [[nodiscard]] static bool tryGetSupportsBC7( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RHISubsystem* const pSubsystem = engine::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr || pRHI->hasDevice() == false )
                    return false;
                outValue = pRHI->getDevice().supportsTextureFormat( RHIFormat::BC7_UNORM ) ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Display.HDROutput` 입니다. 주 스왑체인이 HDR 색 공간(HDR10 · scRGB)이라 `FrameDisplayEncode` 가 화면에 쓰면 1 입니다. */
            [[nodiscard]] static bool tryGetHDROutput( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RHISubsystem* const pSubsystem = engine::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI       = pSubsystem != nullptr ? pSubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr || pRHI->hasDevice() == false )
                    return false;
                outValue = pRHI->getDevice().getBackBufferColorSpace() != RHIColorSpace::SRGBNonLinear ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool tryGetTessellationStages( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetCapability( &RHICapabilities::_bTessellationStages, outValue );
            }

            /** @brief 감시 값 `RHI.BindlessValidatorLayers` 입니다. RHI bindless 검사 칸에 든 데코레이터 수다(검증 개발 기능 `DevFeature_RHIValidation` 이 붙으면 1, 바꾼 다음 프레임에 든다). */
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

    SW_AUTOMATION_WATCH( rhiGPUIdleWaits, "RHI.GPUIdleWaits", "Times waitIdle stalled for the whole GPU (cumulative) - scene activation and asset hot reload must not raise it", &RHISubsystemWatchesInternal::tryGetGPUIdleWaits, Render );
    SW_AUTOMATION_WATCH( rhiForcedSurfaceTransform, "RHI.ForcedSurfaceTransform",
                         "1 when this device takes the development screen rotation (-gv_forceScreenRotation: DX11, DX12, OpenGL) - 0 on Vulkan and WebGPU", &RHISubsystemWatchesInternal::tryGetForcedSurfaceTransform, Render );
    SW_AUTOMATION_WATCH( rhiForcedHDROutput, "RHI.ForcedHDROutput", "1 when this device takes the development HDR output (-gv_forceHDROutput: DX11, DX12) - 0 on Vulkan, OpenGL and WebGPU",
                         &RHISubsystemWatchesInternal::tryGetForcedHDROutput, Render );
    SW_AUTOMATION_WATCH( displayHDROutput, "Display.HDROutput", "1 when the main swap chain is in an HDR color space (HDR10, scRGB) and the HDR encode pass writes the screen",
                         &RHISubsystemWatchesInternal::tryGetHDROutput, Render );
    SW_AUTOMATION_WATCH( rhiSupportsBC7, "RHI.SupportsBC7", "1 when this device can sample BC7 textures", &RHISubsystemWatchesInternal::tryGetSupportsBC7, Render );
    SW_AUTOMATION_WATCH( rhiMaterialTessellation, "RHI.MaterialTessellation", "1 when this device draws displaced materials (hull and domain stages on material shaders) - 0 on OpenGL and WebGPU",
                         &RHISubsystemWatchesInternal::tryGetMaterialTessellation, Render );
    SW_AUTOMATION_WATCH( rhiGeometryStage, "RHI.GeometryStage", "1 when pipeline passes can add a geometry stage - 0 on WebGPU and on Vulkan devices without geometryShader",
                         &RHISubsystemWatchesInternal::tryGetGeometryStage, Render );
    SW_AUTOMATION_WATCH( rhiCopyQueue, "RHI.CopyQueue", "1 when first texture uploads go to a dedicated copy queue - DX12, and Vulkan devices with a transfer-only queue family; 0 elsewhere",
                         &RHISubsystemWatchesInternal::tryGetCopyQueue, Render );
    SW_AUTOMATION_WATCH( rhiCopyQueueSubmits, "RHI.CopyQueueSubmits", "Texture uploads sent to the copy queue (cumulative) - stays 0 when RHI.CopyQueue is 0",
                         &RHISubsystemWatchesInternal::tryGetCopyQueueSubmitCount, Render );
    SW_AUTOMATION_WATCH( rhiTessellationStages, "RHI.TessellationStages", "1 when pipeline passes can add hull and domain stages - 0 on WebGPU and on Vulkan devices without tessellationShader (dzn)",
                         &RHISubsystemWatchesInternal::tryGetTessellationStages, Render );
    SW_AUTOMATION_WATCH( rhiBindlessValidatorLayers, "RHI.BindlessValidatorLayers", "Decorators wrapped around the RHI bindless index validator slot (rebuilt at the next frame start after a change)",
                         &RHISubsystemWatchesInternal::tryGetBindlessValidatorLayers, Render );
    SW_AUTOMATION_WATCH( textureFormatVariantActive, "Texture.FormatVariantActive", "1 when textures read a cooked format variant instead of the imported DDS (0 on the desktop target)", &RHISubsystemWatchesInternal::tryGetFormatVariantActive, Render );
} // namespace sw
