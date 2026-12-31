// EditorToolModeTest — 씬 뷰 도구 모드의 등록 줄(`SW_EDITOR_TOOL_MODE`)과 활성 모드(`EditorViewportToolSubsystem`). 모드는 한 번에 하나이고, 바뀌는 때는 프레임 끝이다(nogpu).
#include "pch.h"

#include "Core/Container/EnumArray.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/EditorKeyBinding.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Viewport/Model/EditorToolModeRegistration.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrush.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrushViewModel.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorToolModeRegistration )

using namespace sw;
using namespace sw::editor;

/** @brief [EditorToolModeTest] 모드 등록 줄 하나가 같은 id · 이름 · 툴팁의 모드 켜기 명령도 올리고, 단추에 보일 아이콘과 씬 뷰 범위의 키를 갖는다. 선택 모드가 맨 앞이다 */
SW_TEST_CASE( EditorToolModeTest, EveryModeAlsoRegistersItsActivateCommand )
{
    using ModeRegistry = NamedEntryRegistry<EditorToolModeRegistration>;
    SW_REQUIRE_TRUE( ModeRegistry::getCount() > 1 );
    SW_EXPECT_TRUE( string_view{ ModeRegistry::getAt( 0 )._pID } == EditorGizmoViewModel::kModeID );
    for ( uint32 index = 0; index < ModeRegistry::getCount(); ++index )
    {
        const EditorToolModeRegistration&      mode     = ModeRegistry::getAt( index );
        const EditorCommandRegistration* const pCommand = NamedEntryRegistry<EditorCommandRegistration>::find( mode._pID );
        SW_EXPECT_FALSE_MSG( mode._info._icon.isEmpty(), mode._pID );
        SW_EXPECT_TRUE_MSG( mode._info._keyScope.getLayerName() == EditorKeyScope::panel( editorpanel::kSceneView ).getLayerName(), mode._pID );
        SW_EXPECT_TRUE_MSG( mode._info._arrKey[0].isBound(), mode._pID );
        SW_EXPECT_TRUE_MSG( pCommand != nullptr, mode._pID );
        if ( pCommand == nullptr )
            continue;
        SW_EXPECT_TRUE_MSG( string_view{ pCommand->_pLabel } == mode._pTitle, mode._pID );
        SW_EXPECT_TRUE_MSG( string_view{ pCommand->_pTooltip } == mode._pTooltip, mode._pID );
        SW_EXPECT_TRUE_MSG( pCommand->_pfnAction != nullptr, mode._pID );
    }
}

/**
 * @brief [EditorToolModeTest] 부탁한 모드는 프레임 끝(`applyRequestedMode`)에만 바뀌고, 앞 모드는 꺼진다. 등록되지 않은 id 는 지금 모드를 바꾸지 않으며, 되돌리면 선택 모드다
 * @details 음성 대조: 부탁한 자리에서 바로 바꾸면 끌던 도구가 끝 명령을 내지 못한다 — 첫 기대가 진다.
 */
SW_TEST_CASE( EditorToolModeTest, RequestedModeReplacesTheActiveOneAtTheEndOfTheFrame )
{
    EditorViewportToolSubsystem tools;
    SW_EXPECT_TRUE( tools.isModeActive( EditorGizmoViewModel::kModeID ) );

    tools.requestMode( TerrainBrushViewModel::kModeID );
    SW_EXPECT_TRUE( tools.isModeActive( EditorGizmoViewModel::kModeID ) );
    tools.applyRequestedMode();
    SW_EXPECT_TRUE( tools.isModeActive( TerrainBrushViewModel::kModeID ) );
    SW_EXPECT_FALSE( tools.isModeActive( EditorGizmoViewModel::kModeID ) );
    SW_REQUIRE_TRUE( tools.findActiveMode() != nullptr );
    SW_EXPECT_TRUE( tools.findActiveMode()->_pTool != nullptr );

    tools.applyRequestedMode(); // 부탁이 없으면 그대로다
    SW_EXPECT_TRUE( tools.isModeActive( TerrainBrushViewModel::kModeID ) );
    tools.requestMode( "viewport.mode.not_registered" );
    tools.applyRequestedMode();
    SW_EXPECT_TRUE( tools.isModeActive( TerrainBrushViewModel::kModeID ) );

    tools.requestMode( TerrainBrushViewModel::kModeID );
    tools.resetToFreshEditor();
    tools.applyRequestedMode(); // 되돌리기 앞에 한 부탁은 남지 않는다
    SW_EXPECT_TRUE( tools.isModeActive( EditorGizmoViewModel::kModeID ) );
}

/** @brief [EditorToolModeTest] 모드 범위에 키를 둔 명령은 모두 등록된 모드를 가리킨다 — 모드 id 를 잘못 적으면 그 키는 영영 켜지지 않는다 */
SW_TEST_CASE( EditorToolModeTest, ModeScopedCommandsNameARegisteredMode )
{
    EditorCommandSubsystem registry;
    EditorCommandSubsystem::appendRegistrations( registry );
    for ( const EditorCommandDesc& desc : registry.getCommands() )
    {
        const bool bKnownMode = desc._keyScope._type != EditorKeyScopeType::Mode || NamedEntryRegistry<EditorToolModeRegistration>::find( desc._keyScope._pName ) != nullptr;
        SW_EXPECT_TRUE_MSG( bKnownMode, desc._id.c_str() );
    }
}

/** @brief [EditorToolModeTest] 지형 하위 도구는 열거자마다 명령 하나로 펼쳐진다 — 이름 · 툴팁 · 키를 열거자에서 읽고, 지형 모드 범위이며, 실행하면 붓이 그 하위 도구가 된다 */
SW_TEST_CASE( EditorToolModeTest, TerrainBrushModesExpandToCommandsInTheTerrainModeScope )
{
    EditorCommandSubsystem registry;
    EditorCommandSubsystem::appendRegistrations( registry );
    TerrainBrushParams&      params = EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getTerrainBrush().getParams();
    const TerrainBrushParams saved  = params;
    for ( const TerrainBrushMode mode : EnumRange<TerrainBrushMode>{} )
    {
        const utf8* const pName = EnumNameCache::getEnumName( mode );
        string            commandID{ "terrain.brush." };
        commandID += pName;
        const EditorCommandDesc* const pDesc = registry.find( commandID );
        SW_EXPECT_TRUE_MSG( pDesc != nullptr, pName );
        if ( pDesc == nullptr )
            continue;
        SW_EXPECT_TRUE_MSG( pDesc->_label.empty() == false && pDesc->_tooltip.empty() == false, pName );
        SW_EXPECT_TRUE_MSG( pDesc->_keyScope.getLayerName() == EditorKeyScope::mode( TerrainBrushViewModel::kModeID ).getLayerName(), pName );
        SW_EXPECT_TRUE_MSG( pDesc->_arrKey[0].isBound() && pDesc->canHaveShortcut(), pName );
        SW_EXPECT_TRUE_MSG( EditorCommandSubsystem::executeDesc( *pDesc, EditorCommandTarget::none() ), pName );
        SW_EXPECT_TRUE_MSG( params._mode == mode, pName );
    }
    params = saved;
}

SW_TEST_FILE_END()
