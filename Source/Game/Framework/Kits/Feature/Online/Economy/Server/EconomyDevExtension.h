/**
 * @file EconomyDevExtension.h
 * @brief 경제 키트(서버)의 개발 대체물 확장점입니다 — 가짜 영수증 검증 제공자(`_bFakeReceipts`).
 * @details 개발 기능 DLL `DevFeature_Server_Economy`(`Source/Dev/Features/Economy/Server`)가 가짜 검증기와 함께 올리고(`DevOnlineExtension.h`), 확장점은 `EconomyService.cpp` 가 정의한다.
 *          그 DLL 을 짓지 않는 구성(배포)에는 가짜 코드가 없다. 거기서 `_bFakeReceipts` 를 켜면 키트 기동 오류이고, 경제 서비스는 개발 전용 제공자
 *          (`IReceiptValidator::isDevelopmentOnly`)를 가진 레지스트리를 거절한다(2선 방어).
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

        CreateFakeReceiptValidatorFunction _pCreateFakeReceiptValidator{ nullptr }; ///< `_bFakeReceipts` 가 레지스트리에 올리는 가짜 스토어("fake")를 만든다

        static SW_DECLARE_REGISTRATION_SLOT( getDevOnline, const EconomyDevExtension ); ///< 개발 대체물 칸(`SW_DEFINE_DEV_ONLINE_EXTENSION` 이 정의 — `DevOnlineExtension` 으로 읽는다)
    };
} // namespace sw
