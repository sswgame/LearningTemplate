/**
 * @file FileChangeWatcherTestAccess.h
 * @brief 테스트가 `FileChangeWatcher` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Tools/FileWatch/FileChangeWatcher.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"

#if defined( SW_SHIPPING )
    #error "FileChangeWatcherTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct FileChangeWatcherTestAccess @brief `FileChangeWatcher` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FileChangeWatcherTestAccess
    {
        static void waitForScan( FileChangeWatcher& self )
        {
            if ( self._scanTaskGroup.isValid() )
                engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitTaskGroup( self._scanTaskGroup, "FileChangeWatcher::waitForScan" );
        }
        static size_t getRootCount( const FileChangeWatcher& self ) { return self._listRoot.size(); }
    };
} // namespace sw
