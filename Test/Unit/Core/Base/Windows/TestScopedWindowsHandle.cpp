#include "pch.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/Windows/ScopedWindowsHandle.h"

#include "Framework/TestCaseRegistration.h"

#include <utility>

SW_TEST_FILE_BEGIN( TestScopedWindowsHandle )

// Windows 전용 케이스 — 플랫폼 폴더(`Windows/`)라 Windows 에서만 짓는다(파일 안 `#if` 를 두지 않는다).

namespace
{
    struct TestScopedWindowsHandleInternal
    {
        /** @brief 이름 없는 이벤트를 하나 만듭니다(닫힘을 볼 실제 커널 핸들). */
        static HANDLE makeEvent() { return CreateEventW( nullptr, TRUE, FALSE, nullptr ); }

        /**
         * @brief @p hHandle 이 아직 열려 있는지입니다. 닫힌 핸들은 `GetHandleInformation` 이 실패한다(ERROR_INVALID_HANDLE).
         * @details 닫힌 값을 OS 가 다른 객체에 다시 내주면 열린 것으로 보인다. 케이스는 닫힌 것을 본 뒤 새 핸들을 만들지 않는다.
         */
        static bool isOpen( const HANDLE hHandle )
        {
            DWORD flags = 0;
            return GetHandleInformation( hHandle, &flags ) != FALSE;
        }
    };
} // namespace

/** @brief [ScopedWindowsHandleTest] 소멸자가 닫고, 빈 객체는 아무것도 닫지 않는다. */
SW_TEST_CASE( ScopedWindowsHandleTest, DestructorClosesTheHandle )
{
    using Internal    = TestScopedWindowsHandleInternal;
    const HANDLE hRaw = Internal::makeEvent();
    SW_REQUIRE_TRUE( hRaw != nullptr );
    {
        const sw::ScopedWindowsHandle owner{ hRaw };
        SW_EXPECT_TRUE( owner.isValid() );
        SW_EXPECT_TRUE( owner.get() == hRaw );
        SW_EXPECT_TRUE( Internal::isOpen( hRaw ) );
    }
    SW_EXPECT_FALSE( Internal::isOpen( hRaw ) );

    const sw::ScopedWindowsHandle empty{};
    SW_EXPECT_FALSE( empty.isValid() );
    SW_EXPECT_TRUE( empty.get() == nullptr );
}

/** @brief [ScopedWindowsHandleTest] 이동 생성 뒤 옮긴 쪽은 비고, 받은 쪽이 사라질 때 닫는다. */
SW_TEST_CASE( ScopedWindowsHandleTest, MoveConstructionTransfersOwnership )
{
    using Internal    = TestScopedWindowsHandleInternal;
    const HANDLE hRaw = Internal::makeEvent();
    SW_REQUIRE_TRUE( hRaw != nullptr );

    sw::ScopedWindowsHandle source{ hRaw };
    {
        const sw::ScopedWindowsHandle receiver{ std::move( source ) };
        SW_EXPECT_FALSE( source.isValid() ); // NOLINT(bugprone-use-after-move): 옮긴 쪽이 비었는지가 이 케이스가 보는 것이다
        SW_EXPECT_TRUE( receiver.get() == hRaw );
        SW_EXPECT_TRUE( Internal::isOpen( hRaw ) );
    }
    SW_EXPECT_FALSE( Internal::isOpen( hRaw ) ); // 받은 쪽이 닫았다. 옮긴 쪽은 아직 살아 있다
}

/** @brief [ScopedWindowsHandleTest] 이동 대입은 받는 쪽이 들던 핸들을 닫고 새것을 받는다. 자기 대입은 핸들을 그대로 둔다. */
SW_TEST_CASE( ScopedWindowsHandleTest, MoveAssignmentClosesTheOldHandle )
{
    using Internal    = TestScopedWindowsHandleInternal;
    const HANDLE hOld = Internal::makeEvent();
    const HANDLE hNew = Internal::makeEvent();
    SW_REQUIRE_TRUE( hOld != nullptr && hNew != nullptr );
    {
        sw::ScopedWindowsHandle receiver{ hOld };
        sw::ScopedWindowsHandle source{ hNew };
        receiver = std::move( source );
        SW_EXPECT_FALSE( source.isValid() ); // NOLINT(bugprone-use-after-move): 옮긴 쪽이 비었는지가 이 케이스가 보는 것이다
        SW_EXPECT_TRUE( receiver.get() == hNew );
        SW_EXPECT_FALSE( Internal::isOpen( hOld ) );
        SW_EXPECT_TRUE( Internal::isOpen( hNew ) );

        sw::ScopedWindowsHandle& alias = receiver; // 같은 객체를 가리키는 다른 이름(컴파일러의 자기 이동 경고를 피한다)
        receiver                       = std::move( alias );
        SW_EXPECT_TRUE( receiver.get() == hNew );
        SW_EXPECT_TRUE( Internal::isOpen( hNew ) );
    }
    SW_EXPECT_FALSE( Internal::isOpen( hNew ) );
}

/** @brief [ScopedWindowsHandleTest] `reset` 은 들던 것을 닫고, `release` 는 닫지 않고 내놓는다. */
SW_TEST_CASE( ScopedWindowsHandleTest, ResetClosesAndReleaseDoesNot )
{
    using Internal      = TestScopedWindowsHandleInternal;
    const HANDLE hFirst = Internal::makeEvent();
    const HANDLE hNext  = Internal::makeEvent();
    SW_REQUIRE_TRUE( hFirst != nullptr && hNext != nullptr );

    sw::ScopedWindowsHandle owner{ hFirst };
    owner.reset( hNext );
    SW_EXPECT_FALSE( Internal::isOpen( hFirst ) );
    SW_EXPECT_TRUE( owner.get() == hNext );

    const HANDLE hReleased = owner.release();
    SW_EXPECT_TRUE( hReleased == hNext );
    SW_EXPECT_FALSE( owner.isValid() );
    SW_EXPECT_TRUE( Internal::isOpen( hNext ) ); // 내놓은 핸들은 받은 쪽이 닫는다

    HANDLE hSlot = hReleased;
    sw::ScopedWindowsHandle::closeAndClear( hSlot );
    SW_EXPECT_TRUE( hSlot == nullptr );
    SW_EXPECT_FALSE( Internal::isOpen( hNext ) );
    sw::ScopedWindowsHandle::closeAndClear( hSlot ); // 빈 칸은 그대로다
    SW_EXPECT_TRUE( hSlot == nullptr );

    owner.reset(); // 빈 객체의 reset 은 아무것도 닫지 않는다
    SW_EXPECT_FALSE( owner.isValid() );
}

/** @brief [ScopedWindowsHandleTest] `CreateFileW` 의 실패 값 `INVALID_HANDLE_VALUE` 는 빈 값이 된다(무효 값 둘을 `isValid` 하나로 묻는다). */
SW_TEST_CASE( ScopedWindowsHandleTest, InvalidHandleValueBecomesEmpty )
{
    sw::ScopedWindowsHandle constructed{ INVALID_HANDLE_VALUE };
    SW_EXPECT_FALSE( constructed.isValid() );
    SW_EXPECT_TRUE( constructed.get() == nullptr );

    constructed.reset( INVALID_HANDLE_VALUE );
    SW_EXPECT_FALSE( constructed.isValid() );

    const sw::ScopedWindowsHandle missing{ CreateFileW( L"Z:\\sw-no-such-folder\\sw-no-such-file", GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr ) };
    SW_EXPECT_FALSE( missing.isValid() );
}

SW_TEST_FILE_END()
