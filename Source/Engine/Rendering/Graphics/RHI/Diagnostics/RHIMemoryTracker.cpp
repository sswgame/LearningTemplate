#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    vector<string> RHIMemoryTracker::collectAllocatorStatsNames( const utf8* pStatsJSON )
    {
        vector<string>        listName;
        constexpr string_view kNameKey = "\"Name\"";
        const string_view     stats    = pStatsJSON != nullptr ? string_view{ pStatsJSON } : string_view{};
        size_t                position = stats.find( kNameKey );
        while ( position != string_view::npos )
        {
            const size_t valueBegin = stats.find( '"', position + kNameKey.size() );
            const size_t valueEnd   = valueBegin != string_view::npos ? stats.find( '"', valueBegin + 1 ) : string_view::npos;
            if ( valueEnd == string_view::npos )
                break;
            listName.push_back( string{ stats.substr( valueBegin + 1, valueEnd - valueBegin - 1 ) } );
            position = stats.find( kNameKey, valueEnd + 1 );
        }
        return listName;
    }

    void RHIMemoryTracker::reportAllocatorLeaks( const utf8* pBackendName, uint32 liveCount, const utf8* pStatsJSON )
    {
        SW_LOG_ERROR_ID( "RHI.AllocationLeak", "%# device memory allocations are still alive while %# shuts down - their owners were not released before the device", liveCount, pBackendName );
        for ( const string& name : collectAllocatorStatsNames( pStatsJSON ) )
        {
            SW_LOG_ERROR_ID( "RHI.AllocationLeakName", "  leaked %# allocation: '%#'", pBackendName, name.c_str() );
        }
    }

    namespace
    {
        struct RHIMemoryTrackerInternal
        {
            /** @brief 깊이 첨부(D24S8)의 텍셀 바이트입니다. 다섯 백엔드 모두 24 비트 깊이 + 8 비트 스텐실 한 칸으로 만듭니다. */
            static constexpr uint64 kDepthStencilTexelBytes = 4;

#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )
            // 보고(`report`)만 쓰는 도우미다. 보고는 Info 로그로만 나가므로 그것이 빠지는 구성(Shipping)에는 두지 않는다.
            /** @brief 바이트를 보고 단위(MB)로 바꿉니다. */
            static constexpr float64 toMegabytes( uint64 bytes ) { return static_cast<float64>( bytes ) / static_cast<float64>( constant::memory::kBytesPerMegabyte ); }

            /** @brief 아는 값은 "12.3 MB", 모르는 값은 "unknown" 으로 적습니다. */
            static void formatMegabytes( uint64 bytes, bool bKnown, utf8* pOut, uint32 capacity )
            {
                if ( bKnown == false )
                {
                    formatstring( pOut, capacity, "unknown" );
                    return;
                }
                formatstring( pOut, capacity, "%.1f MB", toMegabytes( bytes ) );
            }
#endif
        };
    } // namespace

    RHIMemoryBudget::RHIMemoryBudget() noexcept
        : _usageBytes{ 0 }
        , _budgetBytes{ 0 }
        , _availableBytes{ 0 }
        , _scope{ RHIMemoryScope::Process }
        , _bUsageKnown{ SW_FALSE }
        , _bBudgetKnown{ SW_FALSE }
        , _bAvailableKnown{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    RHIMemoryBudget RHIMemoryBudget::makeKnown( RHIMemoryScope scope, uint64 usageBytes, uint64 localUsageBytes, uint64 localBudgetBytes ) noexcept
    {
        RHIMemoryBudget budget;
        budget._usageBytes      = usageBytes;
        budget._budgetBytes     = localBudgetBytes;
        budget._availableBytes  = localBudgetBytes > localUsageBytes ? localBudgetBytes - localUsageBytes : 0;
        budget._scope           = scope;
        budget._bUsageKnown     = SW_TRUE;
        budget._bBudgetKnown    = SW_TRUE;
        budget._bAvailableKnown = SW_TRUE;
        return budget;
    }

    float32 RHIMemoryHeapStats::computeFragmentation() const
    {
        const uint64 freeBytes = _blockBytes > _allocationBytes ? _blockBytes - _allocationBytes : 0;
        if ( freeBytes == 0 )
            return 0.0f;
        const uint64 largest = MathUtil::min( _largestFreeRangeBytes, freeBytes );
        return 1.0f - static_cast<float32>( static_cast<float64>( largest ) / static_cast<float64>( freeBytes ) );
    }

    RHIMemoryType RHIMemoryTracker::classifyTexture( const RHITextureDesc& desc )
    {
        if ( desc._bIsTransient != SW_FALSE )
            return RHIMemoryType::TransientPool;
        const bool bAttachment = desc._bIsRenderTarget != SW_FALSE || desc._bIsDepthStencil != SW_FALSE || desc._bIsUnorderedAccess != SW_FALSE;
        return bAttachment ? RHIMemoryType::RenderTarget : RHIMemoryType::Texture;
    }

    uint64 RHIMemoryTracker::computeTextureLogicalBytes( const RHITextureDesc& desc )
    {
        if ( desc._width == 0 || desc._height == 0 )
            return kRHIMemoryUnknownBytes;

        // 깊이 첨부는 서술의 포맷과 상관없이 D24S8 로 만든다(블록 표는 깊이를 "업로드 대상 아님" 으로 0 바이트라 한다).
        RHIFormatBlockInfo block = RHIFormatInfo::getBlockInfo( desc._format );
        if ( desc._bIsDepthStencil != SW_FALSE )
            block = RHIFormatBlockInfo{ 1, 1, static_cast<uint32>( RHIMemoryTrackerInternal::kDepthStencilTexelBytes ) };

        const uint32 mipCount   = desc._mipLevels > 0 ? desc._mipLevels : 1u;
        const uint32 sliceCount = desc._arraySize > 0 ? desc._arraySize : 1u;
        uint64       sliceBytes{ 0 };
        for ( uint32 mip = 0; mip < mipCount; ++mip )
        {
            RHITextureMipSpan span;
            if ( RHITextureMipSpan::tryComputeBlockLayout( block, desc._width, desc._height, mip, span ) == false )
                return kRHIMemoryUnknownBytes; // 블록 표가 없는 형식 · 32 비트를 넘는 밉
            sliceBytes += span._sizeBytes;
        }
        return sliceBytes * sliceCount * desc._sampleCount;
    }

    RHIMemoryTracker::RHIMemoryTracker()
        : _mutex{}
        , _arrMapIDToEntry{}
        , _arrStat{}
        , _driverBudget{}
        , _sizeBasis{ RHIMemorySizeBasis::Allocation }
    {
    }

    void RHIMemoryTracker::recordAllocation( const RHIMemoryKey& key, RHIMemoryType type, uint64 bytes )
    {
        recordEntry( key, type, bytes, RHITextureInfo{} );
    }

    void RHIMemoryTracker::recordEntry( const RHIMemoryKey& key, RHIMemoryType type, uint64 bytes, const RHITextureInfo& shape )
    {
        const uint32 spaceIndex  = static_cast<uint32>( key._space );
        const uint32 typeIndex   = static_cast<uint32>( type );
        const bool   bInvalidKey = spaceIndex >= kEnumCount<RHIMemoryKeySpace> || typeIndex >= kEnumCount<RHIMemoryType> || key._id == 0;
        if ( bInvalidKey )
            return;

        const ScopedDeferredLog           deferredLog;
        ScopedLock<mutex>                 lock{ _mutex };
        unordered_map<uint64, LiveEntry>& mapIDToEntry = _arrMapIDToEntry[spaceIndex];
        const auto                        entryIt      = mapIDToEntry.find( key._id );
        if ( entryIt != mapIDToEntry.end() )
        {
            SW_LOG_WARNING_ID( "RHI.MemoryKeyRecordedTwice", "GPU memory key %# (space %#) recorded twice without a free - replacing the old %# bytes", key._id, spaceIndex,
                               entryIt->second._bytes );
            subtractLocked( entryIt->second );
            mapIDToEntry.erase( entryIt );
        }

        LiveEntry entry{};
        entry._bytes = bytes;
        entry._type  = type;
        entry._shape = shape;
        mapIDToEntry.emplace( key._id, entry );

        RHIMemoryTypeStats& stat = _arrStat[typeIndex];
        if ( bytes == kRHIMemoryUnknownBytes )
        {
            ++stat._unknownSizeCount;
        }
        else
        {
            stat._liveBytes += bytes;
            ++stat._liveCount;
        }
    }

    void RHIMemoryTracker::recordFree( const RHIMemoryKey& key )
    {
        const uint32 spaceIndex = static_cast<uint32>( key._space );
        if ( spaceIndex >= kEnumCount<RHIMemoryKeySpace> )
            return;

        ScopedLock<mutex>                 lock{ _mutex };
        unordered_map<uint64, LiveEntry>& mapIDToEntry = _arrMapIDToEntry[spaceIndex];
        const auto                        entryIt      = mapIDToEntry.find( key._id );
        if ( entryIt == mapIDToEntry.end() )
            return;
        subtractLocked( entryIt->second );
        mapIDToEntry.erase( entryIt );
    }

    void RHIMemoryTracker::recordTexture( RHITextureHandle textureHandle, const RHITextureDesc& desc, uint64 bytes )
    {
        recordEntry( RHIMemoryKey::makeTexture( textureHandle ), classifyTexture( desc ), bytes, RHITextureInfo::fromDesc( desc ) );
    }

    void RHIMemoryTracker::setLabel( const RHIMemoryKey& key, string_view label )
    {
        const uint32 spaceIndex = static_cast<uint32>( key._space );
        if ( spaceIndex >= kEnumCount<RHIMemoryKeySpace> )
            return;
        ScopedLock<mutex> lock{ _mutex };
        const auto        entryIt = _arrMapIDToEntry[spaceIndex].find( key._id );
        if ( entryIt != _arrMapIDToEntry[spaceIndex].end() )
            entryIt->second._label = string{ label };
    }

    void RHIMemoryTracker::collectResources( vector<RHIMemoryResourceEntry>& outListEntry ) const
    {
        outListEntry.clear();
        ScopedLock<mutex> lock{ _mutex };
        size_t            entryCount{ 0 };
        for ( const unordered_map<uint64, LiveEntry>& mapIDToEntry : _arrMapIDToEntry )
        {
            entryCount += mapIDToEntry.size();
        }
        outListEntry.reserve( entryCount );
        for ( uint32 spaceIndex = 0; spaceIndex < kEnumCount<RHIMemoryKeySpace>; ++spaceIndex )
        {
            for ( const auto& [id, entry] : _arrMapIDToEntry[spaceIndex] )
            {
                RHIMemoryResourceEntry& outValue = outListEntry.emplace_back();
                outValue._key                    = RHIMemoryKey{ id, static_cast<RHIMemoryKeySpace>( spaceIndex ) };
                outValue._type                   = entry._type;
                outValue._bytes                  = entry._bytes;
                outValue._shape                  = entry._shape;
                outValue._label                  = entry._label;
            }
        }
    }

    RHIMemoryTypeStats RHIMemoryTracker::getStats( RHIMemoryType type ) const
    {
        const uint32 typeIndex = static_cast<uint32>( type );
        if ( typeIndex >= kEnumCount<RHIMemoryType> )
            return RHIMemoryTypeStats{};
        ScopedLock<mutex> lock{ _mutex };
        return _arrStat[typeIndex];
    }

    uint64 RHIMemoryTracker::getTrackedBytes() const
    {
        return makeSummary()._trackedBytes; // 합산은 `makeSummary` 한 곳
    }

    array<RHIMemoryType, kEnumCount<RHIMemoryType>> RHIMemoryTracker::makeTypeOrderByLiveBytes() const
    {
        // 정렬하는 동안 다른 스레드가 값을 바꿔도 비교가 흔들리지 않게 한 번 읽어 둔다.
        array<uint64, kEnumCount<RHIMemoryType>>        arrLiveBytes{};
        array<RHIMemoryType, kEnumCount<RHIMemoryType>> arrType{};
        {
            ScopedLock<mutex> lock{ _mutex };
            for ( uint32 typeIndex = 0; typeIndex < kEnumCount<RHIMemoryType>; ++typeIndex )
            {
                arrLiveBytes[typeIndex] = _arrStat[typeIndex]._liveBytes;
                arrType[typeIndex]      = static_cast<RHIMemoryType>( typeIndex );
            }
        }
        VectorUtil::sort<SortStability::Stable>( arrType, [&arrLiveBytes]( RHIMemoryType lhs, RHIMemoryType rhs )
        { return arrLiveBytes[static_cast<uint32>( lhs )] > arrLiveBytes[static_cast<uint32>( rhs )]; } );
        return arrType;
    }

    RHIMemoryBudget RHIMemoryTracker::getDriverBudget() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _driverBudget;
    }

    void RHIMemoryTracker::setDriverBudget( const RHIMemoryBudget& budget )
    {
        ScopedLock<mutex> lock{ _mutex };
        _driverBudget = budget;
    }

    RHIMemorySummary RHIMemoryTracker::makeSummary() const
    {
        RHIMemorySummary summary{};
        {
            ScopedLock<mutex> lock{ _mutex };
            summary._budget    = _driverBudget;
            summary._sizeBasis = _sizeBasis;
            for ( const RHIMemoryTypeStats& stat : _arrStat )
            {
                summary._trackedBytes += stat._liveBytes;
                summary._liveCount += stat._liveCount;
                summary._unknownSizeCount += stat._unknownSizeCount;
            }
        }
        // 디바이스 전체 사용량에는 다른 프로세스 몫이 섞여 있어 빼 봐야 "엔진 밖" 이 아니다.
        const bool bProcessUsage = summary._budget._bUsageKnown != SW_FALSE && summary._budget._scope == RHIMemoryScope::Process;
        if ( bProcessUsage )
        {
            summary._outsideBytes  = static_cast<int64>( summary._budget._usageBytes ) - static_cast<int64>( summary._trackedBytes );
            summary._bOutsideKnown = SW_TRUE;
        }
        return summary;
    }

    void RHIMemoryTracker::report( [[maybe_unused]] const utf8* pBackendName ) const
    {
#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )
        const RHIMemorySummary summary = makeSummary();

        SW_LOG_INFO_ID( "RHIMemoryTracker.GPUMemoryTypeLive", "[Profile] GPU memory by type (live, %# · %# size)  %.1f MB in %# resources  + %# of unknown size", pBackendName,
                        EnumNameCache::getEnumName( summary._sizeBasis ), RHIMemoryTrackerInternal::toMegabytes( summary._trackedBytes ), summary._liveCount, summary._unknownSizeCount );
        for ( const RHIMemoryType type : makeTypeOrderByLiveBytes() )
        {
            const RHIMemoryTypeStats stats = getStats( type );
            if ( stats._liveBytes == 0 && stats._unknownSizeCount == 0 )
                continue;
            const float64 sharePercent = summary._trackedBytes == 0 ? 0.0 : static_cast<float64>( stats._liveBytes ) * constant::ratio::kPercent<float64> / static_cast<float64>( summary._trackedBytes );
            SW_LOG_INFO_ID( "RHIMemoryTracker.MBResourcesUnknownSize", "[Profile]   %#  %.1f MB  %.1f%%  %# resources  + %# of unknown size", EnumNameCache::getEnumName( type ), RHIMemoryTrackerInternal::toMegabytes( stats._liveBytes ),
                            sharePercent, stats._liveCount, stats._unknownSizeCount );
        }

        const RHIMemoryBudget& budget = summary._budget;
        utf8                   arrUsage[constant::buffer::kMax32]{};
        utf8                   arrBudget[constant::buffer::kMax32]{};
        utf8                   arrAvailable[constant::buffer::kMax32]{};
        RHIMemoryTrackerInternal::formatMegabytes( budget._usageBytes, budget._bUsageKnown != SW_FALSE, arrUsage, constant::buffer::kMax32 );
        RHIMemoryTrackerInternal::formatMegabytes( budget._budgetBytes, budget._bBudgetKnown != SW_FALSE, arrBudget, constant::buffer::kMax32 );
        RHIMemoryTrackerInternal::formatMegabytes( budget._availableBytes, budget._bAvailableKnown != SW_FALSE, arrAvailable, constant::buffer::kMax32 );
        const utf8* pScope = "";
        if ( budget._bUsageKnown != SW_FALSE )
            pScope = budget._scope == RHIMemoryScope::Process ? " (this process)" : " (whole device, including other processes)";
        SW_LOG_INFO_ID( "RHIMemoryTracker.DriverUsageBudgetAvailable", "[Profile]   driver: usage %#%#  budget %#  available %#", arrUsage, pScope, arrBudget, arrAvailable );
        if ( summary._bOutsideKnown == SW_FALSE )
        {
            SW_LOG_INFO_ID( "RHIMemoryTracker.OutsideTrackerSwapChain", "[Profile]   (outside the tracker - swap chain, driver internals, device resources not in the tracker)  unknown - no driver usage for this process" );
            return;
        }
        // 음수가 나온다(할당자가 잡은 값보다 리소스 크기 합이 크다) — `toMegabytes` 는 부호 없는 값을 받는다
        SW_LOG_INFO_ID( "RHIMemoryTracker.OutsideTrackerSwapChain2", "[Profile]   (outside the tracker - swap chain, driver internals, device resources not in the tracker)  %.1f MB",
                        static_cast<float64>( summary._outsideBytes ) / static_cast<float64>( constant::memory::kBytesPerMegabyte ) );
#endif
    }

    void RHIMemoryTracker::subtractLocked( const LiveEntry& entry )
    {
        RHIMemoryTypeStats& stat = _arrStat[static_cast<uint32>( entry._type )];
        if ( entry._bytes == kRHIMemoryUnknownBytes )
        {
            if ( stat._unknownSizeCount > 0 )
                --stat._unknownSizeCount;
            return;
        }
        stat._liveBytes -= MathUtil::min( entry._bytes, stat._liveBytes );
        if ( stat._liveCount > 0 )
            --stat._liveCount;
    }
} // namespace sw
