/**
 * @file OutputLogPanelTestAccess.h
 * @brief 테스트가 `OutputLogPanel` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogRecord.h"

#include "Editor/Panels/Diagnostics/OutputLog/OutputLogPanel.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "OutputLogPanelTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct OutputLogPanelTestAccess @brief `OutputLogPanel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct OutputLogPanelTestAccess
    {
        static constexpr const utf8* kTagFilterField = "_tagFilter";
        static constexpr const utf8* kDevConsoleField = "_devConsole";
        static constexpr const utf8* kUIThreadField = "_uiThread";
        static constexpr const utf8* kListDrawSnapshotField = "_listDrawSnapshot";
        static constexpr const utf8* kListVisibleField = "_listVisible";

        static EditorLogTagFilter& getTagFilter( OutputLogPanel& self ) { return test::ReflectedFieldRead::edit<EditorLogTagFilter>( self, kTagFilterField ); }
        static DevConsole&         getDevConsole( OutputLogPanel& self ) { return test::ReflectedFieldRead::edit<DevConsole>( self, kDevConsoleField ); }

        static bool isMessageInSnapshot( const OutputLogPanel& self, string_view message )
        {
            test::ReflectedFieldRead::readReference<ThreadRole>( self, kUIThreadField ).assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
            return VectorUtil::containsBy<&LogEntry::_message>( test::ReflectedFieldRead::readReference<deque<OutputLogEntry>>( self, kListDrawSnapshotField ), message );
        }

        static bool isMessageVisible( const OutputLogPanel& self, string_view message )
        {
            test::ReflectedFieldRead::readReference<ThreadRole>( self, kUIThreadField ).assertHeld(); // 패널을 그리는 UI 스레드에서 불린다
            for ( const LogEntry* pEntry : test::ReflectedFieldRead::readReference<vector<const OutputLogEntry*>>( self, kListVisibleField ) )
            {
                if ( pEntry != nullptr && pEntry->_message == message )
                    return true;
            }
            return false;
        }
    };
} // namespace sw::editor
