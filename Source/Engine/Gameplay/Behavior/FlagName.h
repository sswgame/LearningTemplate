/**
 * @file FlagName.h
 * @brief 플래그 선언 표(`FlagRegistry`)에 선언된 게임 플래그 하나입니다. 값 형식은 선언된 이름의 공용 바탕(`DeclaredName`)이다.
 * @details 데이터의 플래그 이름 칸(카탈로그 · 컴포넌트 · 동작 인자)은 이 형식으로 둔다. 직렬화 처리기가 `FlagRegistry::resolve` 로 풀어 선언되지 않은 이름은 로드 오류다.
 *          상태 칸(`PROPERTY( RuntimeState )` · `io.value`)도 이 형식으로 둔다 — 상태 코덱(`StateIO::value( FlagName& )`)이 표 철자로 싣고 읽을 때 표에서 다시 찾는다(`TagID` 와 같은 규칙).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/DeclaredName.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    class FlagRegistry;

    /**
     * @class FlagName
     * @brief 선언된 게임 플래그 하나입니다. 기본값은 빈 이름이고, 값은 `FlagRegistry` 만 만듭니다.
     */
    class SW_API FlagName : public DeclaredName<FlagRegistry>
    {
    public:
        /** @brief 리플렉션 형식 이름입니다(직렬화 처리기가 이 이름으로 등록된다). */
        static constexpr const utf8* kTypeName = "FlagName";

        constexpr FlagName() = default;

        /** @brief 표 철자입니다. 빈 이름이면 빈 이름이다(`GameFlags` 의 세이브 글 · 로그). */
        [[nodiscard]] hashed_string getName() const { return isValid() ? hashed_string( getString() ) : hashed_string{}; }

    private:
        friend struct DeclaredNameAccess; ///< 값은 선언 표(`DeclaredNameRegistry`)만 짓는다

        constexpr FlagName( uint64 id, const utf8* pString )
            : DeclaredName{ id, pString }
        {
        }
    };
} // namespace sw
