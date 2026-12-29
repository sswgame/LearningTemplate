/**
 * @file RenderQualityWatches.cpp
 * @brief 렌더 품질 단계(`gv_renderQuality` — `Config/Engine/RenderQuality.json`)가 닿은 값의 자동화 감시 값입니다(`RenderQuality.*`).
 * @details 그림자 · 텍스처 스트리밍은 프레임마다 엔진 설정의 이 칸을 바로 읽는다(사본이 없다) — 여기서 읽는 값이 다음 프레임이 쓰는 값이다. 개발 장치라 DevTools 에 둔다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineConfig.h"

namespace sw
{
    namespace
    {
        /** @brief 엔진 설정에서 멤버 포인터 사슬 @p TMemberPath 를 따라간 수 칸 하나를 읽는 감시 값 게터입니다(`_render` → `_textureStreaming` → `_poolMegabytes`). */
        template <auto... TMemberPath>
        [[nodiscard]] bool tryGetEngineConfigNumber( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EngineConfig& config = engine::EngineScopeUtil::getSubsystem<EngineConfig>();
            outValue                   = static_cast<float64>( ( config.*....*TMemberPath ) );
            return true;
        }

        // 등록 매크로 인자에 꺾쇠 안 쉼표를 넣지 않게 게터마다 이름을 붙인다.
        constexpr auto kReadTexturePoolMegabytes         = &tryGetEngineConfigNumber<&EngineConfig::_render, &RenderSettings::_textureStreaming, &TextureStreamingSettings::_poolMegabytes>;
        constexpr auto kReadShadowLocalMinTileResolution = &tryGetEngineConfigNumber<&EngineConfig::_render, &RenderSettings::_shadowLocalMinTileResolution>;
        constexpr auto kReadShadowLocalCullSlotLimit     = &tryGetEngineConfigNumber<&EngineConfig::_render, &RenderSettings::_shadowLocalCullSlotLimit>;
    } // namespace

    SW_AUTOMATION_WATCH( renderQualityTexturePoolMegabytes, "RenderQuality.TexturePoolMegabytes", "Texture streaming pool budget (MB) the renderer reads each frame", kReadTexturePoolMegabytes, DrawnFrame );
    SW_AUTOMATION_WATCH( renderQualityShadowLocalMinTileResolution, "RenderQuality.ShadowLocalMinTileResolution",
                         "Smallest local shadow atlas tile side (texels) the renderer reads each frame", kReadShadowLocalMinTileResolution, DrawnFrame );
    SW_AUTOMATION_WATCH( renderQualityShadowLocalCullSlotLimit, "RenderQuality.ShadowLocalCullSlotLimit", "Local shadow lights that get their own culling slot each frame",
                         kReadShadowLocalCullSlotLimit, DrawnFrame );
} // namespace sw
