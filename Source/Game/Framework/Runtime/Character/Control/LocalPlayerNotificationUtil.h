/**
 * @file LocalPlayerNotificationUtil.h
 * @brief 어떤 폰을 조종하는 이 월드 로컬 플레이어의 화면에 알림(`IPlayerNotificationSink`)을 띄웁니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"

#include "Engine/UI/Interface/IPlayerNotificationSink.h"

namespace sw
{
    class GameObject;

    /** @struct LocalPlayerNotificationUtil @brief 플레이어 한 명의 화면 일인 알림의 판정과 전달입니다. 게임 스레드에서 부릅니다. */
    struct SW_GAME_API LocalPlayerNotificationUtil
    {
        /**
         * @brief @p target 이 로컬 플레이어의 것이면 @p text 를 알립니다.
         * @details 넷 월드에서는 이 월드의 로컬 플레이어가 조종하는 폰만 띄운다(언리얼 `IsLocallyControlled`). 남의 폰이거나 알림 화면이 없으면(서버) false 입니다.
         */
        static bool post( const GameObject& target, const string& text, Duration duration, PlayerNotificationType type );
    };
} // namespace sw
