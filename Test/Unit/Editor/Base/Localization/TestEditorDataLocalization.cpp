// EditorDataLocalizationTest — 에디터가 그리는 데이터 글(열거자 툴팁)의 지금 언어 풀기.
#include "pch.h"

#include "Core/Base/ScopedRollback.h"

#include "Editor/Base/Localization/EditorDataLocalization.h"

#define SW_TEST_INTERNAL // 엔진 서비스(현지화)를 직접 쓴다
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"

SW_TEST_FILE_BEGIN( TestEditorDataLocalization )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorDataLocalizationTest] 열거자 툴팁은 키 `Enum.<열거형>.<열거자>.Tooltip` 의 글이고, 툴팁을 적지 않은 열거자는 표를 보지 않고 빈 글이다
 * @details 음성 대조: 툴팁 없는 열거자가 표를 보면 빠진 키 경고(`Localization.MissingKey`)가 예상 밖 로그로 남는다.
 */
SW_TEST_CASE( EditorDataLocalizationTest, EnumTooltipUsesTooltipKey )
{
    LocalizationSubsystem& localization = engine::EngineScopeUtil::getSubsystem<LocalizationSubsystem>();
    const string           previous     = localization.getCurrentLanguage();
    const ScopeExit        restore{ [&localization, &previous]()
    {
        localization.unloadLanguage( "qa" );
        (void)localization.setCurrentLanguage( previous ); // 앞 언어는 이미 쓰던 것이다
    } };
    localization.setString( "qa", hashed_string( "Enum.TestMetaEnum.First.Tooltip" ), "QA first tip" );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "qa" ) );

    const EnumInfo* const pInfo = EnumNameCache::findEnumInfo<TestMetaEnum>();
    SW_EXPECT_EQUAL( string( "QA first tip" ), string( EditorDataLocalization::findEnumTooltip( pInfo, static_cast<int64>( TestMetaEnum::First ) ) ) );
    SW_EXPECT_EQUAL( string(), string( EditorDataLocalization::findEnumTooltip( pInfo, static_cast<int64>( TestMetaEnum::Second ) ) ) );
}

SW_TEST_FILE_END()
