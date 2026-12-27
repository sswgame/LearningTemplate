/**
 * @file CatalogValidation.h
 * @brief 카탈로그 파일 하나를 그 종류의 로더로 읽어 보고 로더가 남긴 경고 · 오류를 모읍니다 — 카탈로그 창의 Validate 와 맵 검사의 카탈로그 검사가 함께 씁니다(ImGui 없음).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"

namespace sw
{
    struct AssetTypeDesc;
} // namespace sw

namespace sw::editor
{
    /** @brief 파일 머리말을 참고하세요. */
    struct SW_EDITOR_API CatalogValidation
    {
        /** @brief 에셋 @p assetID 를 종류 @p type 의 로더로 읽습니다. 읽혔으면 true 이고, 로더가 남긴 경고 · 오류 줄을 @p outListWarning 에 담습니다(비우고 채운다). */
        [[nodiscard]] static bool validate( const AssetTypeDesc& type, string_view assetID, vector<string>& outListWarning );
        /**
         * @brief 읽기 @p load 를 돌리고 그 답을 돌려줍니다. 그동안 이 호출의 로더가 남긴 경고 · 오류 줄을 @p outListWarning 에 담습니다(비우고 채운다).
         * @details 저장하지 않은 글을 런타임 로더로 읽어 보는 도메인 편집 모델(`CatalogDomainEditModel`)이 거절 이유를 상태 줄에 보이려고 쓴다.
         */
        [[nodiscard]] static bool validateWithLoader( const Delegate<bool()>& load, vector<string>& outListWarning );
    };
} // namespace sw::editor
