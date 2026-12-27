// UserSettingsSchema — 정의 구조체를 스키마로 읽기: 이름 · 열거자 · 기본값 · 자식 원소 칸 · 칸 오류(nogpu).
#include "pch.h"

#include "Engine/Gameplay/UserSettings/HardwareDetectionResult.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUserSettingsSchemaXML )

/**
 * @brief [UserSettingsSchemaXMLTest] 설정 · 선택지 · 조건 · 플랫폼 · 대상 · 판 올림을 모두 정의 구조체의 PROPERTY 로 읽는다
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, ReadsDefinitionsThroughSchemas )
{
    sw::UserSettingsSchema schema;
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\" version=\"3\">"
                                                  "<Category id=\"audio\" text=\"Menu.Audio\"/>"
                                                  "<Setting id=\"audio.master\" category=\"audio\" type=\"Float\" default=\"0.50\" min=\"0\" max=\"1\" step=\"0.1\" apply=\"Immediate\"/>"
                                                  "<Setting id=\"audio.mode\" category=\"audio\" type=\"Enum\" default=\"stereo\" platforms=\"Windows\" targetType=\"GlobalVariable\" target=\"gv_audioMode\">"
                                                  "<EnabledWhen setting=\"audio.master\" value=\"0\" notEqual=\"true\"/>"
                                                  "<Option value=\"stereo\" text=\"Menu.Stereo\"/><Option value=\"surround\"/></Setting>"
                                                  "<Upgrade version=\"2\" op=\"Rename\" key=\"audio.volume\" to=\"audio.master\"/>"
                                                  "</UserSettingsSchema>",
                                                  "test" ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, schema.getOwners().size() );
    SW_EXPECT_EQUAL( uint32{ 3 }, schema.getOwners()[0]._version );
    const sw::UserSettingDef* pMaster = schema.findSetting( sw::hashed_string( "audio.master" ) );
    SW_REQUIRE_TRUE( pMaster != nullptr );
    SW_EXPECT_TRUE( pMaster->_type == sw::UserSettingType::Float && pMaster->_applyTiming == sw::UserSettingApplyTiming::Immediate );
    SW_EXPECT_EQUAL( sw::string( "0.5" ), pMaster->_defaultValue ); // 기본값은 정규화된다
    SW_EXPECT_EQUAL( 0.1, pMaster->_step );
    const sw::UserSettingDef* pMode = schema.findSetting( sw::hashed_string( "audio.mode" ) );
    SW_REQUIRE_TRUE( pMode != nullptr );
    SW_EXPECT_EQUAL( size_t{ 2 }, pMode->_listOption.size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pMode->_listEnabledCondition.size() );
    SW_EXPECT_TRUE( pMode->_listEnabledCondition[0]._settingID == sw::hashed_string( "audio.master" ) && pMode->_listEnabledCondition[0]._bNotEqual );
    SW_EXPECT_TRUE( pMode->isOnPlatform( sw::UserSettingPlatform::Windows ) && pMode->isOnPlatform( sw::UserSettingPlatform::Linux ) == false );
    SW_EXPECT_TRUE( pMaster->isOnPlatform( sw::UserSettingPlatform::Web ) ); // 적지 않으면 모든 플랫폼이다
    SW_EXPECT_TRUE( pMode->_targetType == sw::UserSettingTargetType::GlobalVariable && pMode->_targetName == sw::hashed_string( "gv_audioMode" ) );
    SW_EXPECT_TRUE( pMode->_applyTiming == sw::UserSettingApplyTiming::OnConfirm ); // 적지 않은 칸은 정의 구조체의 초기값
    SW_EXPECT_TRUE( pMode->_order > pMaster->_order );                              // 메뉴 표시 순서는 파일 순서다(읽은 값이 덮지 않는다)
    SW_REQUIRE_EQUAL( size_t{ 1 }, schema.getOwners()[0]._listUpgradeStep.size() );
    SW_EXPECT_TRUE( schema.getOwners()[0]._listUpgradeStep[0]._operation == sw::UserSettingsUpgradeOperation::Rename );
    SW_EXPECT_EQUAL( sw::string( "audio.master" ), schema.getOwners()[0]._listUpgradeStep[0]._newKey );
}

/**
 * @brief [UserSettingsSchemaXMLTest] 조건(`<EnabledWhen>`)의 값은 속성 글 그대로다 — 안의 `;` · `!=` 가 글자이고 조건은 적은 차례로 든다
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, EnabledWhenValueKeepsSeparators )
{
    sw::UserSettingsSchema schema;
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\" version=\"1\">"
                                                  "<Category id=\"audio\"/>"
                                                  "<Setting id=\"audio.master\" category=\"audio\" type=\"Float\" default=\"0.5\" min=\"0\" max=\"1\"/>"
                                                  "<Setting id=\"audio.mode\" category=\"audio\" type=\"Enum\" default=\"stereo\"><Option value=\"stereo\"/><Option value=\"a;b!=c\"/></Setting>"
                                                  "<Setting id=\"audio.extra\" category=\"audio\" type=\"Bool\" default=\"true\"><EnabledWhen setting=\"audio.mode\" value=\"a;b!=c\"/>"
                                                  "<EnabledWhen setting=\"audio.master\" value=\"0\" notEqual=\"true\"/></Setting>"
                                                  "</UserSettingsSchema>",
                                                  "test" ) );
    const sw::UserSettingDef* pExtra = schema.findSetting( sw::hashed_string( "audio.extra" ) );
    SW_REQUIRE_TRUE( pExtra != nullptr );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pExtra->_listEnabledCondition.size() );
    SW_EXPECT_EQUAL( sw::string( "a;b!=c" ), pExtra->_listEnabledCondition[0]._value );
    SW_EXPECT_FALSE( pExtra->_listEnabledCondition[0]._bNotEqual );
    SW_EXPECT_TRUE( pExtra->_listEnabledCondition[1]._bNotEqual );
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
 * @brief [UserSettingsSchemaXMLTest] 끝 표식 `Count` 는 설정 종류가 아니다. 칸 읽기(`EnumInfo::tryParseText`)가 모르는 이름과 같이 거절한다
 * @details 변이: 칸 읽기가 끝 표식을 받으면 스키마가 읽히고 성질 표(`getTypeTraits`)를 한 줄 넘겨 읽는다. min · max 를 적어 넘겨 읽은 값이 판정에 끼지 않게 한다.
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, RejectsEndMarkerAsSettingType )
{
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    sw::UserSettingsSchema schema;
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/><Setting id=\"a.kind\" category=\"a\" type=\"Count\" default=\"1\" min=\"0\" max=\"1\"/></UserSettingsSchema>", "test" ) );
}

/**
 * @brief [UserSettingsSchemaXMLTest] 숫자 설정(Int · Float)은 min 과 max 를 모두 적어야 한다. 하나만 적어도 받지 않는다. 대상은 종류와 이름을 함께 적는다
 * @details 변이: 범위 검사를 빼면 칸 기본 [0, 0] 으로 읽혀 모든 값이 0 으로 접히고, `min <= max` 검사도 통과한다.
 */
SW_TEST_CASE( UserSettingsSchemaXMLTest, NumericSettingRequiresRange )
{
    SW_EXPECT_LOG( "UserSettingsSchema.NumericSettingNeedsRange" );
    sw::UserSettingsSchema schema;
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/><Setting id=\"a.count\" category=\"a\" type=\"Int\" default=\"3\"/></UserSettingsSchema>", "test" ) );
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/><Setting id=\"a.scale\" category=\"a\" type=\"Float\" default=\"1\" min=\"0\"/></UserSettingsSchema>", "test" ) );
    SW_EXPECT_LOG( "UserSettingsSchema.SettingTargetHalf" );
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/><Setting id=\"a.flag\" category=\"a\" type=\"Bool\" default=\"true\" target=\"gv_flag\"/></UserSettingsSchema>", "test" ) );
    SW_EXPECT_FALSE( schema.loadFromDetachedText( "<UserSettingsSchema owner=\"engine\"><Category id=\"a\"/><Setting id=\"a.flag\" category=\"a\" type=\"Bool\" default=\"true\" targetType=\"Handler\"/></UserSettingsSchema>", "test" ) );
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
