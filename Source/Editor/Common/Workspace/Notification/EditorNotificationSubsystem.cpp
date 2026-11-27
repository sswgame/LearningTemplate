#include "pch.h"

#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Common/Workspace/EditorContext.h"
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
                EditorContext* pContext = editor::findSubsystem<EditorContext>();
                if ( listArgument.size() < 2 || pContext == nullptr )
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
                pContext->getSubsystem<EditorNotificationSubsystem>().push( "notify.push", message.view(), NotificationKind::Info, durationSec );
                outReply = "pushed";
                return true;
            }

            /** @brief 감시 값 Editor.NotificationCount — 지금 떠 있는 알림 수입니다. */
            [[nodiscard]] static bool readNotificationCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorContext* pContext = editor::findSubsystem<EditorContext>();
                if ( pContext == nullptr )
                    return false;
                outValue = static_cast<float64>( pContext->getSubsystem<EditorNotificationSubsystem>().getNotifications().size() );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( NotifyPush, "notify.push", "notify.push <seconds> <text>", "Show a toast notification for the given seconds (scenarios check that it goes away)",
                    &EditorNotificationSubsystemInternal::runPush );
    SW_AUTOMATION_WATCH( editorNotificationCount, "Editor.NotificationCount", "Toast notifications on screen now", &EditorNotificationSubsystemInternal::readNotificationCount );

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

    void EditorNotificationSubsystem::update( float32 deltaTime )
    {
        if ( _listNotification.empty() )
            return;

        for ( NotificationItem& item : _listNotification )
        {
            item._elapsedSec += deltaTime;
        }

        VectorUtil::removeIf( _listNotification, []( const NotificationItem& item )
        { return item._elapsedSec >= item._durationSec; } );
    }
} // namespace sw::editor
