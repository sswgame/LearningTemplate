/**
 * @file LoginLogicTestAccess.h
 * @brief 로그인 서비스 안을 보는 테스트 창구입니다. `_hashQueue` 를 `PROPERTY( Transient )` 개발 구성 칸으로 읽습니다.
 */
#pragma once
#include "Core/Base/Duration.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogic.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "LoginLogicTestAccess.h is test-only"
#endif

namespace sw
{
    struct LoginLogicTestAccess
    {
        static constexpr const utf8* kHashQueueField        = "_hashQueue";
        static constexpr const utf8* kSettingsField         = "_settings";
        static constexpr const utf8* kAccountToSessionField = "_mapAccountToSession";

        static const LoginLogicDesc& getSettings( const LoginLogic& logic ) { return test::ReflectedFieldRead::readReference<LoginLogicDesc>( logic, kSettingsField ); }
        /** @brief 이 프로세스에 접속해 있는 계정 수입니다. */
        static int32 getOnlineCount( const LoginLogic& logic ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<unordered_map<uint64, uint64>>( logic, kAccountToSessionField ).size() ); }

        /** @brief 도는 비밀번호 해시가 끝나거나 @p timeout 이 지날 때까지 잡니다(작업 풀 일을 돕지 않는다). 완료는 다음 `update` 가 잇는다. */
        static bool waitForPasswordHashes( LoginLogic& logic, Duration timeout )
        {
            return test::ReflectedFieldRead::edit<PasswordHashQueue>( logic, kHashQueueField ).waitForRunning( timeout );
        }
    };
} // namespace sw
