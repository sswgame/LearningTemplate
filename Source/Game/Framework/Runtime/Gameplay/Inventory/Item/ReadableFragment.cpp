#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ReadableFragment.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, Readable, ItemFragmentRegistration::of<ReadableFragment>() );

    string ReadableFragment::makeVisibleText( int32 level ) const
    {
        if ( canRead( level ) )
            return _text;
        const string_view text = _text;
        string            result;
        size_t            wordStart = 0; // 뒤집힌 낱말이 붙기 시작하는 자리
        size_t            offset    = 0;
        while ( offset < text.size() )
        {
            const size_t begin     = offset;
            uint32       codepoint = 0;
            (void)StringUtil::tryDecodeUTF8( text, offset, codepoint ); // 깨진 바이트도 읽은 길이만큼 그대로 옮긴다
            if ( codepoint == ' ' )
            {
                result += ' ';
                wordStart = result.size();
                continue;
            }
            result.insert( wordStart, string( text.substr( begin, offset - begin ) ) );
        }
        return result;
    }
} // namespace sw
