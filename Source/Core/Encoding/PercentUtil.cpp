#include "pch.h"

#include "Core/Encoding/PercentUtil.h"

#include "Core/Container/SecretBuffer.h"

namespace sw
{
    namespace
    {
        struct PercentUtilInternal
        {
            /** @brief `%XX` 한 덩이의 글자 수입니다. */
            static constexpr size_t kEscapeSize = 3;

            /** @brief 글자마다 @p appendRun 에 그대로 둘 글 또는 `%XX` 세 글자를 넘깁니다. `string` · `SecretBuffer` 가 같은 규칙을 쓴다. */
            template <typename TAppend>
            static void forEachEncoded( string_view text, PercentUtil::KeepPredicate isKept, TAppend&& appendRun )
            {
                for ( const utf8 ch : text )
                {
                    if ( isKept( ch ) )
                    {
                        appendRun( &ch, 1 );
                        continue;
                    }
                    utf8 arrEscape[kEscapeSize] = { '%' };
                    CharUtil::writeHexDigits( arrEscape + 1, static_cast<uint8>( ch ), 2, HexCase::Upper );
                    appendRun( arrEscape, kEscapeSize );
                }
            }
        };
    } // namespace

    void PercentUtil::appendEncoded( string& inoutText, string_view text, KeepPredicate isKept )
    {
        inoutText.reserve( inoutText.size() + text.size() );
        PercentUtilInternal::forEachEncoded( text, isKept, [&inoutText]( const utf8* pRun, size_t size )
        { inoutText.append( pRun, size ); } );
    }

    void PercentUtil::appendEncoded( SecretBuffer& inoutBytes, string_view text, KeepPredicate isKept )
    {
        PercentUtilInternal::forEachEncoded( text, isKept, [&inoutBytes]( const utf8* pRun, size_t size )
        { inoutBytes.append( pRun, size ); } );
    }

    string PercentUtil::encode( string_view text, KeepPredicate isKept )
    {
        string encoded;
        appendEncoded( encoded, text, isKept );
        return encoded;
    }

    bool PercentUtil::decode( string_view text, string& outText, PercentPlus plus )
    {
        outText.clear();
        outText.reserve( text.size() );
        for ( size_t index = 0; index < text.size(); ++index )
        {
            const utf8 ch = text[index];
            if ( ch == '+' && plus == PercentPlus::Space )
            {
                outText.push_back( ' ' );
                continue;
            }
            if ( ch != '%' )
            {
                outText.push_back( ch );
                continue;
            }
            uint8 byte = 0;
            if ( CharUtil::tryParseHexBytes( text.substr( index + 1, 2 ), &byte, 1 ) == false )
            {
                outText.clear();
                return false;
            }
            outText.push_back( static_cast<utf8>( byte ) );
            index += 2;
        }
        return true;
    }
} // namespace sw
