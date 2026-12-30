/**
 * @file TagID.h
 * @brief 등록 표(`TagRegistry`)에 선언된 태그 하나의 식별자입니다. 값 형식은 선언된 이름의 공용 바탕(`DeclaredName`)이고, 태그만의 것은 계층 판정이다.
 *
 * @details 이름에서 태그를 만드는 길은 `TagRegistry::find` · `resolve` · `requireNative` 뿐이다
 *          (언리얼 `FGameplayTag::RequestGameplayTag( name, bErrorIfNotFound )` 와 같은 길).
 *
 * @note 이 타입이 Core 에 있는 이유: 쓰는 것이 Core 기능뿐이고, 직렬화기가 TagID 의 기본 핸들러를 등록하려고 Object 를
 *       include 하면 Reflection · Serialization · Config 가 Engine 코어의 강결합 덩어리에 묶입니다. 리플렉션이 필요한 태그
 *       집합과 질의는 `Engine` 쪽 `Object/Component/TagContainer.h` 에 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/DeclaredName.h"

namespace sw
{
    class TagRegistry;

    /**
     * @struct TagID
     * @brief 선언된 태그 하나입니다(`getString` 은 전체 이름 `Ammo.Arrow`). 기본값은 빈 태그이고, 값은 `TagRegistry` 만 만듭니다.
     */
    struct SW_API TagID : DeclaredName<TagID, TagRegistry>
    {
        static constexpr const utf8* kTypeName   = "TagID";               ///< 선언 표를 가르는 종류 이름(`DeclaredNameRegistry`)
        static constexpr const utf8* kDeclaredIn = "태그 표(*.tags.xml)"; ///< 선언하는 곳(선언되지 않은 이름의 오류 로그)

        constexpr TagID() = default;

        /** @brief @p parentTag 가 자신이거나 등록 표의 부모 사슬에 있으면 true 입니다. 판정은 이름 글자가 아니라 표의 부모 링크로 한다. */
        bool isSubtagOf( const TagID& parentTag ) const;

    private:
        friend Access; ///< 값은 선언 표(`DeclaredNameRegistry`)만 짓는다. 테스트도 표에 선언해 받는다(`Test/Framework/TestTags.h`)

        constexpr TagID( uint64 id, const utf8* pString )
            : DeclaredName{ id, pString }
        {
        }
    };

    /** @brief 태그를 찾을 때 계층을 어떻게 볼지입니다(`TagContainer::hasTag`). 언리얼 `HasTag` · `HasTagExact` 를 인자 하나로 고른다. */
    enum class TagMatch : uint8
    {
        Hierarchy, ///< 찾는 태그이거나 그 하위 태그면 맞다(`Faction` 이 `Faction.Player` 를 찾는다)
        Exact,     ///< 같은 ID 만 맞다
    };
} // namespace sw
