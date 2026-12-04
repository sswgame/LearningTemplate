/**
 * @file AssetReadRemapHook.h
 * @brief 에셋 입구(`AssetIO`)가 찾기 전에 에셋 id 를 바꾸는 자리입니다. 위 층의 경로 교체 표(`AssetRemap`)가 함수를 걸고 엔진 범위에 드러낸다.
 * @details 입구가 교체 표를 include 하면 콘텐츠 층이 직렬화 층(태그 식 · XML)을 끌어 층 안 순환이 된다. 팩 매니저(`PackManager`)처럼 위 층이 든 값을
 *          서브시스템 칸으로 찾는다. 칸이 비면(엔진 없이 도는 도구 · 쿠커 · 테스트) 바꾸지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    /**
     * @struct AssetReadRemapHook
     * @brief 읽기 전 id 교체 함수 하나입니다. 경로 교체 표 서브시스템이 멤버로 들고 칸에 건다(`AssetRemap.cpp` 의 등록).
     */
    struct SW_API AssetReadRemapHook
    {
        /** @brief @p assetID 를 바꿔야 하면 @p outAssetID 에 새 id 를 쓰고 true 입니다. 바꾸지 않으면 false 입니다. */
        using ResolveFunction = bool ( * )( string_view assetID, string& outAssetID );

        ResolveFunction _pResolve{ nullptr };

        SW_SUBSYSTEM_SLOT( AssetReadRemapHook, Optional );
    };
} // namespace sw
