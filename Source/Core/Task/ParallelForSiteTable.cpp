#include "pch.h"

#include "Core/Task/ParallelForSiteTable.h"

#include "Core/Base/Constants.h"
#include "Core/File/PathUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    ParallelForSite* ParallelForSiteTable::getOrCreate( const source_location& location )
    {
        // 줄 번호만 섞는다. 호출마다 경로를 해시하지 않고, 줄이 같은 다른 파일은 글을 견줘 다음 칸으로 보낸다.
        const uint32 firstIndex = RandomMix::mix32( location.line() ) % kCapacity;
        for ( uint32 probe = 0; probe < kMaxProbe; ++probe )
        {
            const uint32     siteIndex = ( firstIndex + probe ) % kCapacity;
            ParallelForSite* pSite     = _siteTable.find( siteIndex );
            if ( pSite == nullptr )
            {
                const ScopedMemoryTag memoryTag{ MemoryTag::Task };
                pSite = _siteTable.getOrCreate( siteIndex, [&location]( ParallelForSite& outSite )
                {
                    StringBuilder<constant::buffer::kMax128> name;
                    name.appendFormat( "%#:%#", PathUtil::getFileNamePart( string_view{ location.file_name() } ), location.line() );
                    outSite._file = location.file_name();
                    outSite._name = name.view();
                    outSite._line = location.line();
                } );
            }
            // 다른 스레드가 이 칸에 다른 자리를 먼저 넣었을 수 있어, 방금 만든 칸도 견준다.
            if ( pSite->_line == location.line() && StringUtil::equals( pSite->_file.c_str(), location.file_name() ) )
                return pSite;
        }
        SW_LOG_WARNING_ONCE_ID( "ParallelForSiteTable.TableFull", "ParallelForSiteTable: 자리 표(%# 칸)가 차서 '%#:%#' 의 청크 수를 세지 않는다.", kCapacity, location.file_name(), location.line() );
        return nullptr;
    }

    span<const ParallelForSiteStats> ParallelForSiteTable::take()
    {
        const ScopedMemoryTag memoryTag{ MemoryTag::Task };
        _listTaken.clear();
        for ( uint32 siteIndex = 0; siteIndex < kCapacity; ++siteIndex )
        {
            ParallelForSite* pSite = _siteTable.find( siteIndex );
            if ( pSite == nullptr )
                continue;
            ParallelForSiteStats stats;
            stats._pName            = pSite->_name.c_str();
            stats._siteIndex        = siteIndex;
            stats._callerChunkCount = pSite->_callerChunkCount.take();
            stats._workerChunkCount = pSite->_workerChunkCount.take();
            if ( stats._callerChunkCount + stats._workerChunkCount > 0 )
                _listTaken.push_back( stats );
        }
        return _listTaken;
    }
} // namespace sw
