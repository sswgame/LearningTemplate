// ServerSecret — 비밀은 환경 변수에서만 오고, 받는 형식은 지우는 비밀 형식이다(nogpu). 서버 코드라 클라이언트 구성은 이 폴더를 짓지 않는다.
#include "pch.h"

#include "Core/Process/Process.h"
#include "Core/TestFramework/TestFramework.h"

#include "Engine/Config/Server/ServerSecret.h"

/**
 * @brief [ServerConfigTest] 비밀은 환경 변수에서만 — 이름이 비면 비밀 없음, 이름이 있는데 변수가 없으면 실패(로그에는 이름만)
 */
SW_TEST_CASE( ServerConfigTest, SecretComesFromTheEnvironmentOnly )
{
    sw::SecretText secret;
    SW_EXPECT_TRUE( sw::ServerSecret::read( "", secret ) );
    SW_EXPECT_TRUE( secret.empty() );

    SW_EXPECT_LOG( "Server.SecretNotSet" );
    SW_EXPECT_FALSE( sw::ServerSecret::read( "SW_TEST_SECRET_THAT_IS_NOT_SET_7F3A", secret ) );
    SW_EXPECT_TRUE( secret.empty() );
}

/**
 * @brief [ServerConfigTest] 있는 변수는 값 그대로 `SecretText` 에 담기고, 다시 읽어 없으면 앞 값이 남지 않는다
 */
SW_TEST_CASE( ServerConfigTest, SecretIsReadIntoASecretText )
{
    constexpr const utf8* kName = "SW_TEST_SERVER_SECRET_VALUE_7F3B";
    SW_REQUIRE_TRUE( sw::Process::trySetEnvironment( kName, "hunter2-abc" ) );
    sw::SecretText secret;
    SW_EXPECT_TRUE( sw::ServerSecret::read( kName, secret ) );
    SW_EXPECT_TRUE( secret.reveal() == "hunter2-abc" );
    SW_EXPECT_TRUE( sw::Process::tryUnsetEnvironment( kName ) );

    SW_EXPECT_LOG( "Server.SecretNotSet" );
    SW_EXPECT_FALSE( sw::ServerSecret::read( kName, secret ) );
    SW_EXPECT_TRUE( secret.empty() );
}

/**
 * @brief [ServerConfigTest] 켜고 끄는 운영 토큰: 있으면 `SecretText` 에 담고, 없으면 앞 값을 지운 채 false 이며 로그를 남기지 않는다
 */
SW_TEST_CASE( ServerConfigTest, OptionalTokenIsReadIntoASecretText )
{
    constexpr const utf8* kName = "SW_TEST_SERVER_TOKEN_VALUE_7F3C";
    SW_REQUIRE_TRUE( sw::Process::trySetEnvironment( kName, "ops-token-abc" ) );
    sw::SecretText token;
    SW_EXPECT_TRUE( sw::ServerSecret::tryReadNonEmpty( kName, token ) );
    SW_EXPECT_TRUE( token.reveal() == "ops-token-abc" );

    SW_EXPECT_TRUE( sw::Process::tryUnsetEnvironment( kName ) );
    SW_EXPECT_FALSE( sw::ServerSecret::tryReadNonEmpty( kName, token ) );
    SW_EXPECT_TRUE( token.empty() );
    SW_EXPECT_FALSE( sw::ServerSecret::tryReadNonEmpty( "", token ) );
}
