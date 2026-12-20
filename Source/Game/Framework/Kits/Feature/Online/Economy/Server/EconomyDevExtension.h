/**
 * @file EconomyDevExtension.h
 * @brief 경제 키트(서버)의 개발 대체물 확장점입니다 — 영수증 제공자 파일(`_receiptProvidersFile`)에서 고르는 가짜 제공자 종류.
 * @details 개발 기능 DLL `DevFeature_Server_Economy`(`Source/Dev/Features/Economy/Server`)가 가짜 검증기와 함께 종류 이름(`_pKind`)을 올리고(`DevOnlineExtension.h`), 확장점은 `EconomyService.cpp` 가 정의한다.
 *          그 DLL 을 짓지 않는 구성(배포)에는 가짜 코드가 없고 종류 이름도 없어, 제공자 파일의 그 종류는 "모르는 종류" 오류로 기동이 멈춘다. 경제 서비스는 개발 전용 제공자
 *          (`IReceiptValidator::isDevelopmentOnly`)를 가진 레지스트리를 거절한다(2선 방어). 설정 형식(`EconomyKitConfig`)에는 개발 전용 칸이 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationSlotFwd.h"

namespace sw
{
    class IReceiptValidator;

    /**
     * @struct EconomyDevExtension
     * @brief 경제 키트의 개발 대체물 값입니다. 파일 머리말 참고.
     */
    struct SW_KIT_SERVER_API EconomyDevExtension // 칸(`getDevOnline`)이 이 DLL 에 있고 개발 기능 DLL 이 값을 건다
    {
        using CreateFakeReceiptValidatorFunction = unique_ptr<IReceiptValidator> ( * )();

        const utf8*                        _pKind{ nullptr };                       ///< 제공자 파일 항목의 `kind` 로 쓰는 가짜 스토어 이름("fake")
        CreateFakeReceiptValidatorFunction _pCreateFakeReceiptValidator{ nullptr }; ///< 그 종류 항목마다 레지스트리에 올리는 가짜 스토어를 만든다

        static SW_DECLARE_REGISTRATION_SLOT( getDevOnline, const EconomyDevExtension ); ///< 개발 대체물 칸(`SW_DEFINE_DEV_ONLINE_EXTENSION` 이 정의 — `DevOnlineExtension` 으로 읽는다)
    };
} // namespace sw
