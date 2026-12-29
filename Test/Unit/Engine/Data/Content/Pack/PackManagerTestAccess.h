/**
 * @file PackManagerTestAccess.h
 * @brief 테스트가 `PackManager` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/ScopedLock.h"

#include "Engine/Data/Content/Pack/PackManager.h"

#if defined( SW_SHIPPING )
    #error "PackManagerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PackManagerTestAccess @brief `PackManager` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PackManagerTestAccess
    {
        static size_t getMountedPackCount( const PackManager& self )
        {
            ScopedLock<mutex> lock{ self._vfsMutex };
            return self._listMountedPack.size();
        }
        static bool mountPack( PackManager& self, const DiskPath& packFilePath, int32 priority = 0 ) { return self.mountPack( packFilePath, priority ); }
    };
} // namespace sw
