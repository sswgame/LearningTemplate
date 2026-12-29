#include "pch.h"

#include "Engine/Base/PathRemovalType.h"

#include "Core/File/FileUtil.h"

#include "Engine/Base/EngineThreadAccess.h"

namespace sw::engine
{
    namespace
    {
        /** @brief 이 수보다 적으면 나누지 않는다. 지우기 하나는 수십 us~ms 이고 디스패치는 ~7~34 us 라, 몇 개만 되면 나눠도 이득이 작다. */
        constexpr uint32 kSerialBelowCount = 4;

        bool removeOne( const AbsolutePath& path, PathRemovalType type )
        {
            switch ( type )
            {
                case PathRemovalType::File:
                {
                    return FileUtil::removeFile( path ).has_value();
                }
                case PathRemovalType::QuietFile:
                {
                    return FileUtil::tryRemoveFile( path );
                }
                case PathRemovalType::Folder:
                {
                    return FileUtil::removeFolder( path ).has_value();
                }
            }
            return false;
        }
    } // namespace

    uint32 PathRemovalUtil::removePaths( span<const AbsolutePath> listPath, PathRemovalType type, vector<uint8>& outListRemoved )
    {
        outListRemoved.assign( listPath.size(), SW_FALSE );
        EngineThreadAccess::parallelFor( span<uint8>( outListRemoved ), ParallelSchedule::serialBelow( kSerialBelowCount ), [listPath, type]( uint32 index, uint8& outRemoved )
        { outRemoved = removeOne( listPath[index], type ) ? SW_TRUE : SW_FALSE; } );
        uint32 removedCount = 0;
        for ( const uint8 bRemoved : outListRemoved )
        {
            removedCount += bRemoved == SW_TRUE ? 1u : 0u;
        }
        return removedCount;
    }
} // namespace sw::engine
