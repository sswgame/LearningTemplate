#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Core/Container/vector.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Serialization/BitWriter.h"

namespace sw
{
    void ServiceKeyUtil::appendHex64( string& outKey, uint64 value )
    {
        HexUtil::appendUint64( outKey, value, static_cast<uint32>( kHexWidth ) );
    }

    namespace
    {
        struct ServiceKeyUtilInternal
        {
            [[nodiscard]] static bool parseHexFixed( string_view text, int32 width, uint64& outValue )
            {
                if ( text.size() != static_cast<size_t>( width ) )
                    return false;
                uint64 value = 0;
                for ( const utf8 ch : text )
                {
                    uint32 digit = 0;
                    // 키는 소문자 하나로 정한다. 대문자를 받으면 같은 값이 두 키가 된다.
                    const bool bUpperHex = 'A' <= ch && ch <= 'F';
                    if ( bUpperHex || CharUtil::tryParseHexDigit( ch, digit ) == false )
                        return false;
                    value = ( value << 4 ) | digit;
                }
                outValue = value;
                return true;
            }
        };
    } // namespace

    bool ServiceKeyUtil::parseHex64( string_view text, uint64& outValue )
    {
        return ServiceKeyUtilInternal::parseHexFixed( text, kHexWidth, outValue );
    }

    void ServiceKeyUtil::appendHex32( string& outKey, uint32 value )
    {
        HexUtil::appendUint64( outKey, value, static_cast<uint32>( kHex32Width ) );
    }

    bool ServiceKeyUtil::parseHex32( string_view text, uint32& outValue )
    {
        uint64 value = 0;
        if ( ServiceKeyUtilInternal::parseHexFixed( text, kHex32Width, value ) == false )
            return false;
        outValue = static_cast<uint32>( value );
        return true;
    }

    string ServiceKeyUtil::makeHex64( uint64 value )
    {
        string key;
        key.reserve( kHexWidth );
        appendHex64( key, value );
        return key;
    }

    string ServiceKeyUtil::makePrefixUpperBound( string_view prefix )
    {
        static constexpr utf8 kAboveASCII = static_cast<utf8>( 0x7F ); // ASCII 키 글자 모두보다 크다(DEL)
        string                upperKey{ prefix };
        upperKey.push_back( kAboveASCII );
        return upperKey;
    }

    void ServiceKeyUtil::writeString( BitWriter& outWriter, string_view text )
    {
        outWriter.writeBlob( reinterpret_cast<const uint8*>( text.data() ), static_cast<int32>( text.size() ) );
    }

    bool ServiceKeyUtil::readString( BitReader& reader, int32 maxSize, string& outText )
    {
        vector<uint8> bytes;
        if ( reader.readBlob( bytes, maxSize ) == false )
            return false;
        outText.assign( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
        return true;
    }
} // namespace sw
