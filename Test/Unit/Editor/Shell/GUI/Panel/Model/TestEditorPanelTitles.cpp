// EditorPanelTitlesTest — 패널 등록 줄(`SW_EDITOR_PANEL`): 이름이 겹치지 않고 아이콘이 있으며, 같은 id 의 창 열기 명령이 함께 올라간다(nogpu).
// 이름 · 툴팁이 빈 줄은 컴파일되지 않고, 아이콘 이름이 표에 있는지는 `EditorIconNames` 가 본다.
#include "pch.h"

#include "Core/Container/unordered_set.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorPanelTitles )

using namespace sw;
using namespace sw::editor;

/** @brief [EditorPanelTitlesTest] 등록된 패널마다 이름이 하나뿐이고(이름이 창 ID 다) 아이콘이 있다 — 그림 없는 탭을 두지 않는다 */
SW_TEST_CASE( EditorPanelTitlesTest, EveryPanelHasAUniqueNameAndAnIcon )
{
    using PanelRegistry = NamedEntryRegistry<EditorPanelRegistration>;
    SW_EXPECT_TRUE( PanelRegistry::getCount() > 0 );
    unordered_set<string> uniqueTitle;
    for ( uint32 index = 0; index < PanelRegistry::getCount(); ++index )
    {
        const EditorPanelRegistration& panel = PanelRegistry::getAt( index );
        SW_EXPECT_TRUE_MSG( uniqueTitle.insert( string{ panel._pTitle } ).second, panel._pID );
        SW_EXPECT_FALSE_MSG( panel._info._icon.isEmpty(), panel._pID );
    }
}

/** @brief [EditorPanelTitlesTest] 패널 등록 줄 하나가 같은 id · 이름 · 툴팁의 창 열기 명령도 올린다 — 팔레트와 단축키 창에 빠지는 패널이 없다 */
SW_TEST_CASE( EditorPanelTitlesTest, EveryPanelAlsoRegistersItsOpenCommand )
{
    using PanelRegistry = NamedEntryRegistry<EditorPanelRegistration>;
    for ( uint32 index = 0; index < PanelRegistry::getCount(); ++index )
    {
        const EditorPanelRegistration&         panel    = PanelRegistry::getAt( index );
        const EditorCommandRegistration* const pCommand = NamedEntryRegistry<EditorCommandRegistration>::find( panel._pID );
        SW_EXPECT_TRUE_MSG( pCommand != nullptr, panel._pID );
        if ( pCommand == nullptr )
            continue;
        SW_EXPECT_TRUE_MSG( string_view{ pCommand->_pLabel } == panel._pTitle, panel._pID );
        SW_EXPECT_TRUE_MSG( string_view{ pCommand->_pTooltip } == panel._pTooltip, panel._pID );
        SW_EXPECT_TRUE_MSG( pCommand->_pfnAction != nullptr, panel._pID );
    }
}

SW_TEST_FILE_END()
