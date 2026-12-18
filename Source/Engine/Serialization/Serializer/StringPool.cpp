#include "pch.h"

#include "Engine/Serialization/Serializer/StringPool.h"

#include "Core/Serialization/ByteReader.h"
#include "Core/Serialization/VarIntUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"

namespace sw
{
    StringPool::StringPool()
        : _listString{}
        , _mapStringToID{}
    {
        initializePredefined();
    }

    void StringPool::initializePredefined()
    {
        _listString.clear();
        _mapStringToID.clear();
        _listString.reserve( kPredefinedCount + 32 );
        _mapStringToID.reserve( kPredefinedCount + 32 );

#define REGISTER_NAME( name )                                                                            \
    {                                                                                                    \
        const string stringKey = #name;                                                                  \
        _listString.push_back( stringKey );                                                              \
        _mapStringToID.emplace( stringKey, static_cast<uint32>( PredefinedNameType::NameType_##name ) ); \
    }
#include "Core/Predefined/PredefinedNameType.xxx"
#undef REGISTER_NAME
    }

    uint32 StringPool::internString( string_view str )
    {
        const hashed_string hashed( str );
        const uint32        keyIndex = hashed.getIndex();
        if ( keyIndex < kPredefinedCount )
            return keyIndex;

        const string key( str );
        const auto   it = _mapStringToID.find( key );
        if ( it != _mapStringToID.end() )
            return it->second;

        const uint32 newID = static_cast<uint32>( _listString.size() );
        _listString.push_back( key );
        _mapStringToID.emplace( _listString.back(), newID );
        return newID;
    }

    string_view StringPool::getString( uint32 index ) const
    {
        if ( index >= _listString.size() )
            return {};
        return _listString[index];
    }

    void StringPool::clear()
    {
        initializePredefined();
    }

    void StringPool::save( Archive& outArchive ) const
    {
        const size_t dynamicCount = getDynamicCount();
        outArchive.writeVarUint( static_cast<uint64>( dynamicCount ) );
        for ( size_t index = kPredefinedCount; index < _listString.size(); ++index )
        {
            outArchive.writeString( _listString[index] );
        }
    }

    bool StringPool::load( Archive& inArchive )
    {
        initializePredefined();
        uint64 dynamicCount = 0;
        dynamicCount        = inArchive.readVarUint();
        if ( inArchive.isError() || dynamicCount > kMaxDynamicStrings )
            return false;

        _listString.reserve( kPredefinedCount + static_cast<size_t>( dynamicCount ) );
        _mapStringToID.reserve( kPredefinedCount + static_cast<size_t>( dynamicCount ) );

        for ( uint64 stringIndex = 0; stringIndex < dynamicCount; ++stringIndex )
        {
            string str;
            str = inArchive.readString();
            if ( inArchive.isError() )
                return false;
            const uint32 stringID = static_cast<uint32>( _listString.size() );
            _listString.push_back( std::move( str ) );
            _mapStringToID.emplace( _listString.back(), stringID );
        }
        return true;
    }

    void StringPool::save( vector<uint8>& outBytes ) const
    {
        ByteWriter   writer( outBytes );
        const size_t dynamicCount = getDynamicCount();
        writer.writeVarUint( static_cast<uint64>( dynamicCount ) );
        for ( size_t index = kPredefinedCount; index < _listString.size(); ++index )
        {
            writer.writeString( _listString[index] );
        }
    }

    bool StringPool::load( const uint8* pData, size_t dataSize, size_t& inoutOffset )
    {
        initializePredefined();
        uint64 dynamicCount = 0;
        if ( VarIntUtil::decodeVarUint64( pData, dataSize, inoutOffset, dynamicCount ) == false || dynamicCount > kMaxDynamicStrings )
            return false;

        _listString.reserve( kPredefinedCount + static_cast<size_t>( dynamicCount ) );
        _mapStringToID.reserve( kPredefinedCount + static_cast<size_t>( dynamicCount ) );

        ByteReader reader( pData + inoutOffset, dataSize - inoutOffset ); // 위의 개수 읽기가 자리를 dataSize 안에 둔다
        for ( uint64 stringIndex = 0; stringIndex < dynamicCount; ++stringIndex )
        {
            string str = reader.readString();
            if ( reader.hasFailed() )
                return false;
            inoutOffset = dataSize - reader.getRemainingByteCount();

            const uint32 id = static_cast<uint32>( _listString.size() );
            _listString.push_back( str );
            _mapStringToID.emplace( std::move( str ), id );
        }
        return true;
    }
} // namespace sw
