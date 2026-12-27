// ServerSecret — 비밀은 환경 변수에서만 오고, 받는 형식은 지우는 비밀 형식이다(nogpu). 서버 코드라 클라이언트 구성은 이 폴더를 짓지 않는다.
#include "pch.h"

#include "Core/Base/ReadResult.h"
#include "Core/Process/Process.h"

#include "Engine/System/Config/Server/ServerSecret.h"

#include "Framework/TestCaseRegistration.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"

SW_TEST_FILE_BEGIN( TestServerSecret )

/**
 * @brief [ServerSecretTest] 비밀은 환경 변수에서만 — 이름이 비면 비밀 없음, 이름이 있는데 변수가 없으면 실패(로그에는 이름만)
 */
SW_TEST_CASE( ServerSecretTest, SecretComesFromTheEnvironmentOnly )
{
    sw::SecretText secret;
    SW_EXPECT_TRUE( sw::ServerSecret::read( "", sw::Requirement::Optional, secret ) );
    SW_EXPECT_TRUE( secret.empty() );

    SW_EXPECT_LOG( "Server.SecretNotSet" );
    SW_EXPECT_FALSE( sw::ServerSecret::read( "SW_TEST_SECRET_THAT_IS_NOT_SET_7F3A", sw::Requirement::Optional, secret ) );
    SW_EXPECT_TRUE( secret.empty() );
}

/**
 * @brief [ServerSecretTest] 있는 변수는 값 그대로 `SecretText` 에 담기고, 다시 읽어 없으면 앞 값이 남지 않는다
 */
SW_TEST_CASE( ServerSecretTest, SecretIsReadIntoASecretText )
{
    constexpr const utf8* kName = "SW_TEST_SERVER_SECRET_VALUE_7F3B";
    SW_REQUIRE_TRUE( sw::Process::trySetEnvironment( kName, "hunter2-abc" ) );
    sw::SecretText secret;
    SW_EXPECT_TRUE( sw::ServerSecret::read( kName, sw::Requirement::Optional, secret ) );
    SW_EXPECT_TRUE( secret.reveal() == "hunter2-abc" );
    SW_EXPECT_TRUE( sw::Process::tryUnsetEnvironment( kName ) );

    SW_EXPECT_LOG( "Server.SecretNotSet" );
    SW_EXPECT_FALSE( sw::ServerSecret::read( kName, sw::Requirement::Optional, secret ) );
    SW_EXPECT_TRUE( secret.empty() );
}

/**
 * @brief [ServerSecretTest] 꼭 있어야 하는 비밀(`Required`)은 이름이 비어도 실패다(`Optional` 은 비밀 없음으로 받는다)
 */
SW_TEST_CASE( ServerSecretTest, RequiredSecretRejectsAnEmptyName )
{
    constexpr const utf8* kName = "SW_TEST_SERVER_SECRET_REQUIRED_7F3C";
    sw::SecretText        secret;
    SW_EXPECT_FALSE( sw::ServerSecret::read( "", sw::Requirement::Required, secret ) );
    SW_EXPECT_TRUE( secret.empty() );

    SW_REQUIRE_TRUE( sw::Process::trySetEnvironment( kName, "key-abc" ) );
    SW_EXPECT_TRUE( sw::ServerSecret::read( kName, sw::Requirement::Required, secret ) );
    SW_EXPECT_TRUE( secret.reveal() == "key-abc" );
    SW_EXPECT_TRUE( sw::Process::tryUnsetEnvironment( kName ) );

    SW_EXPECT_LOG( "Server.SecretNotSet" );
    SW_EXPECT_FALSE( sw::ServerSecret::read( kName, sw::Requirement::Required, secret ) );
    SW_EXPECT_TRUE( secret.empty() );
}

SW_TEST_FILE_END()
