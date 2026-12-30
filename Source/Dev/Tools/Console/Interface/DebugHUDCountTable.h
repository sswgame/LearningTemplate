/**
 * @file DebugHUDCountTable.h
 * @brief 디버그 HUD 섹션이 값별로 세어 `<머리> <값>: 수` 줄을 적는 작은 표(`DebugHUDCountTable`)입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"

#include "Dev/Tools/Console/Interface/DebugHUDSectionWriter.inl"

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
        void add( string_view key, uint32 count = 1 ) { _mapCount[string{ key }] += count; }

        /** @brief 키마다 `<@p prefix> <키>` 줄 하나를 적습니다. */
        void write( DebugHUDSectionWriter& writer, string_view prefix ) const
        {
            for ( const auto& [key, count] : _mapCount )
            {
                string label{ prefix };
                label += " ";
                label += key;
                writer.addLineFormat( label, "%#", count );
            }
        }

    private:
        map<string, uint32> _mapCount;
    };
} // namespace sw
