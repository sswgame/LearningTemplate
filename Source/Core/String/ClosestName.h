/**
 * @file ClosestName.h
 * @brief 모르는 이름의 오류 글에 덧붙일 "가장 비슷한 이름" 을 고릅니다. 값은 고치지 않습니다(언리얼 `Did you mean` 로그, clang 오타 교정의 오류 글 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    /**
     * @struct ClosestName
     * @brief 모르는 이름 하나에 후보를 차례로 넣으면 편집 거리가 가장 작은 것을 쥡니다. 오류 길에서만 씁니다.
     * @details 거리는 넣기 · 빼기 · 바꾸기 · 이웃 두 글자 뒤바꾸기를 1 로 세고 ASCII 대소문자를 가리지 않습니다. 이름 길이의 1/3(올림)보다 먼 후보는 버립니다(clang 오타 교정의 한도).
     *          거리가 같으면 바이트 차례가 앞선 후보라 후보를 넣는 차례(해시 표 순회)에 결과가 갈리지 않습니다.
     */
    struct SW_API ClosestName
    {
    public:
        /** @brief @p unknownName 은 이 객체보다 오래 살아야 합니다. */
        explicit ClosestName( string_view unknownName );

        /** @brief 후보 하나를 봅니다. 글은 복사하므로 임시 문자열을 넘겨도 됩니다. */
        void consider( string_view candidate );

        /** @brief 오류 글 끝에 붙일 글(` - 비슷한 이름: 'x'`)입니다. 비슷한 후보가 없으면 빈 글입니다. */
        [[nodiscard]] string makeHint() const;

        /** @brief 후보 목록 @p listCandidate(글로 바뀌는 원소)에서 고른 `makeHint` 입니다. */
        template <typename TRange>
        [[nodiscard]] static string makeHintFrom( string_view unknownName, const TRange& listCandidate )
        {
            ClosestName closest( unknownName );
            for ( const auto& candidate : listCandidate )
            {
                closest.consider( candidate );
            }
            return closest.makeHint();
        }

    private:
        string_view _unknownName;
        string      _best;         ///< 지금까지 가장 가까운 후보(없으면 빈 글)
        size_t      _bestDistance; ///< 받아들일 수 있는 가장 먼 거리에서 시작해 줄어든다
    };
} // namespace sw
