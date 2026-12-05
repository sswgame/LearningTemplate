/**
 * @file TagID.h
 * @brief 등록 표(`TagRegistry`)에 선언된 태그 하나의 식별자입니다(이름 해시 + 이름 글자).
 *
 * @details 비교는 해시 하나로 끝납니다. 이름에서 태그를 만드는 길은 `TagRegistry::find` · `resolve` · `requireNative` 뿐이고, 표에 선언되지 않은 이름은 태그가 되지 못한다.
 *          그래서 오타(`Ammo.Arow`)는 빈 태그로 조용히 읽히지 않고 로드 오류가 된다(언리얼 `FGameplayTag::RequestGameplayTag( name, bErrorIfNotFound )` 와 같은 길).
 *
 * @note 이 타입이 Core 에 있는 이유: 쓰는 것이 Core 기능뿐이고, 직렬화기가 TagID 의 기본 핸들러를 등록하려고 Object 를
 *       include 하면 Reflection · Serialization · Config 가 Engine 코어의 강결합 덩어리에 묶입니다. 리플렉션이 필요한 태그
 *       집합과 질의는 `Engine` 쪽 `Object/Component/TagSystem.h` 에 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    /**
     * @struct TagID
     * @brief 선언된 태그 하나입니다. 기본값은 빈 태그이고, 값은 `TagRegistry` 만 만듭니다.
     */
    struct SW_API TagID
    {
        uint64      _id{ 0 };
        const utf8* _pString{ nullptr }; ///< 등록 표가 든 태그 이름(전체 이름, `Ammo.Arrow`)

        /** @brief 빈 태그입니다. */
        constexpr TagID() = default;

        constexpr bool operator==( const TagID& other ) const { return _id == other._id; }
        constexpr bool operator!=( const TagID& other ) const { return _id != other._id; }
        /** @brief ID 오름차순으로 비교합니다. */
        constexpr bool operator<( const TagID& other ) const { return _id < other._id; }

        constexpr bool isValid() const { return _id != 0; }

        /** @brief 태그의 전체 이름입니다. 빈 태그면 nullptr 입니다. */
        const utf8* getString() const { return _pString; }

        /** @brief @p parentTag 가 자신이거나 등록 표의 부모 사슬에 있으면 true 입니다. 판정은 이름 글자가 아니라 표의 부모 링크로 한다. */
        bool isSubtagOf( const TagID& parentTag ) const;

    private:
        friend class TagRegistry; ///< 이름 → 태그는 등록 표의 조회 하나로만 만든다. 테스트도 표에 선언해 받는다(`Test/Framework/TestTags.h`)

        constexpr TagID( uint64 id, const utf8* pString )
            : _id{ id }
            , _pString{ pString }
        {
        }
    };

    /** @brief 태그를 찾을 때 계층을 어떻게 볼지입니다(`hasTag`). 언리얼 `HasTag` · `HasTagExact` 를 인자 하나로 고른다. */
    enum class TagMatch : uint8
    {
        Hierarchy, ///< 찾는 태그이거나 그 하위 태그면 맞다(`Faction` 이 `Faction.Player` 를 찾는다)
        Exact,     ///< 같은 ID 만 맞다
    };
    static_assert( static_cast<uint8>( TagMatch::Hierarchy ) == 0, "GameObject::hasTag defaults to TagMatch{} (it only sees a forward declaration)" );
} // namespace sw
