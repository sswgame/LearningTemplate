#include "pch.h"

#include "Core/String/Name/TagID.h"

#include "Core/String/Name/hashed_string.h"

namespace sw
{
    const utf8* TagID::getString() const
    {
        if ( _pString != nullptr )
            return _pString;
        return HashedStringPool::findTagName( _id );
    }

    TagID TagID::request( string_view str )
    {
        // intern 의 같음이 대소문자를 무시하므로 `Player` 와 `player` 는 같은 이름이다(글자는 철자마다 따로). ID 도 같은 규칙이라(`computeID`)
        // 둘은 같은 태그가 된다.
        const hashed_string hashedName{ str };
        const uint64        tagID = computeID( str.data(), str.size() );

        HashedStringPool::registerTagName( tagID, hashedName );
        return TagID{ tagID, hashedName.c_str() };
    }
} // namespace sw
