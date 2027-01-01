// UserSettingsSubsystem 품질 번들 — 옛 사용자 파일에 없는(판이 오른 뒤 번들에 새로 묶인) 설정이 저장된 프리셋을 따르는지, 렌더 품질 옵션 이름이 단계 이름과 한 벌인지(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "sw/config/ShippingHostDefaults.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Gameplay/UserSettings/UserSettingsSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestUserSettingsScalability )

using namespace sw;

namespace
{
    // 대상 없는 설정만 둔다 — 전역 변수 · 핸들러 없이 값 · 번들만 본다. graphics.renderQuality 가 나중에 묶인 설정의 자리다.
    constexpr const char* kSchemaXML = "<UserSettingsSchema owner=\"engine\" version=\"1\"><Category id=\"graphics\"/>"
                                       "<Setting id=\"graphics.quality\" category=\"graphics\" type=\"Enum\" default=\"high\">"
                                       "<Option value=\"low\"/><Option value=\"high\"/><Option value=\"custom\"/></Setting>"
                                       "<Setting id=\"graphics.shadowQuality\" category=\"graphics\" type=\"Enum\" default=\"high\"><Option value=\"low\"/><Option value=\"high\"/></Setting>"
                                       "<Setting id=\"graphics.renderQuality\" category=\"graphics\" type=\"Enum\" default=\"high\"><Option value=\"low\"/><Option value=\"high\"/></Setting>"
                                       "<Scalability setting=\"graphics.quality\" custom=\"custom\">"
                                       "<Preset name=\"low\"><Value setting=\"graphics.shadowQuality\" value=\"low\"/><Value setting=\"graphics.renderQuality\" value=\"low\"/></Preset>"
                                       "<Preset name=\"high\"><Value setting=\"graphics.shadowQuality\" value=\"high\"/><Value setting=\"graphics.renderQuality\" value=\"high\"/></Preset>"
                                       "</Scalability>"
                                       "</UserSettingsSchema>";

    // 확인 시한은 실제 시간으로 흐른다. 게임 시간을 넘기면 일시 정지 · 시간 배율 0 에서 시한이 멈춰 확인 창이 되돌리지 않는다.
    static_assert( std::is_invocable_v<decltype( &UserSettingsSubsystem::update ), UserSettingsSubsystem&, RealSeconds> );
    static_assert( std::is_invocable_v<decltype( &UserSettingsSubsystem::update ), UserSettingsSubsystem&, GameSeconds> == false );
    static_assert( std::is_invocable_v<decltype( &UserSettingsSubsystem::update ), UserSettingsSubsystem&, float32> == false );

    /** @brief 커밋된 엔진 설정 스키마를 @p pPlatformTag 기기가 읽는 글(`_when` 을 푼 것)입니다. 읽지 못하면 빈 글입니다. */
    string readEngineSchemaText( const char* pPlatformTag )
    {
        string text;
        if ( FileUtil::readTextFile( ProcessRoots::get()._project.join( "Content/engine/resource/settings/engine.settings.xml" ), text ).has_value() == false )
            return {};
        AssetTagSet tags;
        tags.add( pPlatformTag );
        string         resolvedText;
        bool           bChanged = false;
        vector<string> listLoadTag;
        if ( AssetComposer::tryResolveConditions( text, "engine.settings.xml", AssetTagTiming::Load, tags, resolvedText, bChanged, listLoadTag ) == false )
            return {};
        if ( bChanged == false )
            resolvedText = text;
        return resolvedText;
    }

    /** @brief @p parent 아래의 액션(레이어로 감싼 것도)이 @p setting 의 액션이면 그 설정이 가리키는 이름의 바인딩이 있는지 봅니다. 본 액션 수를 더합니다. */
    void expectNamedBinding( const XMLNode& parent, const UserSettingDef& setting, string_view path, uint32& inoutFoundCount )
    {
        for ( const XMLNode node : parent.children() )
        {
            if ( node.isNamed( "layer" ) )
                expectNamedBinding( node, setting, path, inoutFoundCount );
            const bool bDefinesAction = node.isNamed( "action" ) || node.isNamed( "override" );
            if ( bDefinesAction == false || node.getAttributeText( "name" ) != setting._action.view() )
                continue;
            ++inoutFoundCount;
            uint32 namedCount = 0;
            for ( const XMLNode binding : node.children() )
            {
                namedCount += binding.getAttributeText( "name" ) == setting._binding.view() ? 1u : 0u;
            }
            string where( path );
            where += ": ";
            where += setting._id.c_str();
            SW_EXPECT_TRUE_MSG( namedCount == 1u, where.c_str() );
        }
    }
} // namespace

/**
 * @brief [UserSettingsScalabilityTest] 옛 파일(quality=low, renderQuality 키 없음)을 읽으면 빠진 설정이 프리셋 low 를 따르고 번들은 low 로 남는다(Custom 으로 떨어지지 않는다)
 * @details custom 파일의 빠진 설정은 기본값 그대로다. 적힌 값은 프리셋보다 이긴다.
 */
SW_TEST_CASE( UserSettingsScalabilityTest, MissingBundledSettingFollowsSavedPreset )
{
    {
        sw::UserSettingsSubsystem manager;
        SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, kSchemaXML, "test" ) );
        SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadUserFromDetachedText( manager, R"({ "versions": { "engine": 1 }, "values": { "graphics.quality": "low", "graphics.shadowQuality": "low" } })", "old" ) ==
                         sw::UserSettingsFileReadResult::Read );
        SW_EXPECT_TRUE( manager.getValue( sw::hashed_string( "graphics.renderQuality" ) ) == "low" );
        SW_EXPECT_TRUE( manager.getValue( sw::hashed_string( "graphics.quality" ) ) == "low" );
    }
    {
        sw::UserSettingsSubsystem manager;
        SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, kSchemaXML, "test" ) );
        SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadUserFromDetachedText( manager, R"({ "versions": { "engine": 1 }, "values": { "graphics.quality": "custom", "graphics.shadowQuality": "low" } })", "custom" ) ==
                         sw::UserSettingsFileReadResult::Read );
        SW_EXPECT_TRUE( manager.getValue( sw::hashed_string( "graphics.renderQuality" ) ) == "high" );
        SW_EXPECT_TRUE( manager.getValue( sw::hashed_string( "graphics.quality" ) ) == "custom" );
    }
}

/**
 * @brief [UserSettingsScalabilityTest] 게임이 번들의 기본 프리셋을 바꾸면(`setGameDefault`) 묶인 설정의 기본값도 그 프리셋을 따른다. 스키마의 기본 프리셋과 같은 길이다
 * @details 변이: 묶인 설정의 확정 값만 바꾸고 기본값을 두면 "기본값으로 되돌리기" 가 high 로 돌아가 번들이 Custom 으로 떨어진다.
 */
SW_TEST_CASE( UserSettingsScalabilityTest, GameDefaultPresetMovesBundledDefaults )
{
    sw::UserSettingsSubsystem manager;
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, kSchemaXML, "test" ) );
    SW_EXPECT_TRUE( UserSettingsSubsystemTestAccess::getDefaultValue( manager, sw::hashed_string( "graphics.shadowQuality" ) ) == "high" );
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::setGameDefault( manager, sw::hashed_string( "graphics.quality" ), "low" ) );
    SW_EXPECT_TRUE( UserSettingsSubsystemTestAccess::getDefaultValue( manager, sw::hashed_string( "graphics.shadowQuality" ) ) == "low" );
    SW_EXPECT_TRUE( UserSettingsSubsystemTestAccess::getDefaultValue( manager, sw::hashed_string( "graphics.renderQuality" ) ) == "low" );
    SW_EXPECT_TRUE( manager.getValue( sw::hashed_string( "graphics.shadowQuality" ) ) == "low" );
    SW_EXPECT_TRUE( manager.getValue( sw::hashed_string( "graphics.quality" ) ) == "low" );
}

/**
 * @brief [UserSettingsScalabilityTest] 커밋된 허브 스키마는 엔진 스키마 위에 얹히고 `<Override>` 로 화각 상한을 좁힌다
 */
SW_TEST_CASE( UserSettingsScalabilityTest, HubSchemaOverridesEngineFieldOfView )
{
    const string engineText = readEngineSchemaText( "platform.windows" );
    string       hubText;
    SW_REQUIRE_TRUE( engineText.empty() == false );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( ProcessRoots::get()._project.join( "Content/game/hub/resource/settings/hub/hub.settings.xml" ), hubText ).has_value() );
    UserSettingsSchema schema;
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( engineText, "engine.settings.xml" ) );
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( hubText, "hub.settings.xml" ) );
    const UserSettingDef* pFieldOfView = schema.findSetting( hashed_string( "gameplay.fieldOfView" ) );
    SW_REQUIRE_NOT_NULL( pFieldOfView );
    SW_EXPECT_EQUAL( 100.0, pFieldOfView->_maxValue );
}

/**
 * @brief [UserSettingsScalabilityTest] 커밋된 키 바인딩 설정이 가리키는 바인딩 이름은 그 액션을 정하는 입력 맵마다 하나씩 있다
 * @details 변이: 입력 맵에서 이름 붙은 바인딩을 지우거나 이름을 빼면 그 설정이 바꿀 키가 없어 진다.
 */
SW_TEST_CASE( UserSettingsScalabilityTest, KeyBindingSettingsNameABindingInEveryMap )
{
    string hubText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( ProcessRoots::get()._project.join( "Content/game/hub/resource/settings/hub/hub.settings.xml" ), hubText ).has_value() );
    UserSettingsSchema schema;
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( readEngineSchemaText( "platform.windows" ), "engine.settings.xml" ) );
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( hubText, "hub.settings.xml" ) );

    vector<AbsolutePath> listPath;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( ProcessRoots::get()._project.join( "Content" ), ".input.xml", listPath, ScanDepth::Recursive ) );
    vector<XMLDocument> listMap( listPath.size() );
    for ( size_t index = 0; index < listPath.size(); ++index )
    {
        SW_REQUIRE_TRUE_MSG( listMap[index].loadFromFile( listPath[index] ), listPath[index].str().c_str() );
    }
    for ( const UserSettingDef& setting : schema.getSettings() )
    {
        if ( setting._type != UserSettingType::KeyBinding )
            continue;
        uint32 foundCount = 0;
        for ( size_t index = 0; index < listPath.size(); ++index )
        {
            expectNamedBinding( listMap[index].getRoot(), setting, listPath[index].str(), foundCount );
        }
        SW_EXPECT_TRUE_MSG( foundCount > 0, setting._id.c_str() );
    }
}

/**
 * @brief [UserSettingsScalabilityTest] 이름은 한 벌이다 — 옵션 `graphics.renderQuality` 의 선택지 = 커밋된 단계 표의 단계 = 품질 프리셋 이름이고, 프리셋마다 같은 이름의 단계를 고른다
 * @details 두 벌이면(옵션 low · 단계 Low) 옵션이 넣은 이름을 단계 표가 찾지 못해 로드 오류가 된다. 옵션은 `gv_renderQuality` 에 선택지 이름 그대로 넣는다.
 */
SW_TEST_CASE( UserSettingsScalabilityTest, RenderQualityOptionNamesAreTierNames )
{
    const string schemaText = readEngineSchemaText( "platform.windows" );
    SW_REQUIRE_TRUE( schemaText.empty() == false );
    UserSettingsSchema schema;
    SW_REQUIRE_TRUE( schema.loadFromDetachedText( schemaText, "engine.settings.xml" ) );
    const UserSettingDef* pSetting = schema.findSetting( hashed_string( "graphics.renderQuality" ) );
    SW_REQUIRE_NOT_NULL( pSetting );
    SW_EXPECT_TRUE( pSetting->_targetType == UserSettingTargetType::GlobalVariable && pSetting->_targetName == hashed_string( "gv_renderQuality" ) );

    JSONDocument tiers;
    SW_REQUIRE_TRUE( tiers.parse( shipping_host::kRenderQualityJSON, "RenderQuality.json (configure-time copy)" ) );
    vector<string> listTier = tiers.getRoot().getMemberNames();
    vector<string> listChoice;
    for ( const UserSettingOption& option : pSetting->_listChoice )
    {
        SW_EXPECT_TRUE_MSG( option._targetValue.empty(), option._value.c_str() ); // 글 변수에는 선택지 이름이 그대로 간다
        listChoice.push_back( option._value );
    }
    VectorUtil::sort( listTier );
    VectorUtil::sort( listChoice );
    SW_EXPECT_TRUE( listTier == listChoice );
    SW_EXPECT_TRUE( pSetting->_defaultValue == "high" ); // gv_renderQuality 의 기본값과 같다(바탕 그대로인 단계)

    bool bFoundGroup = false;
    for ( const ScalabilityGroupDef& group : schema.getScalabilityGroups() )
    {
        if ( ( group._settingID == hashed_string( "graphics.quality" ) ) == false )
            continue;
        bFoundGroup = true;
        for ( const ScalabilityPresetDef& preset : group._listPreset )
        {
            const ScalabilityPresetValue* pValue = VectorUtil::findIf( preset._listValue, []( const ScalabilityPresetValue& value )
            { return value._settingID == hashed_string( "graphics.renderQuality" ); } );
            SW_REQUIRE_TRUE_MSG( pValue != nullptr, preset._name.c_str() );
            SW_EXPECT_TRUE_MSG( pValue->_value == preset._name.c_str(), preset._name.c_str() );
        }
    }
    SW_EXPECT_TRUE( bFoundGroup );
}

/**
 * @brief [UserSettingsScalabilityTest] 자이로 조준의 커밋된 기본값은 기기 종류를 따른다 — 데스크톱은 "조준하는 동안", Android · 웹은 끔
 * @details 변이: `<_when>` 줄을 지우면 폰 · 웹이 "조준하는 동안" 으로 떠 센서를 켜고 웹은 모션 권한을 청한다.
 */
SW_TEST_CASE( UserSettingsScalabilityTest, GyroAimDefaultFollowsDeviceType )
{
    constexpr const char* kPlatformAndDefault[][2] = {
        {"platform.windows", "WhileAiming"},
        {  "platform.linux", "WhileAiming"},
        {"platform.android",         "Off"},
        {    "platform.web",         "Off"}
    };
    for ( const auto& [pPlatformTag, pExpected] : kPlatformAndDefault )
    {
        const string text = readEngineSchemaText( pPlatformTag );
        SW_REQUIRE_TRUE_MSG( text.empty() == false, pPlatformTag );
        UserSettingsSchema schema;
        SW_REQUIRE_TRUE_MSG( schema.loadFromDetachedText( text, "engine.settings.xml" ), pPlatformTag );
        const UserSettingDef* pSetting = schema.findSetting( hashed_string( "controls.gyroAim" ) );
        SW_REQUIRE_NOT_NULL( pSetting );
        SW_EXPECT_TRUE_MSG( pSetting->_defaultValue == pExpected, pPlatformTag );
    }
}

/**
 * @brief [UserSettingsScalabilityTest] 프레임 간격 · 열 설정의 커밋된 기본값 — Android 만 VSync · 30 fps 상한 · 자동 렌더 배율이 켜지고, 데스크톱 · 웹은 상한이 없다
 * @details 설정의 선택지는 모든 플랫폼에 같다. 플랫폼 차이는 기본값뿐이다.
 */
SW_TEST_CASE( UserSettingsScalabilityTest, FramePacingDefaultsFollowPlatform )
{
    constexpr const char* kPlatformAndDefault[][4] = {
        {"platform.windows", "false", "off", "false"},
        {  "platform.linux", "false", "off", "false"},
        {"platform.android",  "true",  "30",  "true"},
        {    "platform.web", "false", "off", "false"}
    };
    constexpr const char* kSettingID[] = { "display.vsync", "display.frameRateLimit", "graphics.autoRenderScale" };
    for ( const auto& arrRow : kPlatformAndDefault )
    {
        const char*  pPlatformTag = arrRow[0];
        const string text         = readEngineSchemaText( pPlatformTag );
        SW_REQUIRE_TRUE_MSG( text.empty() == false, pPlatformTag );
        UserSettingsSchema schema;
        SW_REQUIRE_TRUE_MSG( schema.loadFromDetachedText( text, "engine.settings.xml" ), pPlatformTag );
        for ( uint32 index = 0; index < 3; ++index )
        {
            const UserSettingDef* pSetting = schema.findSetting( hashed_string( kSettingID[index] ) );
            SW_REQUIRE_NOT_NULL( pSetting );
            SW_EXPECT_TRUE_MSG( pSetting->_defaultValue == arrRow[index + 1], pPlatformTag );
        }
    }
}

SW_TEST_FILE_END()
