/**
 * @file AudioEventPresetText.h
 * @brief 오디오 이벤트 라이브러리 글에서 이벤트 프리셋(`_parentEvent`)을 펼치고 차이로 되돌립니다. 글을 받아 글을 돌려주는 가공 코드라 값은 읽지 않는다(값은 `AudioEventLibrary` 가 펼친 글을 칸으로 읽는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"

namespace sw
{
    /**
     * @struct AudioEventPresetText
     * @brief 이벤트 프리셋의 글 펼치기(`flatten`)와 차이 쓰기(`writeDeltas`)입니다.
     */
    struct AudioEventPresetText
    {
        /**
         * @brief `_parentEvent` 가 있는 이벤트를 펼칩니다. 없으면 @p outText 가 비고 글 검색 한 번으로 끝납니다.
         * @details 부모가 같은 글 안에 있어 쿠킹본에서도 그대로 돈다 — 쿠커가 펼치는 것은 파일 `_base` 까지다.
         * @return 없는 부모 · 순환이면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool flatten( string_view text, string_view sourceName, string& outText );
        /**
         * @brief `flatten` 의 반대입니다. 펼친 라이브러리 글에서 `_parentEvent` 가 있는 이벤트를 그 부모 이벤트(펼친 값)와 다른 칸만 남긴 원소로 바꿉니다.
         * @param fullText 모든 칸을 쓴 라이브러리 글입니다. 차이는 여기서 구한다(기본값으로 되돌린 칸도 부모와 다른 칸이다).
         * @param fileText 같은 라이브러리의 파일 모양 글입니다(기본값과 같은 칸을 뺄 수 있다). 부모가 없는 이벤트와 나머지는 이 글 그대로 나간다.
         * @return 부모 이벤트가 글에 없으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool writeDeltas( string_view fullText, string_view fileText, string& outText );
    };
} // namespace sw
