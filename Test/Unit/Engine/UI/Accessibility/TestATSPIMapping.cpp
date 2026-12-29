#include "pch.h"

#include "Core/Container/EnumArray.h"

#include "Engine/UI/Accessibility/ATSPIMapping.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestATSPIMapping )

using namespace sw;

// 리눅스 AT-SPI 브리지의 순수 규칙 — 역할 · 상태 · 인터페이스가 at-spi2-core 의 번호로 바뀌는지 본다(D-Bus 는 쓰지 않는다).

/**
 * @brief [ATSPIMappingTest] 역할은 AtspiRole 번호로 바뀌고, 읽을 것이 없는 `None` 만 INVALID(0)이며, 모든 역할이 이름을 가진다
 * @details 변이: 단추를 PUSH_BUTTON(43) 이 아닌 번호에 두면 첫 단언이 진다. 새 `AccessibleRole` 을 더하고 매핑을 빠뜨리면 이름 단언이 진다.
 */
SW_TEST_CASE( ATSPIMappingTest, RolesMapToAtspiRoleNumbers )
{
    SW_EXPECT_EQUAL( 43u, ATSPIMapping::getRole( AccessibleRole::Button ) );
    SW_EXPECT_EQUAL( 7u, ATSPIMapping::getRole( AccessibleRole::CheckBox ) );
    SW_EXPECT_EQUAL( 51u, ATSPIMapping::getRole( AccessibleRole::Slider ) );
    SW_EXPECT_EQUAL( 42u, ATSPIMapping::getRole( AccessibleRole::ProgressBar ) );
    SW_EXPECT_EQUAL( 61u, ATSPIMapping::getRole( AccessibleRole::TextInput ) );
    SW_EXPECT_EQUAL( 29u, ATSPIMapping::getRole( AccessibleRole::Text ) );
    SW_EXPECT_EQUAL( 0u, ATSPIMapping::getRole( AccessibleRole::None ) );
    for ( const AccessibleRole role : EnumRange<AccessibleRole>{} )
    {
        if ( role == AccessibleRole::None )
            continue;
        SW_EXPECT_TRUE_MSG( ATSPIMapping::getRole( role ) != 0, ATSPIMapping::getRoleName( role ) );
        SW_EXPECT_TRUE( string_view{ ATSPIMapping::getRoleName( role ) } != "invalid" );
    }
}

/**
 * @brief [ATSPIMappingTest] 상태 비트는 AtspiStateType 번호의 낱말 · 비트로 간다 — 보이는 위젯은 늘 VISIBLE · SHOWING, 꺼지면 ENABLED · SENSITIVE 가 빠진다
 * @details 번호: ENABLED 8, FOCUSABLE 11, FOCUSED 12, PRESSED 20, SENSITIVE 24, SHOWING 25, VISIBLE 30, CHECKABLE 41(낱말 1 의 9), READ_ONLY 43(낱말 1 의 11).
 */
SW_TEST_CASE( ATSPIMappingTest, StatesMapToAtspiStateBits )
{
    const ATSPIMapping::StateSet plain = ATSPIMapping::makeStateSet( AccessibleRole::Button, AccessibleState::Focusable );
    SW_EXPECT_TRUE( ( plain._word[0] & ( 1u << 30 ) ) != 0 ); // VISIBLE
    SW_EXPECT_TRUE( ( plain._word[0] & ( 1u << 25 ) ) != 0 ); // SHOWING
    SW_EXPECT_TRUE( ( plain._word[0] & ( 1u << 8 ) ) != 0 );  // ENABLED
    SW_EXPECT_TRUE( ( plain._word[0] & ( 1u << 24 ) ) != 0 ); // SENSITIVE
    SW_EXPECT_TRUE( ( plain._word[0] & ( 1u << 11 ) ) != 0 ); // FOCUSABLE
    SW_EXPECT_TRUE( ( plain._word[0] & ( 1u << 12 ) ) == 0 ); // FOCUSED 아님

    const ATSPIMapping::StateSet disabled = ATSPIMapping::makeStateSet( AccessibleRole::Button, AccessibleState::Disabled | AccessibleState::Focused | AccessibleState::Pressed );
    SW_EXPECT_TRUE( ( disabled._word[0] & ( 1u << 8 ) ) == 0 );
    SW_EXPECT_TRUE( ( disabled._word[0] & ( 1u << 24 ) ) == 0 );
    SW_EXPECT_TRUE( ( disabled._word[0] & ( 1u << 12 ) ) != 0 ); // FOCUSED
    SW_EXPECT_TRUE( ( disabled._word[0] & ( 1u << 20 ) ) != 0 ); // PRESSED

    const ATSPIMapping::StateSet check = ATSPIMapping::makeStateSet( AccessibleRole::CheckBox, AccessibleState::Checked );
    SW_EXPECT_TRUE( ( check._word[0] & ( 1u << 4 ) ) != 0 ); // CHECKED
    SW_EXPECT_TRUE( ( check._word[1] & ( 1u << 9 ) ) != 0 ); // CHECKABLE(41)
    const ATSPIMapping::StateSet readOnly = ATSPIMapping::makeStateSet( AccessibleRole::ProgressBar, AccessibleState::ReadOnly );
    SW_EXPECT_TRUE( ( readOnly._word[1] & ( 1u << 11 ) ) != 0 ); // READ_ONLY(43)
    const ATSPIMapping::StateSet input = ATSPIMapping::makeStateSet( AccessibleRole::TextInput, AccessibleState::None );
    SW_EXPECT_TRUE( ( input._word[0] & ( 1u << 7 ) ) != 0 ); // EDITABLE
}

/**
 * @brief [ATSPIMappingTest] 인터페이스는 역할이 정한다 — 모두 Component, 단추 · 체크 상자는 Action, 슬라이더 · 진행 막대는 Value
 */
SW_TEST_CASE( ATSPIMappingTest, InterfacesFollowTheRole )
{
    SW_EXPECT_TRUE( ATSPIMapping::getInterfaces( AccessibleRole::Text ) == ( ATSPIInterface::Component ) );
    SW_EXPECT_TRUE( ATSPIMapping::getInterfaces( AccessibleRole::Button ) == ( ATSPIInterface::Component | ATSPIInterface::Action ) );
    SW_EXPECT_TRUE( ATSPIMapping::getInterfaces( AccessibleRole::CheckBox ) == ( ATSPIInterface::Component | ATSPIInterface::Action ) );
    SW_EXPECT_TRUE( ATSPIMapping::getInterfaces( AccessibleRole::Slider ) == ( ATSPIInterface::Component | ATSPIInterface::Value ) );
    SW_EXPECT_TRUE( ATSPIMapping::getInterfaces( AccessibleRole::ProgressBar ) == ( ATSPIInterface::Component | ATSPIInterface::Value ) );
}

SW_TEST_FILE_END()
