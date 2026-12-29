/**
 * @file MemoryContentFileSourceTestAccess.h
 * @brief 테스트가 `MemoryContentFileSource` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Path/AbsolutePath.h"

#include "Foundation/AsyncFile/IContentFileSource.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "MemoryContentFileSourceTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MemoryContentFileSourceTestAccess @brief `MemoryContentFileSource` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MemoryContentFileSourceTestAccess
    {
        static constexpr const utf8* kMapFileField = "_mapFile";

        static void addFile( MemoryContentFileSource& self, const DiskPath& path, vector<uint8> bytes )
        {
            test::ReflectedFieldRead::edit<map<DiskPath, shared_ptr<const vector<uint8>>>>( self, kMapFileField )[path] = sw::make_shared<vector<uint8>>( std::move( bytes ) );
        }
    };
} // namespace sw
