/**
 * @file CollectibleLog.h
 * @brief 숨은 수집품(아스트로 봇의 퍼즐 조각 · 라스트 오브 어스의 편지)을 찾은 목록입니다. 같은 것은 한 번만 세고, 저장에 싣습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class CollectibleLog @brief 찾은 수집품 id 목록(찾은 차례)입니다. */
    REFLECT()
    class SW_GAME_API CollectibleLog
    {
    public:
        REFLECT_BODY();

        /** @brief 처음 찾은 것이면 적고 true 입니다. 빈 id 는 적지 않습니다. */
        [[nodiscard]] bool add( const hashed_string& id );
        bool               contains( const hashed_string& id ) const;
        uint32             getCount() const { return static_cast<uint32>( _foundList.size() ); }

    private:
        PROPERTY()
        vector<hashed_string> _foundList{};
    };
} // namespace sw
