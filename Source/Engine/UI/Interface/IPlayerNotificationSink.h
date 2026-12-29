/**
 * @file IPlayerNotificationSink.h
 * @brief 플레이어에게 짧은 글을 알리는 창구입니다 — 저장 · 게임 흐름이 알림 화면(UI)을 모르고 알립니다. 구현은 `UINotificationSubsystem` 이고, 없으면(UI 를 넣지 않은 하네스) 칸이 비어 알리지 않습니다.
 * @details 서브시스템 칸의 정의는 이 폴더에 있어 UI 폴더를 짓지 않는 구성에서도 칸을 읽는 쪽이 링크됩니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 알림 종류입니다. 겉모습(스타일 클래스 `info`, `achievement`, `warning`, `hint`)과 차례가 다릅니다(힌트는 지금 할 일이라 쌓인 알림보다 먼저 보인다). */
    ENUM()
    enum class UINotificationType : uint8
    {
        Info,        ///< 저장이나 설정 적용, 게임 흐름 같은 알림입니다.
        Achievement, ///< 성취나 퀘스트 갱신입니다.
        Warning,     ///< 다시 시작이 필요하거나 연결이 끊긴 경우입니다.
        Hint,        ///< 튜토리얼 힌트입니다(`[action=이름]` 글리프를 가집니다).
    };

    /** @class IPlayerNotificationSink @brief 플레이어 알림을 받는 쪽입니다. 게임 스레드에서 부릅니다. */
    class SW_API IPlayerNotificationSink
    {
    public:
        virtual ~IPlayerNotificationSink() = default;

        /** @brief @p text(현지화 키 · 메시지 `LocalizedMessage` · 글 그대로 — 그릴 때 풀린다)를 @p duration 동안 @p type 모양으로 알립니다. 같은 글이 떠 있으면 센다. */
        virtual void postNotification( const string& text, Duration duration, UINotificationType type ) = 0;

        SW_SUBSYSTEM_SLOT( IPlayerNotificationSink, Optional, GameVisible );
    };
} // namespace sw
