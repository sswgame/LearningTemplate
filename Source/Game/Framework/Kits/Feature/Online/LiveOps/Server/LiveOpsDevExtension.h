/**
 * @file LiveOpsDevExtension.h
 * @brief 라이브 운영 키트(서버)의 개발 대체물 확장점입니다 — 푸시 제공자 파일(`_pushProvidersFile`)에서 고르는 가짜 제공자 종류.
 * @details 개발 기능 DLL `DevFeature_Server_LiveOps`(`Source/Dev/Features/LiveOps/Server`)가 가짜 제공자와 함께 종류 이름(`_pKind`)을 올리고(`DevOnlineExtension.h`), 확장점은 `LiveOpsOnlineServerKit.cpp` 가 정의한다.
 *          그 DLL 을 짓지 않는 구성(배포)에는 가짜 코드가 없고 종류 이름도 없어, 제공자 파일의 그 종류는 "모르는 종류" 오류로 기동이 멈춘다. 설정 형식(`LiveOpsKitConfig`)에는 개발 전용 칸이 없다.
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

        const utf8*                    _pKind{ nullptr };                   ///< 제공자 파일 항목의 `kind` 로 쓰는 가짜 제공자 이름("fake")
        CreateFakePushProviderFunction _pCreateFakePushProvider{ nullptr }; ///< 그 종류 항목마다 발송기에 올리는 가짜 제공자를 만든다

        static SW_DECLARE_REGISTRATION_SLOT( getDevOnline, const LiveOpsDevExtension ); ///< 개발 대체물 칸(`SW_DEFINE_DEV_ONLINE_EXTENSION` 이 정의 — `DevOnlineExtension` 으로 읽는다)
    };
} // namespace sw
