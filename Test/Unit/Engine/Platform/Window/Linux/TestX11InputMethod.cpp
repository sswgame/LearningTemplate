// X11InputMethodTest — XIM 조합 글(multi_byte)은 로캘 인코딩이라 로캘 변환으로 UTF-8 로 바꾼다(nogpu, Linux 클라이언트 빌드만).
#include "pch.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/ScopedRollback.h"

#include "Engine/Platform/Window/Linux/X11InputMethod.h"

#include "Framework/TestCaseRegistration.h"

#include <clocale>

SW_TEST_FILE_BEGIN( TestX11InputMethod )

using namespace sw;

/** @brief [X11InputMethodTest] UTF-8 로캘의 한글 조합 글은 그대로 UTF-8 이고, 로캘에서 틀린 바이트는 오류로 멈춘다(그 앞까지만 붙는다) */
SW_TEST_CASE( X11InputMethodTest, PreeditTextIsDecodedWithTheLocale )
{
    const string previousLocale{ std::setlocale( LC_CTYPE, nullptr ) };
    const ScopeExit restoreLocale{ [&previousLocale]() { (void)std::setlocale( LC_CTYPE, previousLocale.c_str() ); } };
    SW_REQUIRE_TRUE_MSG( std::setlocale( LC_CTYPE, "C.UTF-8" ) != nullptr, "the C.UTF-8 locale is part of glibc 2.35+ - the Linux test machine must have it" );

    string text;
    SW_EXPECT_TRUE( X11InputMethod::appendLocaleText( "\xEA\xB0\x80\xEB\x82\x98", text ) ); // 가나
    SW_EXPECT_EQUAL( string( "\xEA\xB0\x80\xEB\x82\x98" ), text );

    SW_EXPECT_LOG( "X11InputMethod.BadLocaleText" );
    string broken;
    SW_EXPECT_FALSE( X11InputMethod::appendLocaleText( "a\xFF"
                                                       "b",
                                                       broken ) );
    SW_EXPECT_EQUAL( string( "a" ), broken );
}

SW_TEST_FILE_END()
