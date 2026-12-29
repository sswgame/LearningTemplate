// Process 환경 변수 — 환경 변수의 세 상태(없음 · 빈 값 · 값)를 가르고, 덮어쓰기 · 지우기 · UTF-8 값 왕복, 잘못된 이름 거절.
#include "pch.h"

#include "Core/Process/Process.h"

#include "Framework/ScopedEnvironmentVariable.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Process/ProcessTestAccess.h"

SW_TEST_FILE_BEGIN( TestProcessEnvironment )

using namespace sw;

namespace
{
    constexpr const utf8* kProcessEnvironmentTestVariable = "SW_TEST_PROCESS_ENVIRONMENT_VARIABLE";
} // namespace

/**
 * @brief `tryRead` 는 빈 값을 정해진 값으로, `tryReadNonEmpty` 는 없음과 같게 읽는다.
 */
SW_TEST_CASE( ProcessEnvironmentTest, DistinguishesUnsetEmptyAndSet )
{
    const test::ScopedEnvironmentVariable restore{ kProcessEnvironmentTestVariable };
    string                    value{ "stale" };

    SW_REQUIRE_TRUE( Process::tryUnsetEnvironment( kProcessEnvironmentTestVariable ) );
    SW_EXPECT_FALSE( Process::tryReadEnvironment( kProcessEnvironmentTestVariable, value ) );
    SW_EXPECT_TRUE( value.empty() ); // 없으면 출력도 비운다
    SW_EXPECT_FALSE( Process::tryReadEnvironmentNonEmpty( kProcessEnvironmentTestVariable, value ) );

    SW_REQUIRE_TRUE( Process::trySetEnvironment( kProcessEnvironmentTestVariable, "" ) );
    value = "stale";
    SW_EXPECT_TRUE( Process::tryReadEnvironment( kProcessEnvironmentTestVariable, value ) ); // 빈 값은 정해진 값이다
    SW_EXPECT_TRUE( value.empty() );
    SW_EXPECT_FALSE( Process::tryReadEnvironmentNonEmpty( kProcessEnvironmentTestVariable, value ) ); // 빈 값은 값이 아니다

    SW_REQUIRE_TRUE( Process::trySetEnvironment( kProcessEnvironmentTestVariable, "value 1" ) );
    SW_EXPECT_TRUE( Process::tryReadEnvironment( kProcessEnvironmentTestVariable, value ) );
    SW_EXPECT_EQUAL( string( "value 1" ), value );
    SW_EXPECT_TRUE( Process::tryReadEnvironmentNonEmpty( kProcessEnvironmentTestVariable, value ) );
}

/**
 * @brief 다시 정하면 새 값이 읽히고 지우면 없어지며, 한글 값도 UTF-8 로 돌아온다(Windows 에서 CRT `getenv`(ANSI)로 읽으면 깨진다).
 */
SW_TEST_CASE( ProcessEnvironmentTest, SetOverwritesUnsetRemovesAndKeepsUTF8 )
{
    const test::ScopedEnvironmentVariable restore{ kProcessEnvironmentTestVariable };
    string                    value;

    SW_REQUIRE_TRUE( Process::trySetEnvironment( kProcessEnvironmentTestVariable, "first" ) );
    SW_REQUIRE_TRUE( Process::trySetEnvironment( kProcessEnvironmentTestVariable, "second" ) );
    SW_REQUIRE_TRUE( Process::tryReadEnvironment( kProcessEnvironmentTestVariable, value ) );
    SW_EXPECT_EQUAL( string( "second" ), value );

    SW_REQUIRE_TRUE( Process::trySetEnvironment( kProcessEnvironmentTestVariable, "" ) ); // 값이 있던 변수를 빈 값으로 — 옛 값이 남지 않는다
    SW_REQUIRE_TRUE( Process::tryReadEnvironment( kProcessEnvironmentTestVariable, value ) );
    SW_EXPECT_TRUE( value.empty() );

    SW_REQUIRE_TRUE( Process::tryUnsetEnvironment( kProcessEnvironmentTestVariable ) );
    SW_EXPECT_FALSE( Process::tryReadEnvironment( kProcessEnvironmentTestVariable, value ) );
    SW_EXPECT_TRUE( Process::tryUnsetEnvironment( kProcessEnvironmentTestVariable ) ); // 없던 변수를 지워도 성공이다

    const utf8* const pKoreanValue = "경로/폴더";
    SW_REQUIRE_TRUE( Process::trySetEnvironment( kProcessEnvironmentTestVariable, pKoreanValue ) );
    SW_REQUIRE_TRUE( Process::tryReadEnvironment( kProcessEnvironmentTestVariable, value ) );
    SW_EXPECT_EQUAL( string( pKoreanValue ), value );
}

/**
 * @brief 이름이 비었거나 `=` 를 품으면 거절한다 — 읽기는 false, 정하기 · 지우기도 false.
 */
SW_TEST_CASE( ProcessEnvironmentTest, RejectsInvalidNames )
{
    string value{ "stale" };
    SW_EXPECT_FALSE( Process::tryReadEnvironment( "", value ) );
    SW_EXPECT_TRUE( value.empty() );
    SW_EXPECT_FALSE( Process::tryReadEnvironment( "A=B", value ) );
    SW_EXPECT_FALSE( Process::trySetEnvironment( "", "x" ) );
    SW_EXPECT_FALSE( Process::trySetEnvironment( "A=B", "x" ) );
    SW_EXPECT_FALSE( Process::tryUnsetEnvironment( "" ) );
    SW_EXPECT_FALSE( ProcessTestAccess::isValidEnvironmentName( "" ) );
    SW_EXPECT_FALSE( ProcessTestAccess::isValidEnvironmentName( "A=B" ) );
    SW_EXPECT_TRUE( ProcessTestAccess::isValidEnvironmentName( "PATH" ) );
}

SW_TEST_FILE_END()
