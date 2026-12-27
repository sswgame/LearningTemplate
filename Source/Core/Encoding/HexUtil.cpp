#include "pch.h"

#include "Core/Encoding/HexUtil.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    void HexUtil::appendBytes( string& inoutText, const uint8* pData, size_t size, HexCase hexCase )
    {
        const size_t begin = inoutText.size();
        inoutText.resize( begin + size * 2 );
        for ( size_t index = 0; index < size; ++index )
        {
            CharUtil::writeHexDigits( inoutText.data() + begin + index * 2, pData[index], 2, hexCase );
        }
    }

    string HexUtil::encodeBytes( const uint8* pData, size_t size, HexCase hexCase )
    {
        string text;
        appendBytes( text, pData, size, hexCase );
        return text;
    }

    void HexUtil::appendUint64( string& inoutText, uint64 value, uint32 digitCount, HexCase hexCase )
    {
        SW_ASSERT( 1 <= digitCount && digitCount <= kUint64HexDigits );
        const size_t begin = inoutText.size();
        inoutText.resize( begin + digitCount );
        CharUtil::writeHexDigits( inoutText.data() + begin, value, digitCount, hexCase );
    }

    string HexUtil::encodeUint64( uint64 value )
    {
        string text;
        appendUint64( text, value );
        return text;
    }

    void HexUtil::appendUint64Minimal( string& inoutText, uint64 value, uint32 minDigits, HexCase hexCase )
    {
        uint32 digitCount = 1;
        for ( uint64 rest = value >> 4; rest != 0; rest >>= 4 )
        {
            ++digitCount;
        }
        if ( digitCount < minDigits )
            digitCount = MathUtil::min( minDigits, kUint64HexDigits );
        appendUint64( inoutText, value, digitCount, hexCase );
    }

    bool HexUtil::decodeBytes( string_view text, vector<uint8>& outBytes )
    {
        outBytes.clear();
        if ( text.size() % 2 != 0 )
            return false;
        outBytes.resize( text.size() / 2 );
        if ( CharUtil::tryParseHexBytes( text, outBytes.data(), static_cast<uint32>( outBytes.size() ) ) == false )
        {
            outBytes.clear();
            return false;
        }
        return true;
    }
} // namespace sw
