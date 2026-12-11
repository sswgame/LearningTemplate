/**
 * @file RenderQualityWatches.cpp
 * @brief 렌더 품질 단계(`gv_renderQuality` — `Config/Engine/RenderQuality.json`)가 닿은 값의 자동화 감시 값입니다(`RenderQuality.*`).
 * @details 그림자 · 텍스처 스트리밍은 프레임마다 엔진 설정의 이 칸을 바로 읽는다(사본이 없다) — 여기서 읽는 값이 다음 프레임이 쓰는 값이다. 개발 장치라 DevTools 에 둔다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineConfig.h"

namespace sw
{
    namespace
    {
        [[nodiscard]] bool tryGetTexturePoolMegabytes( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( engine::getSubsystem<EngineConfig>()._render._textureStreaming._poolMegabytes );
            return true;
        }

        [[nodiscard]] bool tryGetShadowLocalMinTileResolution( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( engine::getSubsystem<EngineConfig>()._render._shadowLocalMinTileResolution );
            return true;
        }

        [[nodiscard]] bool tryGetShadowLocalCullSlotLimit( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( engine::getSubsystem<EngineConfig>()._render._shadowLocalCullSlotLimit );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( renderQualityTexturePoolMegabytes, "RenderQuality.TexturePoolMegabytes", "Texture streaming pool budget (MB) the renderer reads each frame", &tryGetTexturePoolMegabytes, Render );
    SW_AUTOMATION_WATCH( renderQualityShadowLocalMinTileResolution, "RenderQuality.ShadowLocalMinTileResolution",
                         "Smallest local shadow atlas tile side (texels) the renderer reads each frame", &tryGetShadowLocalMinTileResolution, Render );
    SW_AUTOMATION_WATCH( renderQualityShadowLocalCullSlotLimit, "RenderQuality.ShadowLocalCullSlotLimit", "Local shadow lights that get their own culling slot each frame",
                         &tryGetShadowLocalCullSlotLimit, Render );
} // namespace sw
