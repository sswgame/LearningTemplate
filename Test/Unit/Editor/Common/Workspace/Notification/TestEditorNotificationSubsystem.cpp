/**
 * @file TestEditorNotificationSubsystem.cpp
 * @brief 토스트 알림 목록(`EditorNotificationSubsystem`)을 봅니다 — 같은 열쇠로 다시 쌓으면 칸이 모두 바뀌고, 목록은 상한을 넘지 않는다.
 */
#include "pch.h"

#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorNotificationSubsystem )

/**
 * @brief [EditorNotificationTest] 열쇠 있는 알림을 다시 쌓으면 진행 · 탐색기 경로 · 셰이더 단추까지 바뀐다. 결함이면 제목 · 글 · 유형만 바뀌어 진행 막대가 멈춰 보였다
 */
SW_TEST_CASE( EditorNotificationTest, KeyedPushUpdatesEveryField )
{
    sw::editor::EditorNotificationSubsystem notifications;
    sw::editor::EditorNotificationDesc      desc{ "Bake", "starting", sw::editor::NotificationKind::Info };
    desc._key      = "bake";
    desc._progress = 0.2f;
    notifications.push( desc );

    desc._message        = "done";
    desc._type           = sw::editor::NotificationKind::Success;
    desc._progress       = 0.8f;
    desc._revealPath     = "C:/Out/bake";
    desc._bReloadShaders = true;
    notifications.push( desc );

    SW_REQUIRE_EQUAL( size_t{ 1 }, notifications.getNotifications().size() );
    const sw::editor::NotificationItem& item = notifications.getNotifications()[0];
    SW_EXPECT_TRUE( item._message == "done" );
    SW_EXPECT_TRUE( item._type == sw::editor::NotificationKind::Success );
    SW_EXPECT_NEAR( 0.8f, item._progress, 1.0e-6f );
    SW_EXPECT_TRUE( item._revealPath == "C:/Out/bake" );
    SW_EXPECT_TRUE( item._bReloadShaders == SW_TRUE );
}

/**
 * @brief [EditorNotificationTest] 상한을 넘게 쌓으면 열쇠 없는 가장 오래된 알림부터 버리고, 열쇠 있는 알림은 남는다. 결함이면 목록이 끝없이 자랐다
 */
SW_TEST_CASE( EditorNotificationTest, ListIsCappedKeepingKeyedItems )
{
    sw::editor::EditorNotificationSubsystem notifications;
    sw::editor::EditorNotificationDesc      keyed{ "Bake", "running", sw::editor::NotificationKind::Info };
    keyed._key = "bake";
    notifications.push( keyed );
    notifications.push( { "First", "first plain", sw::editor::NotificationKind::Info } );
    for ( size_t index = 0; index < sw::editor::EditorNotificationSubsystem::kMaxNotificationCount; ++index )
    {
        notifications.push( { "Plain", "plain", sw::editor::NotificationKind::Info } );
    }

    const sw::vector<sw::editor::NotificationItem>& listItem = notifications.getNotifications();
    SW_REQUIRE_EQUAL( sw::editor::EditorNotificationSubsystem::kMaxNotificationCount, listItem.size() );
    SW_EXPECT_TRUE( listItem[0]._key == "bake" );
    for ( const sw::editor::NotificationItem& item : listItem )
    {
        SW_EXPECT_FALSE( item._message == "first plain" ); // 열쇠 없는 가장 오래된 알림이 먼저 버려졌다
    }
}

SW_TEST_FILE_END()
