#include "pch.h"

#include "Core/Memory/Int32MemoryCallbacks.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include <limits>

namespace sw
{
    void* Int32MemoryCallbacks::allocate( int32 size )
    {
        return size > 0 ? Memory::allocate( static_cast<size_t>( size ) ) : nullptr;
    }

    void* Int32MemoryCallbacks::reallocate( void* pBlock, int32 newSize )
    {
        return newSize > 0 ? Memory::reallocate( pBlock, static_cast<size_t>( newSize ) ) : nullptr;
    }

    int32 Int32MemoryCallbacks::getAllocationSize( void* pBlock )
    {
        return static_cast<int32>( Memory::getAllocationSize( pBlock ) );
    }

    int32 Int32MemoryCallbacks::roundUpSize( int32 size )
    {
        constexpr int32 kGranularity = 8;
        if ( size > std::numeric_limits<int32>::max() - ( kGranularity - 1 ) )
            return 0;
        return MathUtil::align( size, kGranularity );
    }

    int32 Int32MemoryCallbacks::initialize( void* /*pUserData*/ )
    {
        return 0;
    }

    void Int32MemoryCallbacks::shutdown( void* /*pUserData*/ )
    {
    }
} // namespace sw
