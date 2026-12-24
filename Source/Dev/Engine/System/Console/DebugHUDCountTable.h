/**
 * @file DebugHUDCountTable.h
 * @brief 디버그 HUD 섹션이 값별로 세어 `<머리> <값>: 수` 줄을 적는 작은 표(`DebugHUDCountTable`)입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Dev/Engine/System/Console/DebugHUDSectionFormat.h"

namespace sw
{
    /**
     * @class DebugHUDCountTable
     * @brief 글 키별 수입니다. 키 순서로 들고 있어 줄 순서가 순회 순서(실행마다 다르다)에 기대지 않습니다.
     */
    class DebugHUDCountTable
    {
    public:
        /** @brief 키 하나를 @p count 만큼 셉니다. */
        void add( string_view key, uint32 count = 1 )
        {
            size_t index = 0;
            while ( index < _listEntry.size() && string_view( _listEntry[index]._key ) < key )
            {
                ++index;
            }
            if ( index == _listEntry.size() || string_view( _listEntry[index]._key ) != key )
                _listEntry.insert( _listEntry.begin() + index, Entry{ string{ key }, 0 } );
            _listEntry[index]._count += count;
        }

        /** @brief 센 수입니다. 센 적 없으면 0 입니다. */
        uint32 getCount( string_view key ) const
        {
            for ( const Entry& entry : _listEntry )
            {
                if ( string_view( entry._key ) == key )
                    return entry._count;
            }
            return 0;
        }

        /** @brief 키마다 `<@p prefix> <키>` 줄 하나를 적습니다. */
        void write( DebugHUDSectionWriter& writer, string_view prefix ) const
        {
            for ( const Entry& entry : _listEntry )
            {
                string label{ prefix };
                label += " ";
                label += entry._key;
                writer.addLineFormat( label, "%#", entry._count );
            }
        }

    private:
        struct Entry
        {
            string _key;
            uint32 _count;
        };

        vector<Entry> _listEntry;
    };
} // namespace sw
