/**
 * @file LiveOpsDevExtension.h
 * @brief 라이브 운영 키트(서버)의 개발 대체물 확장점입니다 — 가짜 푸시 제공자(`_bFakePush`).
 * @details 개발 기능 DLL `DevFeature_Server_LiveOps`(`Source/Dev/Features/LiveOps/Server`)가 가짜 제공자와 함께 올리고(`DevOnlineExtension.h`), 확장점은 `LiveOpsOnlineServerKit.cpp` 가 정의한다.
 *          그 DLL 을 짓지 않는 구성(배포)에는 가짜 코드가 없고, 거기서 `_bFakePush` 를 켜면 키트 기동 오류다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationSlotFwd.h"

namespace sw
{
    class IPushNotificationProvider;

    /**
     * @struct LiveOpsDevExtension
     * @brief 라이브 운영 키트의 개발 대체물 값입니다. 파일 머리말 참고.
     */
    struct SW_KIT_SERVER_API LiveOpsDevExtension // 칸(`getDevOnline`)이 이 DLL 에 있고 개발 기능 DLL 이 값을 건다
    {
        using CreateFakePushProviderFunction = unique_ptr<IPushNotificationProvider> ( * )();

        CreateFakePushProviderFunction _pCreateFakePushProvider{ nullptr }; ///< `_bFakePush` 가 발송기에 올리는 가짜 제공자("fake")를 만든다

        static SW_DECLARE_REGISTRATION_SLOT( getDevOnline, const LiveOpsDevExtension ); ///< 개발 대체물 칸(`SW_DEFINE_DEV_ONLINE_EXTENSION` 이 정의 — `DevOnlineExtension` 으로 읽는다)
    };
} // namespace sw
