/**
 * @file EditorNaming.h
 * @brief 에디터가 새로 만드는 이름(레이어 · 마스크 · 파라미터 · 표 행 · 복사본)을 겹치지 않게 고르는 한 길입니다.
 * @details 언리얼 `MakeUniqueObjectName` 처럼 바탕 이름이 비어 있으면 그대로 쓰고, 쓰였으면 2 부터 번호를 붙인다(`Layer` → `Layer2`, `new` → `new_2`).
 *          쓰였는지는 부르는 쪽이 자기 목록으로 답한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"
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
            if ( isTaken( base ) == false )
                return string{ base };
            return makeNumbered( base, separator, 2, isTaken );
        }
        /**
         * @brief 번호를 늘 붙이는 이름입니다. `<base><separator><firstNumber>` 부터 올리며 처음 비는 것을 돌려줍니다(머티리얼 노드 `Multiply1`).
         * @details 후보는 힙 글로 만든다. 고정 버퍼에서 자르면 긴 밑 이름의 번호가 잘림 표지 뒤로 밀려 후보가 늘 같아지고 찾기가 끝나지 않는다.
         */
        template <typename TIsTaken>
        [[nodiscard]] static string makeNumbered( string_view base, string_view separator, uint64 firstNumber, const TIsTaken& isTaken )
        {
            string candidate;
            for ( uint64 suffix = firstNumber;; ++suffix )
            {
                candidate = string{ base };
                candidate += separator;
                candidate += to_string( suffix );
                if ( isTaken( string_view{ candidate } ) == false )
                    return candidate;
            }
        }

        /**
         * @brief 이름이 `hashed_string` 인 목록의 `makeUnique` 입니다. @p isTakenName 은 `bool( const hashed_string& )` 이고 이름 풀에 이미 있는 후보만 받는다.
         * @details 후보마다 `hashed_string` 을 만들면 버린 후보까지 풀에 영원히 남는다(풀은 지우지 않는다). 풀에 없는 글은 어떤 이름도 아니라 묻지 않는다.
         */
        template <typename TIsTakenName>
        [[nodiscard]] static hashed_string makeUniqueInterned( string_view base, string_view separator, const TIsTakenName& isTakenName )
        {
            return hashed_string( string_view{ makeUnique( base, separator, makeInternedTest( isTakenName ) ) } );
        }
        /** @brief 이름이 `hashed_string` 인 목록의 `makeNumbered` 입니다. @p isTakenName 은 `makeUniqueInterned` 와 같다. */
        template <typename TIsTakenName>
        [[nodiscard]] static hashed_string makeNumberedInterned( string_view base, string_view separator, uint64 firstNumber, const TIsTakenName& isTakenName )
        {
            return hashed_string( string_view{ makeNumbered( base, separator, firstNumber, makeInternedTest( isTakenName ) ) } );
        }

    private:
        template <typename TIsTakenName>
        static auto makeInternedTest( const TIsTakenName& isTakenName )
        {
            return [&isTakenName]( string_view candidate )
            {
                const hashed_string interned = hashed_string::findInterned( candidate );
                return interned.empty() == false && isTakenName( interned );
            };
        }
    };
} // namespace sw::editor
