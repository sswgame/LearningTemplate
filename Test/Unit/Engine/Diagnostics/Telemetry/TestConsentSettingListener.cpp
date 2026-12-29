// ConsentSettingListener — 사용자 설정 하나를 동의 값으로 잇는 형식이 확정 값만 알리고, 읽지 못한 값은 가장 좁은 동의로 알리는지(nogpu).
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/Diagnostics/Telemetry/ConsentSettingListener.h"
#include "Engine/Diagnostics/Telemetry/CrashReportSubsystem.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Gameplay/UserSettings/UserSettingsSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestConsentSettingListener )

using namespace sw;

namespace
{
    constexpr const char* kSchemaXML = "<UserSettingsSchema owner=\"engine\" version=\"1\"><Category id=\"privacy\"/>"
                                       "<Setting id=\"telemetry.crashReports\" category=\"privacy\" type=\"Enum\" default=\"local\">"
                                       "<Option value=\"local\"/><Option value=\"ask\"/><Option value=\"send\"/></Setting>"
                                       "</UserSettingsSchema>";
} // namespace

/**
 * @brief [ConsentLinkTest] 잇는 순간 지금 값을 알리고, 보류 값은 알리지 않으며 적용한 값만 알린다. 끊은 뒤로는 알리지 않는다
 */
SW_TEST_CASE( ConsentLinkTest, NotifiesAppliedValueOnly )
{
    UserSettingsSubsystem settings;
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( settings, kSchemaXML, "test" ) );

    vector<CrashReportConsent>      listConsent;
    ConsentSettingListener<CrashReportConsent> link{ CrashReportSubsystem::kConsentSettingID, &CrashReportSubsystem::parseCrashReportConsent, CrashReportConsent::Local,
                                          [&listConsent]( CrashReportConsent consent ) { listConsent.push_back( consent ); } };
    link.link( settings );
    SW_REQUIRE_TRUE( listConsent.size() == 1 );
    SW_EXPECT_TRUE( listConsent[0] == CrashReportConsent::Local );

    SW_REQUIRE_TRUE( settings.setPendingValue( hashed_string( CrashReportSubsystem::kConsentSettingID ), "send" ) == UserSettingSetResult::Accepted );
    SW_EXPECT_TRUE( listConsent.size() == 1 ); // 메뉴에서 바꾸는 중인 값은 동의가 아니다
    (void)settings.applyPending();
    SW_REQUIRE_TRUE( listConsent.size() == 2 );
    SW_EXPECT_TRUE( listConsent[1] == CrashReportConsent::Send );

    link.unlink();
    SW_REQUIRE_TRUE( settings.setPendingValue( hashed_string( CrashReportSubsystem::kConsentSettingID ), "ask" ) == UserSettingSetResult::Accepted );
    (void)settings.applyPending();
    SW_EXPECT_TRUE( listConsent.size() == 2 );
}

/**
 * @brief [ConsentLinkTest] 읽지 못한 값 · 없는 설정은 생성자가 받은 가장 좁은 동의로 알린다
 */
SW_TEST_CASE( ConsentLinkTest, UnreadableValueIsNarrowest )
{
    UserSettingsSubsystem settings;
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( settings, kSchemaXML, "test" ) );
    SW_REQUIRE_TRUE( settings.setPendingValue( hashed_string( CrashReportSubsystem::kConsentSettingID ), "send" ) == UserSettingSetResult::Accepted );
    (void)settings.applyPending();

    vector<uint8>     listConsent;
    ConsentSettingListener<bool> notBool{ CrashReportSubsystem::kConsentSettingID, &StringUtil::tryParseBool, false, [&listConsent]( bool bConsent ) { listConsent.push_back( bConsent ? 1 : 0 ); } };
    notBool.link( settings ); // "send" 는 참 · 거짓으로 읽히지 않는다
    ConsentSettingListener<bool> missing{ "telemetry.missing", &StringUtil::tryParseBool, false, [&listConsent]( bool bConsent ) { listConsent.push_back( bConsent ? 1 : 0 ); } };
    missing.link( settings );
    SW_REQUIRE_TRUE( listConsent.size() == 2 );
    SW_EXPECT_TRUE( listConsent[0] == 0 );
    SW_EXPECT_TRUE( listConsent[1] == 0 );
}

SW_TEST_FILE_END()
