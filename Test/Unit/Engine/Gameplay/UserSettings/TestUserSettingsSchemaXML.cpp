// UserSettingsSchema — 정의 구조체를 스키마로 읽기: 이름 · 열거자 · 기본값 · 작은 문법 칸 · 칸 오류(nogpu).
#include "pch.h"

#include "Engine/Gameplay/UserSettings/HardwareDetectionResult.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUserSettingsSchemaXML )

/**
 * @brief [UserSettingsSchemaXMLTest] 설정 · 선택지 · 품질 번들 · 판 올림을 정의 구조체의 PROPERTY 로 읽는다(작은 문법 칸 target · enabledWhen · platforms 는 손으로)
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, ReadsDefinitionsThroughSchemas )
{
    sw::UserSettingsSchema schema;
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\" version=\"3\">"
                                                  "<Category id=\"audio\" text=\"Menu.Audio\"/>"
                                                  "<Setting id=\"audio.master\" category=\"audio\" type=\"Float\" default=\"0.50\" min=\"0\" max=\"1\" step=\"0.1\" apply=\"Immediate\"/>"
                                                  "<Setting id=\"audio.mode\" category=\"audio\" type=\"Enum\" default=\"stereo\" enabledWhen=\"audio.master!=0\" platforms=\"windows\">"
                                                  "<Option value=\"stereo\" text=\"Menu.Stereo\"/><Option value=\"surround\"/></Setting>"
                                                  "<Upgrade version=\"2\" op=\"Rename\" key=\"audio.volume\" to=\"audio.master\"/>"
                                                  "</UserSettingsSchema>",
                                                  "test" ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, schema.getOwners().size() );
    SW_EXPECT_EQUAL( uint32{ 3 }, schema.getOwners()[0]._version );
    const sw::UserSettingDef* pMaster = schema.findSetting( sw::hashed_string( "audio.master" ) );
    SW_REQUIRE_TRUE( pMaster != nullptr );
    SW_EXPECT_TRUE( pMaster->_type == sw::UserSettingKind::Float && pMaster->_applyTiming == sw::UserSettingApplyTiming::Immediate );
    SW_EXPECT_EQUAL( sw::string( "0.5" ), pMaster->_defaultValue ); // 기본값은 정규화된다
    SW_EXPECT_EQUAL( 0.1, pMaster->_step );
    const sw::UserSettingDef* pMode = schema.findSetting( sw::hashed_string( "audio.mode" ) );
    SW_REQUIRE_TRUE( pMode != nullptr );
    SW_EXPECT_EQUAL( size_t{ 2 }, pMode->_listOption.size() );
    SW_EXPECT_EQUAL( size_t{ 1 }, pMode->_listEnabledCondition.size() );
    SW_EXPECT_EQUAL( uint8{ sw::UserSettingsPlatform::kWindows }, pMode->_platformMask );
    SW_EXPECT_TRUE( pMode->_applyTiming == sw::UserSettingApplyTiming::OnConfirm ); // 적지 않은 칸은 정의 구조체의 초기값
    SW_EXPECT_TRUE( pMode->_order > pMaster->_order );                              // 메뉴 표시 순서는 파일 순서다(읽은 값이 덮지 않는다)
    SW_REQUIRE_EQUAL( size_t{ 1 }, schema.getOwners()[0]._listUpgradeStep.size() );
    SW_EXPECT_TRUE( schema.getOwners()[0]._listUpgradeStep[0]._operation == sw::UserSettingsUpgradeOperation::Rename );
    SW_EXPECT_EQUAL( sw::string( "audio.master" ), schema.getOwners()[0]._listUpgradeStep[0]._newKey );
}

/**
 * @brief [UserSettingsSchemaXMLTest] platforms 는 빌드가 아는 플랫폼 이름을 비트로 모으고, 모르는 이름은 받지 않는다
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, PlatformsReadTheBuildPlatformNames )
{
    sw::UserSettingsSchema schema;
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/><Setting id=\"a.on\" category=\"a\" type=\"Bool\" default=\"true\" platforms=\"linux web\"/></UserSettingsSchema>", "test" ) );
    const sw::UserSettingDef* pSetting = schema.findSetting( sw::hashed_string( "a.on" ) );
    SW_REQUIRE_TRUE( pSetting != nullptr );
    SW_EXPECT_TRUE( pSetting->_platformMask == ( sw::UserSettingsPlatform::kLinux | sw::UserSettingsPlatform::kWeb ) );

    SW_EXPECT_LOG( "UserSettingsSchema.SettingNamesUnknownPlatform" );
    sw::UserSettingsSchema unknown;
    SW_EXPECT_FALSE( unknown.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/><Setting id=\"a.on\" category=\"a\" type=\"Bool\" default=\"true\" platforms=\"amiga\"/></UserSettingsSchema>", "test" ) );
}

/**
 * @brief [UserSettingsSchemaXMLTest] enabledWhen 의 따옴표 값은 안의 `;` · `!=` 가 글자다(데이터 글 목록 나눔 `InstancedStructText::splitList` 의 규칙)
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, EnabledWhenQuotedValueKeepsSeparators )
{
    sw::UserSettingsSchema schema;
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\" version=\"1\">"
                                                  "<Category id=\"audio\"/>"
                                                  "<Setting id=\"audio.master\" category=\"audio\" type=\"Float\" default=\"0.5\" min=\"0\" max=\"1\"/>"
                                                  "<Setting id=\"audio.mode\" category=\"audio\" type=\"Enum\" default=\"stereo\"><Option value=\"stereo\"/><Option value=\"a;b!=c\"/></Setting>"
                                                  "<Setting id=\"audio.extra\" category=\"audio\" type=\"Bool\" default=\"true\" enabledWhen=\"audio.mode=&quot;a;b!=c&quot;; audio.master!=0\"/>"
                                                  "</UserSettingsSchema>",
                                                  "test" ) );
    const sw::UserSettingDef* pExtra = schema.findSetting( sw::hashed_string( "audio.extra" ) );
    SW_REQUIRE_TRUE( pExtra != nullptr );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pExtra->_listEnabledCondition.size() );
    SW_EXPECT_EQUAL( sw::string( "a;b!=c" ), pExtra->_listEnabledCondition[0]._value );
    SW_EXPECT_TRUE( pExtra->_listEnabledCondition[0]._bNotEqual == SW_FALSE );
    SW_EXPECT_TRUE( pExtra->_listEnabledCondition[1]._bNotEqual == SW_TRUE );
}

/**
 * @brief [UserSettingsSchemaXMLTest] 모르는 속성 · 모르는 열거 이름 · 빠진 필수는 스키마를 받지 않는다
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, RejectsFieldErrors )
{
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    sw::UserSettingsSchema schema;
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Setting id=\"a\" type=\"Bool\" colour=\"red\"/></UserSettingsSchema>", "test" ) );
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Setting id=\"b\" type=\"bool\"/></UserSettingsSchema>", "test" ) );
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Setting type=\"Bool\"/></UserSettingsSchema>", "test" ) );
}

/**
 * @brief [UserSettingsSchemaXMLTest] 숫자 설정(Int · Float)은 min 과 max 를 모두 적어야 한다. 하나만 적어도 받지 않는다
 * @details 변이: 범위 검사를 빼면 칸 기본 [0, 0] 으로 읽혀 모든 값이 0 으로 접히고, `min <= max` 검사도 통과한다.
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, NumericSettingRequiresRange )
{
    SW_EXPECT_LOG( "UserSettingsSchema.NumericSettingNeedsRange" );
    sw::UserSettingsSchema schema;
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/><Setting id=\"a.count\" category=\"a\" type=\"Int\" default=\"3\"/></UserSettingsSchema>", "test" ) );
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/><Setting id=\"a.scale\" category=\"a\" type=\"Float\" default=\"1\" min=\"0\"/></UserSettingsSchema>", "test" ) );
    sw::UserSettingsSchema ranged;
    SW_EXPECT_TRUE( ranged.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/><Setting id=\"a.scale\" category=\"a\" type=\"Float\" default=\"1\" min=\"0\" max=\"2\"/></UserSettingsSchema>", "test" ) );
}

/**
 * @brief [UserSettingsSchemaXMLTest] 덧붙인 `<Override>` 는 앞 스키마의 항목을 숨기고 범위를 좁힌다. 없는 설정 · 한쪽만 적은 범위는 받지 않는다
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, OverrideHidesAndNarrowsEarlierSetting )
{
    sw::UserSettingsSchema schema;
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/>"
                                                  "<Setting id=\"a.scale\" category=\"a\" type=\"Float\" default=\"2\" min=\"0\" max=\"3\"/></UserSettingsSchema>",
                                                  "test" ) );
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"game\"><Override setting=\"a.scale\" hidden=\"true\" min=\"0\" max=\"1\"/></UserSettingsSchema>", "test" ) );
    const sw::UserSettingDef* pScale = schema.findSetting( sw::hashed_string( "a.scale" ) );
    SW_REQUIRE_TRUE( pScale != nullptr );
    SW_EXPECT_TRUE( schema.isHidden( sw::hashed_string( "a.scale" ) ) );
    SW_EXPECT_EQUAL( 1.0, pScale->_maxValue );
    SW_EXPECT_EQUAL( sw::string( "1" ), pScale->_defaultValue );

    SW_EXPECT_LOG( "UserSettingsSchema.OverrideUnknownSetting" );
    SW_EXPECT_LOG( "UserSettingsSchema.OverrideBadRange" );
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"other\"><Override setting=\"a.missing\" hidden=\"true\"/></UserSettingsSchema>", "test" ) );
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"other\"><Override setting=\"a.scale\" min=\"0\"/></UserSettingsSchema>", "test" ) );
}

/**
 * @brief [UserSettingsSchemaXMLTest] 자동 품질 규칙은 하한 · 플랫폼 · RHI 능력을 모두 넘어야 맞는다(휴대 기기 줄은 그 플랫폼에서만)
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, AutoDetectRuleChecksPlatformAndCapabilities )
{
    sw::ScalabilityAutoDetectRule rule;
    rule._platform               = "Android";
    rule._minSystemMemoryMb      = 7500;
    rule._bRequireNativeBindless = true;

    sw::HardwareDetectionResult probe;
    probe._platformName                     = "Android";
    probe._systemMemoryMb                   = 8000;
    probe._rhiCapabilities._bNativeBindless = SW_TRUE;
    SW_EXPECT_TRUE( rule.matches( probe ) );

    probe._rhiCapabilities._bNativeBindless = SW_FALSE;
    SW_EXPECT_FALSE( rule.matches( probe ) ); // 능력이 모자란다

    probe._rhiCapabilities._bNativeBindless = SW_TRUE;
    probe._platformName                     = "Windows";
    SW_EXPECT_FALSE( rule.matches( probe ) ); // 다른 플랫폼

    const sw::ScalabilityAutoDetectRule anyPlatform;
    SW_EXPECT_TRUE( anyPlatform.matches( probe ) ); // 빈 규칙은 무엇이든 맞는다(마지막 줄)
}

SW_TEST_FILE_END()
