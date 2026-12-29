/**
 * @file AccountDevExtension.h
 * @brief 계정 키트(서버)의 개발 대체물 확장점입니다 — 개발 티켓 키(티켓 키 환경 변수를 비웠을 때)와 가벼운 비밀번호 해시(`_bLightPasswordHash`)의 값. 테스트 계정 시드(`_listSeedTestAccount`)도 이 칸이 있어야 쓴다.
 * @details 개발 기능 DLL `DevFeature_Server_Account`(`Source/Dev/Features/Account/Server`)가 값을 올리고(`DevOnlineExtension.h`), 확장점은 `AccountOnlineServerKit.cpp` 가 정의한다.
 *          그 DLL 을 짓지 않는 구성(배포)에는 공개된 티켓 키 바이트와 가벼운 해시 매개변수가 바이너리에 없고, 칸이 비어 이 설정을 쓰면 기동 오류다 —
 *          비밀번호를 설정 파일에 적는 길 · 공개된 티켓 키를 운영에 남기지 않는다. 설정 칸 둘(`_bLightPasswordHash` · `_listSeedTestAccount`)은 `AccountKitConfig` 에 남는다(허브 `_base` 상속 의미가 걸려 있다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationSlotFwd.h"

#include "Foundation/Network/Security/NetSecurityConstant.h"

namespace sw
{
    /**
     * @struct AccountDevExtension
     * @brief 계정 키트의 개발 대체물 값입니다. 파일 머리말 참고.
     */
    struct SW_KIT_SERVER_API AccountDevExtension // 칸(`getDevOnline`)이 이 DLL 에 있고 개발 기능 DLL 이 값을 건다
    {
        NetPasswordHashParams _lightPasswordHashParams{}; ///< `_bLightPasswordHash` 가 쓰는 가벼운 Argon2id(테스트 · 부하 봇)
        uint8                 _devTicketKeyByte{ 0 };     ///< 티켓 키 환경 변수를 비웠을 때의 개발 키(모든 바이트 같은 값)

        static SW_DECLARE_REGISTRATION_SLOT( getDevOnline, const AccountDevExtension ); ///< 개발 대체물 칸(`SW_DEFINE_DEV_ONLINE_EXTENSION` 이 정의 — `DevOnlineExtension` 으로 읽는다)
    };
} // namespace sw
