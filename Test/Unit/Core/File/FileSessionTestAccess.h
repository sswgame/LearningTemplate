/**
 * @file FileSessionTestAccess.h
 * @brief 테스트가 `FileSession` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/File/FileSession.h"
#include "Core/File/ProcessRoots.h"

#if defined( SW_SHIPPING )
    #error "FileSessionTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct FileSessionTestAccess @brief `FileSession` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FileSessionTestAccess
    {
        static AbsolutePath makeRoot( const ProcessRoots& roots ) { return FileSession::makeRoot( roots ); }
        static void         close( FileSession& self ) { self.close(); }
    };
} // namespace sw
