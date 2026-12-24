/**
 * @file ItemOptionDef.h
 * @brief 장비 부옵션입니다. 아이템 정의의 `<Option>` 줄에서 굴려 개체(`InventorySlot`)에 붙고, 옵션 id 가 곧 능력치 이름입니다.
 * @details shortcut: 굴림은 결정적 규칙일 뿐이라 온라인 게임은 서버가 가방을 들고 굴려야 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DeterministicRandom32;

    /** @brief 굴려 붙은 부옵션 하나입니다. */
    REFLECT()
    struct SW_GAME_API RolledOption
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        int32 _value{ 0 };

        bool operator==( const RolledOption& other ) const { return _id == other._id && _value == other._value; }
    };
} // namespace sw

namespace sw
{
    /** @brief 장비 부옵션 하나의 범위와 가중치, 그리고 재설정입니다. */
    REFLECT()
    struct SW_GAME_API ItemOptionDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Min = 1 )
        int32 _weight{ 1 };
        PROPERTY()
        int32 _min{ 1 };
        PROPERTY()
        int32 _max{ 1 };

        /** @brief 첫 줄에 @p id 가 붙을 확률(0..1)입니다. 게임이 재설정 창에 보여 줍니다. */
        static float32 computeChance( const vector<ItemOptionDef>& listDef, const hashed_string& id );
        /**
         * @brief 앞의 @p lockedCount 줄은 두고 나머지를 다시 굴려 @p count 줄로 만듭니다. 한 장비에 같은 옵션은 두 번 붙지 않습니다.
         */
        static void reroll( const vector<ItemOptionDef>& listDef, int32 count, int32 lockedCount, DeterministicRandom32& random, vector<RolledOption>& inoutList );
    };
} // namespace sw
