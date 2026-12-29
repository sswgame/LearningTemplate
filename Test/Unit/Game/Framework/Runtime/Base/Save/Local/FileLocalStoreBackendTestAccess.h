/**
 * @file FileLocalStoreBackendTestAccess.h
 * @brief 테스트가 `FileLocalStoreBackend` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackend.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "FileLocalStoreBackendTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct FileLocalStoreBackendTestAccess @brief `FileLocalStoreBackend` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FileLocalStoreBackendTestAccess
    {
        static constexpr const utf8* kMakeSlotPath = "makeSlotPath";

        static AbsolutePath makeSlotPath( const FileLocalStoreBackend& self, const string& slot ) { return test::ReflectedMethod<AbsolutePath( const string& )>::call( self, kMakeSlotPath, slot ); }
    };
} // namespace sw
