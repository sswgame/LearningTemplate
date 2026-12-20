/**
 * @file AccountDevExtension.h
 * @brief 계정 키트(서버)의 개발 대체물 확장점입니다 — 개발 티켓 키(티켓 키 환경 변수를 비웠을 때), 가벼운 비밀번호 해시(`_bLightPasswordHash`), 테스트 계정 시드(`_listSeedTestAccount`).
 * @details DevOnline 단위(`AccountOnlineServerKit.cpp`)가 올리고(`DevOnlineExtension.h`), 확장점은 `AccountOnlineServerKit.cpp` 가 정의한다. 단위가 없는 구성(배포)에서
 *          이 설정을 쓰면 기동 오류다 — 비밀번호를 설정 파일에 적는 길 · 공개된 티켓 키를 운영에 남기지 않는다. 같은 모듈(Game_Server_Account) 안에서만 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationSlotFwd.h"

#include "Foundation/Network/Security/NetSecurity.h"

namespace sw
{
    /**
     * @struct AccountDevExtension
     * @brief 계정 키트의 개발 대체물 값입니다. 파일 머리말 참고.
     */
    struct AccountDevExtension
    {
        NetPasswordHashParams _lightPasswordHashParams{}; ///< `_bLightPasswordHash` 가 쓰는 가벼운 Argon2id(테스트 · 부하 봇)
        uint8                 _devTicketKeyByte{ 0 };     ///< 티켓 키 환경 변수를 비웠을 때의 개발 키(모든 바이트 같은 값)

        static SW_DECLARE_REGISTRATION_SLOT( getDevOnline, const AccountDevExtension ); ///< 개발 대체물 칸(`SW_DEFINE_DEV_ONLINE_EXTENSION` 이 정의 — `DevOnlineExtension` 으로 읽는다)
    };
} // namespace sw
