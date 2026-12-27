/**
 * @file ReadableFragment.h
 * @brief 글을 배워야 읽는 책 · 쪽지의 아이템 조각입니다(킹덤 컴의 문맹). 글 수준이 모자라면 글자가 뒤섞여 보입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `<Item id="herbal_tome"><Readable level="2" text="..." recipe="brew_healing"/></Item>` 조각입니다. */
    REFLECT()
    struct SW_GAME_API ReadableFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "Readable";

        PROPERTY( Name = "level", Min = 0 )
        int32 _requiredLevel{ 1 };
        PROPERTY( Required )
        string _text{};
        PROPERTY( Name = "recipe" )
        hashed_string _recipeID{}; ///< 읽어 내면 배우는 조합법(없으면 빈 이름)

        bool canRead( int32 level ) const { return level >= _requiredLevel; }
        /** @brief 글 수준 @p level 인 사람에게 보이는 글입니다. 모자라면 낱말마다 글자 순서를 뒤집습니다(같은 입력이면 늘 같은 글). */
        string makeVisibleText( int32 level ) const;
    };
} // namespace sw
