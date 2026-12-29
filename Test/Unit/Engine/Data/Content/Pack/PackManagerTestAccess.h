/**
 * @file PackManagerTestAccess.h
 * @brief 테스트가 `PackManager` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/scoped_lock.h"

#include "Engine/Data/Content/Pack/PackManager.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "PackManagerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PackManagerTestAccess @brief `PackManager` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PackManagerTestAccess
    {
        static constexpr const utf8* kVfsMutexField = "_vfsMutex";
        static constexpr const utf8* kListMountedPackField = "_listMountedPack";
        static constexpr const utf8* kMountPack = "mountPack";

        static size_t getMountedPackCount( const PackManager& self )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kVfsMutexField ) ) };
            return test::ReflectedFieldRead::readReference<vector<PackManager::MountedPack>>( self, kListMountedPackField ).size();
        }
        static bool mountPack( PackManager& self, const DiskPath& packFilePath, int32 priority = 0 ) { return test::ReflectedMethod<bool( const DiskPath&, int32 )>::call( self, kMountPack, packFilePath, priority ); }
    };
} // namespace sw
