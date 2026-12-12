/**
 * @file AttributeName.h
 * @brief 어트리뷰트 선언 표(`AttributeRegistry`)에 선언된 어트리뷰트 하나입니다. 값 형식은 선언된 이름의 공용 바탕(`DeclaredName`)이다.
 * @details 데이터가 어트리뷰트를 이름으로 가리키는 칸(지역 식 `zoneAttribute(Target, FireResist)` 의 인자)은 이 형식으로 둔다.
 *          직렬화 처리기가 `AttributeRegistry::resolve` 로 풀어 선언되지 않은 이름은 로드 오류다(`FlagName` 과 같은 규칙).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/DeclaredName.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    class AttributeRegistry;

    /**
     * @class AttributeName
     * @brief 선언된 어트리뷰트 하나입니다. 기본값은 빈 이름이고, 값은 `AttributeRegistry` 만 만듭니다.
     */
    class SW_API AttributeName : public DeclaredName<AttributeRegistry>
    {
    public:
        /** @brief 리플렉션 형식 이름입니다(직렬화 처리기가 이 이름으로 등록된다). */
        static constexpr const utf8* kTypeName = "AttributeName";

        AttributeName() = default;

        /** @brief 어트리뷰트 세트가 찾는 이름입니다(`AbilitySystemComponent::getAttributeValue`). 빈 이름이면 빈 이름이다. */
        const hashed_string& getName() const { return _name; }

    private:
        friend struct DeclaredNameAccess; ///< 값은 선언 표(`DeclaredNameRegistry`)만 짓는다

        AttributeName( uint64 id, const utf8* pString )
            : DeclaredName{ id, pString }
            , _name{ pString }
        {
        }

    private:
        hashed_string _name{}; ///< 표 철자의 이름. 식을 평가할 때마다 다시 인턴하지 않게 값을 지을 때 한 번 만든다
    };
} // namespace sw
