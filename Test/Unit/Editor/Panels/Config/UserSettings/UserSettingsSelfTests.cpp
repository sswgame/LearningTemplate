#include "pch.h"

#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Config/UserSettings/Model/UserSettingsViewModel.h"
#include "Editor/Panels/Config/UserSettings/UserSettingsPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "Unit/Editor/Panels/Config/UserSettings/Model/UserSettingsViewModelTestAccess.h"
#include "Unit/Editor/Shell/GUI/EditorSelfTestUtil.h"

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( UserSettingsSelfTests )

    namespace
    {
        struct UserSettingsSelfTestsInternal
        {
            /**
             * @brief 사용자 설정 창이 카테고리 탭마다 설정 테이블을 그리는지 확인합니다. 탭을 하나씩 선택하고 다음 프레임에 테이블이 그려졌는지 봅니다.
             * @details 창은 게임 메뉴 UI 가 호출할 바인딩 API 만 쓰므로, 모든 종류의 위젯(체크, 슬라이더, 콤보, 키)이 엔진 스키마로 한 번씩 그려진다.
             */
            static test::TestStep runUserSettingsPanelDrawsEveryTab( test::TestStepContext& context )
            {
                constexpr const utf8*  kPanelID     = UserSettingsPanel::kPanelID;
                UserSettingsSubsystem& userSettings = editor::EditorSubsystem::getSubsystem<UserSettingsSubsystem>();
                if ( context.expect( userSettings.getCategories().empty() == false, "no user settings categories" ) == false )
                    return test::TestStep::Done;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen( kPanelID, true );
                    return test::TestStep::WaitStable;
                }

                // 홀수 단계는 탭을 선택하고, 짝수 단계는 그 탭의 테이블이 이 프레임에 그려졌는지 확인한다.
                const vector<UserSettingCategoryDef>& categories  = userSettings.getCategories();
                const uint32                          categoryIndex = ( stepIndex - 1 ) / 2;
                if ( categoryIndex >= static_cast<uint32>( categories.size() ) )
                {
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen( kPanelID, false );
                    return test::TestStep::Done;
                }
                if ( ( stepIndex % 2 ) == 1 )
                {
                    (void)context.expect( EditorSelfTestUtil::queueTabFocus( sw::editor::UserSettingsViewModelTestAccess::getCategoryLabel( categories[categoryIndex] ) ), "a user settings category tab is missing" );
                    return test::TestStep::Continue;
                }
                (void)context.expect( EditorSelfTestUtil::findActiveTable( "Setting", "Value", 2 ) != nullptr, "a user settings tab did not draw its table" );
                return test::TestStep::Continue;
            }
        };
    } // namespace

    SW_TEST_FILE_END()

    SW_TEST_FILE_BEGIN( UserSettingsSelfTests )

    SW_EDITOR_SELF_TEST( userSettings, panelDrawsEveryTab, &UserSettingsSelfTestsInternal::runUserSettingsPanelDrawsEveryTab )

    SW_TEST_FILE_END()
} // namespace sw::editor
