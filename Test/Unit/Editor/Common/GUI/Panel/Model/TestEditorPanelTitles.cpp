// EditorPanelTitlesTest — 패널 표(`editor.panels.xml`): 엄격하게 읽히고, 줄마다 제목이 겹치지 않으며 보이는 이름과 아이콘 표에 있는 아이콘 이름이 있다(nogpu).
#include "pch.h"

#include "Core/Container/unordered_set.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Config/EditorDefaultAssets.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/Panel/Model/EditorPanelTitles.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorPanelTitles )

using namespace sw;
using namespace sw::editor;

/** @brief [EditorPanelTitlesTest] 배포된 표의 줄마다 탭 · Panel 메뉴 · 빈 상태에 그릴 아이콘이 있다 — 빈 이름과 아이콘 표에 없는 이름은 진다(그림 없는 탭 · Missing 그림을 두지 않는다) */
SW_TEST_CASE( EditorPanelTitlesTest, EveryRowNamesAnIconOfTheIconTable )
{
    EditorDefaultAssets assets;
    SW_REQUIRE_TRUE( EditorDefaultAssets::load( assets ) );
    EditorIconGlyphTable iconTable;
    SW_REQUIRE_TRUE( iconTable.loadFromAsset( AssetID{ assets._iconGlyphTable.get() } ) );
    EditorPanelTitleTable table;
    SW_REQUIRE_TRUE( ReflectedXMLFile::loadDesc( AssetID{ assets._panelNames.get() }, table ) );
    SW_EXPECT_TRUE( table._listPanel.empty() == false );

    unordered_set<string> uniqueTitle;
    for ( const EditorPanelTitles& row : table._listPanel )
    {
        fixed_string<constant::buffer::kMax256> message;
        formatTruncated( message, "panel '%#' (label '%#') names icon '%#'", row._title, row._label, row._icon );
        SW_EXPECT_TRUE_MSG( uniqueTitle.insert( row._title ).second, message.c_str() );
        SW_EXPECT_FALSE_MSG( row._label.empty(), message.c_str() );
        SW_EXPECT_TRUE_MSG( iconTable.findGlyph( hashed_string{ string_view{ row._icon } } ) != nullptr, message.c_str() );
    }
}

SW_TEST_FILE_END()
