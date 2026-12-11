#include "pch.h"

#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include <cstdlib>

namespace sw::editor
{
    namespace
    {
        struct EditorNotificationSubsystemInternal
        {
            /** @brief 개발 명령 notify.push <초> <글> — 알림 하나를 띄운다(시나리오가 토스트가 시간이 지나 사라지는지 본다). */
            static DevCommandResult runPush( const vector<string>& listArgument )
            {
                const bool bEditorActive = editor::isEditorShellActive();
                if ( listArgument.size() < 2 || bEditorActive == false )
                    return DevCommandFailure::invalidArguments();
                float32 durationSec = 0.0f;
                if ( StringUtil::parseFloat( listArgument[0], durationSec ) == false )
                    durationSec = 0.0f; // 숫자가 아니면 아래 검사가 양수가 아니라고 답한다
                if ( durationSec <= 0.0f )
                    return DevCommandFailure::make( "the duration must be a positive number of seconds" );
                StringBuilder<constant::buffer::kMax512> message;
                message.append( listArgument[1] );
                for ( size_t index = 2; index < listArgument.size(); ++index )
                {
                    message.appendFormat( " %#", listArgument[index] );
                }
                editor::getSubsystem<EditorNotificationSubsystem>().push( { "notify.push", message.view(), NotificationKind::Info, Duration::fromSeconds( durationSec ) } );
                return DevCommandReply::ok( "pushed" );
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
        SW_ASSERT( desc._durationSeconds > Duration::zero() );       // 표시 시간이 없는 알림은 호출 오류다 — 조용히 다른 값으로 바꾸지 않는다
        SW_ASSERT( TaskSubsystem::isOnPoolWorkerThread() == false ); // 목록에 잠금이 없다(헤더의 `push` 설명)
        if ( desc._key.empty() == false )
        {
            for ( NotificationItem& item : _listNotification )
            {
                if ( item._key != desc._key )
                    continue;
                item.assignFrom( desc ); // 진행 막대 · 단추도 바뀐다. 지난 시간은 둔다
                return;
            }
        }
        if ( _listNotification.size() >= kMaxNotificationCount )
        {
            // 열쇠 없는 가장 오래된 알림을 먼저 버린다 — 열쇠 있는 알림은 주인이 닫을 때까지 진행을 보여야 한다.
            const NotificationItem* pOldest     = VectorUtil::findIf( _listNotification, []( const NotificationItem& item )
                { return item._key.empty(); } );
            const ptrdiff_t         oldestIndex = pOldest != nullptr ? pOldest - _listNotification.data() : 0;
            _listNotification.erase( _listNotification.begin() + oldestIndex );
        }
        NotificationItem item;
        item.assignFrom( desc );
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
