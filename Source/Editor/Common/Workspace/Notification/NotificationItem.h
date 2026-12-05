/**
 * @file NotificationItem.h
 * @brief 토스트 알림 하나의 값입니다 — `EditorNotificationSubsystem` 가 쌓고 `EditorNotificationView` 가 그린다.
 * @details 목록의 주인에서 값만 떼어 냈다 — MVVM View 가 서브시스템 헤더를 보지 않고 그리게.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 알림 유형입니다. 색은 토스트의 테두리와 제목이 함께 쓴다. */
    ENUM()
    enum class NotificationKind : uint8
    {
        Info    ENUMERATOR( Color = "Signal.Info" ) = 0,
        Success ENUMERATOR( Color = "Signal.Success" ),
        Warning ENUMERATOR( Color = "Signal.Warning" ),
        Error   ENUMERATOR( Color = "Signal.Error" )
    };

    /**
     * @brief 알림 하나를 쌓는 인자입니다. `EditorNotificationSubsystem::push` 하나가 받는다(언리얼 `FNotificationInfo` 자리).
     * @details 흔한 알림은 `push( { 제목, 글, 유형 } )` 처럼 앞 칸만 채운다. 탐색기 단추 · 열쇠는 변수로 만든 뒤 그 칸을 채운다.
     *          글은 빌려 쓰고 `push` 가 복사한다.
     */
    struct EditorNotificationDesc
    {
        string_view      _title;
        string_view      _message;
        NotificationKind _type{ NotificationKind::Info };
        Duration         _durationSeconds{ Duration::fromSeconds( 4 ) }; ///< 0 보다 커야 한다(`push` 가 단언). 열쇠가 있으면 시간으로 닫지 않는다
        float32          _progress{ -1.0f };                             ///< 0.0 ~ 1.0 이면 프로그레스 바 표시, 음수면 미표시
        string_view      _revealPath{};                                  ///< 비어 있지 않으면 "Show in Explorer" 단추가 이 절대 경로를 연다(이 토스트만 마우스를 받는다)
        string_view      _key{};                                         ///< 비어 있지 않으면 시간으로 닫지 않는다. 같은 열쇠가 떠 있으면 그 알림의 칸을 모두 이 값으로 바꾼다
        bool             _bReloadShaders{ false };                       ///< 켜면 "Compile" 단추가 셰이더 재컴파일 묶음을 다시 돌린다
    };

    /**
     * @brief 떠 있는 토스트 알림 하나입니다. `EditorNotificationDesc` 의 칸을 소유한 글로 들고, 지난 시간을 더 든다.
     * @details 인자는 글을 빌리고(호출처가 임시 글을 넘긴다) 목록은 떠 있는 동안 글을 가져야 해서 형식이 둘이다. 칸을 옮기는 곳은 `assignFrom` 하나다.
     */
    struct NotificationItem
    {
        string           _title;
        string           _message;
        NotificationKind _type{ NotificationKind::Info };
        Duration         _durationSeconds{ Duration::fromSeconds( 4 ) }; ///< 0 보다 커야 한다(`push` 가 단언)
        Duration         _elapsed{ Duration::zero() };
        float32          _progress{ -1.0f };          ///< 0.0 ~ 1.0 이면 프로그레스 바 표시, 음수면 미표시
        string           _revealPath;                 ///< 비어 있지 않으면 "Show in Explorer" 단추가 이 절대 경로를 연다
        string           _key;                        ///< 비어 있지 않으면 시간으로 닫지 않는 알림이다 — 같은 열쇠로 다시 쌓으면 바뀌고 `EditorNotificationSubsystem::dismiss` 나 닫기 단추가 닫는다
        uint8            _bReloadShaders{ SW_FALSE }; ///< 켜졌으면 "Compile" 단추가 셰이더 재컴파일 묶음을 다시 돌린다(`EditorStatusViewModel::reloadShaders`)

        /** @brief @p desc 의 칸을 모두 옮깁니다(지난 시간은 그대로). 새로 쌓을 때와 같은 열쇠로 다시 쌓을 때 함께 쓴다. */
        void assignFrom( const EditorNotificationDesc& desc )
        {
            _title           = string{ desc._title };
            _message         = string{ desc._message };
            _type            = desc._type;
            _durationSeconds = desc._durationSeconds;
            _progress        = desc._progress;
            _revealPath      = string{ desc._revealPath };
            _key             = string{ desc._key };
            _bReloadShaders  = desc._bReloadShaders ? SW_TRUE : SW_FALSE;
        }
    };
} // namespace sw::editor
