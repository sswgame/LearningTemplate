/**
 * @file ModuleCatalogLoader.h
 * @brief 빌드가 쓴 모듈 표를 읽어 호스트 대상(App = 빌드 마스크, Server = Server)에 해당하는 모듈을 고릅니다. App · Server 가 같이 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class ModuleCatalog;
    struct ModuleResolution;

    /** @brief 모듈 표 읽기를 호스트(App · Server)가 같이 쓰는 도우미입니다. */
    struct SW_DEV_TOOLS_API ModuleCatalogLoader
    {
        /**
         * @brief 모듈 표(`ModuleCatalog::getBuildTableText`)를 읽고 @p targetMask(`ModuleTarget` 비트)에 해당하는 모듈을 고릅니다. 꺼진 모듈과 까닭을 로그에 남깁니다.
         * @details 게임이 쓰지 않는 키트(`SW_BUILD_UNUSED_KITS=OFF`)는 표에도 없다. Shipping 은 정적 링크라 부르지 않습니다.
         */
        [[nodiscard]] static bool loadAndResolve( uint8 targetMask, ModuleCatalog& outCatalog, ModuleResolution& outResolution );
    };
} // namespace sw
