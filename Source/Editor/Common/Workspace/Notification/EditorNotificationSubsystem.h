/**
 * @file EditorNotificationSubsystem.h
 * @brief 에디터 토스트 알림 큐입니다(에디터 범위 소유, ImGui 없음). 그리기는 `EditorNotificationView` 가 합니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"

#include "Editor/Common/EditorExports.h"
#include "Editor/Common/EditorSubsystem.h"
#include "Editor/Common/Workspace/Notification/NotificationItem.h"

namespace sw::editor
{
    /**
     * @class EditorNotificationSubsystem
     * @brief 화면 오른쪽 아래에 뜨는 토스트 알림과 진행 막대의 목록입니다. 커맨드 · 작업 공간은 이것에 쌓기만 하고, 셸이 프레임마다
     *        `update` 로 시간을 진행한 뒤 `EditorNotificationView::draw` 로 그립니다.
     */
    class SW_EDITOR_API EditorNotificationSubsystem : public EditorSubsystem
    {
    public:
        EditorNotificationSubsystem()                                                = default;
        EditorNotificationSubsystem( const EditorNotificationSubsystem& )            = delete;
        EditorNotificationSubsystem& operator=( const EditorNotificationSubsystem& ) = delete;
        ~EditorNotificationSubsystem() override                                      = default;

        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        static constexpr const utf8* kSubsystemName = "EditorNotificationSubsystem";
        const utf8*                  getSubsystemName() const override { return kSubsystemName; }
        void                         resetToFreshEditor() override { clear(); }

        /**
         * @brief 알림을 하나 쌓습니다. 메인 스레드에서만 부릅니다.
         * @details 표시 시간은 0 보다 커야 합니다(아니면 단언하며, 다른 값으로 바꿔 쓰지 않습니다). 탐색기 단추 · 열쇠 있는 알림도
         *          이 입구로 쌓고 인자의 칸이 가른다(`EditorNotificationDesc`).
         *          목록에는 락이 없습니다. `update` 와 그리기가 프레임마다 같은 벡터를 순회하고 지우므로, 다른 스레드에서 push
         *          하면 순회 중 재할당으로 죽습니다. 백그라운드에서 알리고 싶으면 결과를 큐에 담아 메인 스레드에서 꺼내 push
         *          하십시오(`EditorBackgroundJob` 의 publish 방식. 파일 대화 상자는 `FileUtil::pollFileDialogResults` 가 그렇게
         *          넘겨줍니다).
         */
        void push( const EditorNotificationDesc& desc );
        /** @brief 열쇠 @p key 의 알림을 닫습니다. 없으면 아무것도 하지 않습니다. */
        void dismiss( string_view key );
        /** @brief 시간을 @p deltaTime 초 진행하고 표시 시간이 끝난 알림을 지웁니다(열쇠가 있는 알림은 남는다). */
        void update( float32 deltaTime );
        void clear() { _listNotification.clear(); }

        /** @brief 지금 떠 있는 알림입니다(쌓인 순서). */
        const vector<NotificationItem>& getNotifications() const { return _listNotification; }

    private:
        vector<NotificationItem> _listNotification;
    };
} // namespace sw::editor
