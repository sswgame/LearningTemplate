// EditorWidgetsStringInputTest — 있는 값을 고치는 글 칸은 `string&` 판이 있어 길이 상한 없이 편집한다(고정 버퍼에 복사해 되쓰면 긴 글이 조용히 잘린다, nogpu).
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/String/fixed_string.h"

#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorWidgetsStringInput )

namespace
{
    template <typename TText, typename = void>
    struct CanInputText : std::false_type
    {
    };
    template <typename TText>
    struct CanInputText<TText, std::void_t<decltype( sw::editor::EditorWidgets::inputText( std::declval<sw::editor::EditorWidgets::WidgetID>(), std::declval<TText>(), 0 ) )>> : std::true_type
    {
    };

    template <typename TText, typename = void>
    struct CanDrawHintField : std::false_type
    {
    };
    template <typename TText>
    struct CanDrawHintField<TText, std::void_t<decltype( sw::editor::EditorWidgets::drawHintField( "", std::declval<TText>(), "", nullptr, true ) )>> : std::true_type
    {
    };

    template <typename TText, typename = void>
    struct CanDrawAssetPathField : std::false_type
    {
    };
    template <typename TText>
    struct CanDrawAssetPathField<TText, std::void_t<decltype( sw::editor::EditorWidgets::drawAssetPathField( "", std::declval<TText>(), "", nullptr, nullptr ) )>>
        : std::true_type
    {
    };
} // namespace

/**
 * @brief [EditorWidgetsStringInputTest] 인스펙터 원소 · 이름 · 태그 · 경로 칸과 그래프 주석 이름 바꾸기가 쓰는 세 입구에 `string&` 판이 있다
 */
SW_TEST_CASE( EditorWidgetsStringInputTest, EditingEntriesTakeUnboundedStrings )
{
    SW_EXPECT_TRUE( CanInputText<sw::string&>::value );
    SW_EXPECT_TRUE( CanDrawHintField<sw::string&>::value );
    SW_EXPECT_TRUE( CanDrawAssetPathField<sw::string&>::value );
    // 경로 칸은 고정 버퍼 판이 없다 — 잘리는 경로를 쓰는 칸이 새로 생기지 않는다.
    SW_EXPECT_FALSE( CanDrawAssetPathField<sw::fixed_string<sw::constant::buffer::kMax256>&>::value );
}

SW_TEST_FILE_END()
