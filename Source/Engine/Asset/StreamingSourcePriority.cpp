#include "pch.h"

#include "Engine/Asset/StreamingSourcePriority.h"

#include "Core/Container/EnumArray.h"
#include "Core/File/AsyncFileIOSubsystem.h"

namespace sw
{
    AsyncIOPriority toAsyncIOPriority( const StreamingSourcePriority priority )
    {
        static constexpr auto kArrIOPriority = makeKeyedEnumTable<StreamingSourcePriority, AsyncIOPriority>( {
            {StreamingSourcePriority::Highest,   AsyncIOPriority::High},
            {   StreamingSourcePriority::High,   AsyncIOPriority::High},
            { StreamingSourcePriority::Normal, AsyncIOPriority::Normal},
            {    StreamingSourcePriority::Low,    AsyncIOPriority::Low},
            { StreamingSourcePriority::Lowest,    AsyncIOPriority::Low},
        } );
        return kArrIOPriority[priority];
    }
} // namespace sw
