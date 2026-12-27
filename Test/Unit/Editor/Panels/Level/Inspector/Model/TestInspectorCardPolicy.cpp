#include "pch.h"

#include "Editor/Panels/Level/Inspector/Model/InspectorViewModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestInspectorCardPolicy )

// InspectorCardRulesTest — 인스펙터 카드 틀 하나가 내용마다 받는 정책. 단일 · 미리보기는 씬만 다르고, 다중 선택만 편집을 선택 전부에 입힌다.

/**
 * @brief [InspectorCardRulesTest] 단일 · 미리보기는 오브젝트 하나의 카드이고 씬만 다르다
 */
SW_TEST_CASE( InspectorCardRulesTest, SingleAndPreviewDifferOnlyInScene )
{
    using Rules = sw::editor::InspectorCardPolicy;

    const Rules single = Rules::forContent( sw::editor::InspectorContent::Single );
    SW_EXPECT_TRUE( single._scope == sw::editor::EditorPropertyGridScope::MainScene );
    SW_EXPECT_TRUE( single.isSingleObject() );

    const Rules preview = Rules::forContent( sw::editor::InspectorContent::Preview );
    SW_EXPECT_TRUE( preview._scope == sw::editor::EditorPropertyGridScope::FocusedPreview );
    SW_EXPECT_TRUE( preview.isSingleObject() );
    SW_EXPECT_TRUE( single._bMultiEdit == SW_FALSE && preview._bMultiEdit == SW_FALSE );
}

/**
 * @brief [InspectorCardRulesTest] 다중 선택은 메인 씬 카드에 편집을 선택 전부로 입히고, 오브젝트 하나의 카드가 아니다
 */
SW_TEST_CASE( InspectorCardRulesTest, MultiEditsTheWholeSelection )
{
    const sw::editor::InspectorCardPolicy multi = sw::editor::InspectorCardPolicy::forContent( sw::editor::InspectorContent::Multi );
    SW_EXPECT_TRUE( multi._scope == sw::editor::EditorPropertyGridScope::MainScene );
    SW_EXPECT_TRUE( multi._bMultiEdit == SW_TRUE );
    SW_EXPECT_FALSE( multi.isSingleObject() );
}

/**
 * @brief [InspectorCardRulesTest] 카드를 그리지 않는 내용은 씬이 없고 오브젝트 하나의 카드도 아니다
 */
SW_TEST_CASE( InspectorCardRulesTest, ContentWithoutCardsHasNoScene )
{
    using sw::editor::InspectorContent;
    for ( const InspectorContent content : { InspectorContent::NothingSelected, InspectorContent::NoActiveScene, InspectorContent::SelectionGone,
                                             InspectorContent::PreviewEmpty, InspectorContent::ImportParams } )
    {
        const sw::editor::InspectorCardPolicy rules = sw::editor::InspectorCardPolicy::forContent( content );
        SW_EXPECT_TRUE( rules._scope == sw::editor::EditorPropertyGridScope::None );
        SW_EXPECT_FALSE( rules.isSingleObject() );
    }
}

SW_TEST_FILE_END()
