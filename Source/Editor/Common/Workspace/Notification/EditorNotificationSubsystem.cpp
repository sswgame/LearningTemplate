#include "pch.h"

#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"

#include <cstdlib>

namespace sw::editor
{
    namespace
    {
        struct EditorNotificationSubsystemInternal
        {
            /** @brief 개발 명령 notify.push <초> <글> — 알림 하나를 띄운다(시나리오가 토스트가 시간이 지나 사라지는지 본다). */
            static bool runPush( const vector<string>& listArgument, string& outReply )
            {
                const bool bEditorActive = editor::isEditorShellActive();
                if ( listArgument.size() < 2 || bEditorActive == false )
                    return false;
                float32 durationSec = 0.0f;
                if ( StringUtil::parseFloat( listArgument[0], durationSec ) == false )
                    durationSec = 0.0f; // 숫자가 아니면 아래 검사가 양수가 아니라고 답한다
                if ( durationSec <= 0.0f )
                {
                    outReply = "the duration must be a positive number of seconds";
                    return false;
                }
                StringBuilder<constant::buffer::kMax512> message;
                message.append( listArgument[1] );
                for ( size_t index = 2; index < listArgument.size(); ++index )
                {
                    message.appendFormat( " %#", listArgument[index] );
                }
                editor::getSubsystem<EditorNotificationSubsystem>().push( "notify.push", message.view(), NotificationKind::Info, durationSec );
                outReply = "pushed";
                return true;
            }

            /** @brief 감시 값 Editor.NotificationCount — 지금 떠 있는 알림 수입니다. */
            [[nodiscard]] static bool readNotificationCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const bool bEditorActive = editor::isEditorShellActive();
                if ( bEditorActive == false )
                    return false;
                outValue = static_cast<float64>( editor::getSubsystem<EditorNotificationSubsystem>().getNotifications().size() );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( NotifyPush, "notify.push", "notify.push <seconds> <text>", "Show a toast notification for the given seconds (scenarios check that it goes away)",
                    &EditorNotificationSubsystemInternal::runPush );
    SW_AUTOMATION_WATCH( editorNotificationCount, "Editor.NotificationCount", "Toast notifications on screen now", &EditorNotificationSubsystemInternal::readNotificationCount, Simulation );

    void EditorNotificationSubsystem::push( string_view title, string_view message, NotificationKind type,
                                            float32 durationSec, float32 progress )
    {
        SW_ASSERT( durationSec > 0.0f ); // 표시 시간이 없는 알림은 호출 오류다 — 조용히 다른 값으로 바꾸지 않는다
        NotificationItem item;
        item._title       = string{ title };
        item._message     = string{ message };
        item._type        = type;
        item._durationSec = durationSec;
        item._elapsedSec  = 0.0f;
        item._progress    = progress;

        _listNotification.push_back( std::move( item ) );
    }

    void EditorNotificationSubsystem::pushRevealable( string_view title, string_view message, NotificationKind type, string_view revealPath, float32 durationSec )
    {
        push( title, message, type, durationSec );
        _listNotification.back()._revealPath = string{ revealPath };
    }

    void EditorNotificationSubsystem::pushPersistent( string_view key, string_view title, string_view message, NotificationKind type, bool bReloadShaders )
    {
        SW_ASSERT( key.empty() == false ); // 열쇠 없는 알림은 닫을 길이 없다
        for ( NotificationItem& item : _listNotification )
        {
            if ( item._key != key )
                continue;
            item._title   = string{ title };
            item._message = string{ message };
            item._type    = type;
            return;
        }
        push( title, message, type );
        NotificationItem& item = _listNotification.back();
        item._key              = string{ key };
        item._bReloadShaders   = bReloadShaders ? SW_TRUE : SW_FALSE;
    }

    void EditorNotificationSubsystem::dismiss( string_view key )
    {
        VectorUtil::removeIf( _listNotification, [key]( const NotificationItem& item )
        { return item._key.empty() == false && item._key == key; } );
    }

    void EditorNotificationSubsystem::update( float32 deltaTime )
    {
        if ( _listNotification.empty() )
            return;

        for ( NotificationItem& item : _listNotification )
        {
            if ( item._key.empty() ) // 열쇠가 있는 알림은 닫힐 때까지 흐려지지 않는다
                item._elapsedSec += deltaTime;
        }

        VectorUtil::removeIf( _listNotification, []( const NotificationItem& item )
        { return item._elapsedSec >= item._durationSec; } );
    }
} // namespace sw::editor
