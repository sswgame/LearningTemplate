#include "pch.h"

#include "Core/Encoding/Base64Util.h"

#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"

namespace sw
{
    namespace
    {
        struct Base64UtilInternal
        {
            static constexpr uint32 kSixBitMask = 0x3Fu; ///< Base64 글자 하나가 싣는 6 비트

            static constexpr utf8  kStandardAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            static constexpr utf8  kURLAlphabet[]      = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
            static constexpr int32 kInvalidDigit       = constant::invalid_index::kInt32;

            static constexpr int32 kFirstLowerDigit   = 26;
            static constexpr int32 kFirstDecimalDigit = 52;
            static constexpr int32 kFirstSymbolDigit  = 62; ///< 두 글자표가 갈리는 끝 두 칸 가운데 앞
            static constexpr int32 kSecondSymbolDigit = 63;

            static const utf8* getAlphabet( Base64Alphabet alphabet ) { return alphabet == Base64Alphabet::Standard ? kStandardAlphabet : kURLAlphabet; }

            static string encode( const uint8* pData, size_t size, const utf8* pAlphabet, bool bPad )
            {
                string text;
                text.reserve( ( size + 2 ) / 3 * 4 );
                uint32 buffer           = 0;
                int32  bufferedBitCount = 0;
                for ( size_t index = 0; index < size; ++index )
                {
                    buffer = ( buffer << 8 ) | pData[index];
                    bufferedBitCount += 8;
                    while ( bufferedBitCount >= 6 )
                    {
                        bufferedBitCount -= 6;
                        text.push_back( pAlphabet[( buffer >> bufferedBitCount ) & kSixBitMask] );
                    }
                }
                if ( bufferedBitCount > 0 )
                    text.push_back( pAlphabet[( buffer << ( 6 - bufferedBitCount ) ) & kSixBitMask] );
                while ( bPad && text.size() % 4 != 0 )
                {
                    text.push_back( '=' );
                }
                return text;
            }

            // 두 글자표는 앞 62 글자가 같아 범위 계산으로 찾고 끝 두 글자만 글자표를 본다(글자마다 64 번 훑지 않는다).
            static int32 findDigit( utf8 character, const utf8* pAlphabet )
            {
                if ( CharUtil::isUpper( character ) )
                    return character - 'A';
                if ( CharUtil::isLower( character ) )
                    return character - 'a' + kFirstLowerDigit;
                if ( CharUtil::isDigit( character ) )
                    return character - '0' + kFirstDecimalDigit;
                if ( character == pAlphabet[kFirstSymbolDigit] )
                    return kFirstSymbolDigit;
                return character == pAlphabet[kSecondSymbolDigit] ? kSecondSymbolDigit : kInvalidDigit;
            }

            static bool decode( string_view text, const utf8* pAlphabet, vector<uint8>& outBytes )
            {
                outBytes.clear();
                // 채움은 두 글자까지이고, 있으면 채운 길이가 4 의 배수다(RFC 4648 3.3). 개수를 묻지 않으면 `QQ==` 와 `QQ=====` 가 같은 바이트로 풀려
                // 한 바이트 열에 글이 여럿이 된다(서명 · 캐시 키의 변조 틈).
                const size_t paddedSize   = text.size();
                size_t       paddingCount = 0;
                while ( text.empty() == false && text.back() == '=' )
                {
                    text.remove_suffix( 1 );
                    ++paddingCount;
                }
                const bool bPaddedToWrongSize = paddingCount > 0 && paddedSize % 4 != 0;
                if ( paddingCount > 2 || bPaddedToWrongSize )
                    return false;
                if ( text.size() % 4 == 1 )
                    return false; // 6 비트 하나로는 바이트가 되지 않는다
                outBytes.reserve( text.size() * 3 / 4 );
                uint32 buffer           = 0;
                int32  bufferedBitCount = 0;
                for ( const utf8 character : text )
                {
                    const int32 digit = findDigit( character, pAlphabet );
                    if ( digit == kInvalidDigit )
                        return false;
                    buffer = ( buffer << 6 ) | static_cast<uint32>( digit );
                    bufferedBitCount += 6;
                    if ( bufferedBitCount >= 8 )
                    {
                        bufferedBitCount -= 8;
                        outBytes.push_back( static_cast<uint8>( ( buffer >> bufferedBitCount ) & 0xFFu ) );
                    }
                }
                const uint32 leftoverMask = ( 1u << bufferedBitCount ) - 1u;
                return ( buffer & leftoverMask ) == 0; // 끝에 남는 비트는 0 이어야 한다. 그래야 한 바이트 열에 글이 하나뿐이라 변조를 막는다
            }
        };
    } // namespace

    string Base64Util::encode( const uint8* pData, size_t size, Base64Alphabet alphabet )
    {
        const bool bPad = alphabet == Base64Alphabet::Standard;
        return Base64UtilInternal::encode( pData, size, Base64UtilInternal::getAlphabet( alphabet ), bPad );
    }

    bool Base64Util::decode( string_view text, vector<uint8>& outBytes, Base64Alphabet alphabet )
    {
        return Base64UtilInternal::decode( text, Base64UtilInternal::getAlphabet( alphabet ), outBytes );
    }
} // namespace sw
