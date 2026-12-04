/**
 * @file EditorNaming.h
 * @brief 에디터가 새로 만드는 이름(레이어 · 마스크 · 파라미터 · 표 행 · 복사본)을 겹치지 않게 고르는 한 길입니다.
 * @details 언리얼 `MakeUniqueObjectName` 처럼 바탕 이름이 비어 있으면 그대로 쓰고, 쓰였으면 2 부터 번호를 붙인다(`Layer` → `Layer2`, `new` → `new_2`).
 *          쓰였는지는 부르는 쪽이 자기 목록으로 답한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/StringUtil.h"

namespace sw::editor
{
    struct EditorNaming
    {
        /**
         * @brief @p base 가 쓰이지 않았으면 @p base, 쓰였으면 `<base><separator>2`, `<base><separator>3` … 가운데 처음 비는 이름입니다.
         * @param isTaken `bool( string_view )` — 그 이름이 이미 있으면 true 다.
         */
        template <typename TIsTaken>
        [[nodiscard]] static string makeUnique( string_view base, string_view separator, const TIsTaken& isTaken )
        {
            string candidate{ base };
            for ( uint64 suffix = 2; isTaken( string_view{ candidate } ); ++suffix )
            {
                candidate = string{ base };
                candidate += separator;
                candidate += to_string( suffix );
            }
            return candidate;
        }
    };
} // namespace sw::editor
