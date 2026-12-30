#include "pch.h"

#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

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
                EditorNotificationSubsystem* const pNotifications = editor::EditorSubsystem::findSubsystem<EditorNotificationSubsystem>();
                if ( pNotifications == nullptr )
                    return DevCommandFailure::invalidArguments();
                float32 durationSec = 0.0f;
                if ( StringUtil::parseFloat( listArgument[0], durationSec ) == false )
                    durationSec = 0.0f; // 숫자가 아니면 아래 검사가 양수가 아니라고 답한다
                if ( durationSec <= 0.0f )
                    return DevCommandFailure::make( "the duration must be a positive number of seconds" );
                StringBuilder<constant::buffer::kMax512> message;
                StringUtil::appendJoined( message, span<const string>( listArgument ).subspan( 1 ), " " );
                EditorNotificationDesc desc{ "notify.push", message.view(), NotificationType::Info };
                desc._duration = Duration::fromSeconds( durationSec );
                pNotifications->push( desc );
                return DevCommandReply::ok( "pushed" );
            }

            /** @brief 감시 값 Editor.NotificationCount — 지금 떠 있는 알림 수입니다. */
            [[nodiscard]] static bool tryGetNotificationCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorNotificationSubsystem* const pNotifications = editor::EditorSubsystem::findSubsystem<EditorNotificationSubsystem>();
                if ( pNotifications == nullptr )
                    return false;
                outValue = static_cast<float64>( pNotifications->getNotifications().size() );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( NotifyPush, "notify.push", "notify.push <seconds> <text...>", "Show a toast notification for the given seconds (scenarios check that it goes away)",
                    &EditorNotificationSubsystemInternal::runPush );
    SW_AUTOMATION_WATCH( editorNotificationCount, "Editor.NotificationCount", "Toast notifications on screen now", &EditorNotificationSubsystemInternal::tryGetNotificationCount, Simulation );

    void EditorNotificationSubsystem::push( const EditorNotificationDesc& desc )
    {
        SW_ASSERT( desc._duration > Duration::zero() );              // 표시 시간이 없는 알림은 호출 오류다 — 조용히 다른 값으로 바꾸지 않는다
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
            VectorUtil::removeAt( _listNotification, oldestIndex );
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
        { return item._elapsed >= item._duration; } );
    }

    SW_EDITOR_SUBSYSTEM( EditorNotificationSubsystem );
} // namespace sw::editor
