#include "pch.h"

#include "Engine/Text/Localization/StringTable.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    const utf8* LocalizedTextArena::store( string_view text )
    {
        scoped_lock<mutex> lock{ _mutex };
        const auto         it = _uniqueContent.find( text );
        if ( it != _uniqueContent.end() )
            return it->data();

        const size_t bytes = text.size() + 1;
        if ( _pCursor == nullptr || bytes > _remainingBytes )
        {
            const size_t blockBytes = bytes > kBlockBytes ? bytes : kBlockBytes;
            MemoryBlock  block      = MemoryBlock::allocate( blockBytes );
            _pCursor                = block.getAs<utf8>();
            _remainingBytes         = blockBytes;
            _listBlock.push_back( std::move( block ) );
        }
        utf8* const pStored = _pCursor;
        Memory::copy( pStored, text.data(), text.size() );
        pStored[text.size()] = '\0';
        _pCursor += bytes;
        _remainingBytes -= bytes;
        _uniqueContent.insert( string_view{ pStored, text.size() } );
        return pStored;
    }

    uint64 LocalizationKeyIndex::computeHash( string_view key )
    {
        return Hash::compute( key, TextCase::IgnoreCase );
    }

    LocalizationKeyIndex::LocalizationKeyIndex( KeyHashFunction pKeyHash )
        : _pKeyHash{ pKeyHash }
        , _mapKeyHash{}
    {
    }

    expected<uint64> LocalizationKeyIndex::add( string_view key )
    {
        const uint64   keyHash  = _pKeyHash( key );
        expected<void> assigned = _mapKeyHash.assign( key, keyHash );
        if ( assigned.has_value() == false )
            return unexpected( assigned.error() );
        return keyHash;
    }

    void LocalizationKeyIndex::clear()
    {
        _mapKeyHash.clear();
    }

    StringTable::StringTable( LocalizedTextArena& arena )
        : _arena{ arena }
        , _mutex{}
        , _mapTable{}
    {
    }

    const utf8* StringTable::findByHash( uint64 keyHash ) const
    {
        // 가리키는 문자열은 `LocalizedTextArena` 에 있어 테이블이 바뀌어도 사라지지 않는다. 락을 놓은 뒤 가지고 있어도 된다.
        shared_lock<spin_lock> lock{ _mutex };
        const auto             iter = _mapTable.find( keyHash );
        if ( iter != _mapTable.end() )
            return iter->second;
        return nullptr;
    }

    void StringTable::setStringByHash( uint64 keyHash, string_view value )
    {
        const utf8* const      pStored = _arena.store( value );
        unique_lock<spin_lock> lock{ _mutex };
        _mapTable[keyHash] = pStored;
    }

    void StringTable::clear()
    {
        unique_lock<spin_lock> lock{ _mutex };
        _mapTable.clear();
    }

    size_t StringTable::size() const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _mapTable.size();
    }

    bool StringTable::empty() const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _mapTable.empty();
    }
} // namespace sw
