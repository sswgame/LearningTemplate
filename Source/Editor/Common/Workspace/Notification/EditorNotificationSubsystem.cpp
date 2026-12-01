#include "pch.h"

#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"

#include "EngineDev/Automation/AutomationWatchRegistration.h"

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
                editor::getSubsystem<EditorNotificationSubsystem>().push( { "notify.push", message.view(), NotificationKind::Info, Duration::fromSeconds( durationSec ) } );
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

    void EditorNotificationSubsystem::push( const EditorNotificationDesc& desc )
    {
        SW_ASSERT( desc._durationSeconds > Duration::zero() ); // 표시 시간이 없는 알림은 호출 오류다 — 조용히 다른 값으로 바꾸지 않는다
        if ( desc._key.empty() == false )
        {
            for ( NotificationItem& item : _listNotification )
            {
                if ( item._key != desc._key )
                    continue;
                item._title   = string{ desc._title };
                item._message = string{ desc._message };
                item._type    = desc._type;
                return;
            }
        }
        NotificationItem item;
        item._title           = string{ desc._title };
        item._message         = string{ desc._message };
        item._type            = desc._type;
        item._durationSeconds = desc._durationSeconds;
        item._elapsed         = Duration::zero();
        item._progress        = desc._progress;
        item._revealPath      = string{ desc._revealPath };
        item._key             = string{ desc._key };
        item._bReloadShaders  = desc._bReloadShaders ? SW_TRUE : SW_FALSE;

        _listNotification.push_back( std::move( item ) );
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

        const Duration delta = Duration::fromSeconds( deltaTime );
        for ( NotificationItem& item : _listNotification )
        {
            if ( item._key.empty() ) // 열쇠가 있는 알림은 닫힐 때까지 흐려지지 않는다
                item._elapsed += delta;
        }

        VectorUtil::removeIf( _listNotification, []( const NotificationItem& item )
        { return item._elapsed >= item._durationSeconds; } );
    }
} // namespace sw::editor
