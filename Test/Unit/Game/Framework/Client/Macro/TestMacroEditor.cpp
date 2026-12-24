// MacroEditorTest: 편집 화면의 줄(화면 없이 `buildRows` · `pickMacroRow`, nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Macro/MacroEditorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Macro/SkillMacroComponent.h"
#include "Game/Framework/Runtime/Gameplay/QuickSlot/QuickSlotComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMacroEditor )

using namespace sw;

namespace
{
    /** @brief 퀵슬롯 · 매크로 · 편집기를 단 캐릭터 하나입니다. 퀵슬롯 0 에 포션, 1 에 회복 스킬이 있습니다. */
    struct MacroEditorFixture
    {
        GameObjectManager     _manager;
        QuickSlotComponent*   _pQuickSlot{ nullptr };
        SkillMacroComponent*  _pMacros{ nullptr };
        MacroEditorComponent* _pEditor{ nullptr };

        MacroEditorFixture()
        {
            GameObject* const pObject = _manager.createGameObject( hashed_string( "MacroUser" ) );
            _pQuickSlot               = pObject->addComponent<QuickSlotComponent>();
            _pMacros                  = pObject->addComponent<SkillMacroComponent>();
            _pEditor                  = pObject->addComponent<MacroEditorComponent>();
            SW_REQUIRE_TRUE( _pQuickSlot->assignItem( 0, hashed_string( "potion_health" ) ) );
            SW_REQUIRE_TRUE( _pQuickSlot->assignAbility( 1, hashed_string( "GA_Heal" ) ) );
        }

        /** @brief 동작 @p verb 의 첫 줄 번호입니다. */
        int32 findRow( MacroEditorVerb verb ) const
        {
            vector<PanelRow> listRow;
            _pEditor->buildRows( listRow );
            for ( size_t index = 0; index < listRow.size(); ++index )
            {
                if ( listRow[index]._verb == static_cast<int32>( verb ) )
                    return static_cast<int32>( index );
            }
            return static_cast<int32>( listRow.size() );
        }
    };
} // namespace

/** @brief [MacroEditorTest] 매크로가 없으면 퀵슬롯 칸에서 새로 만들고, 단계를 더하고 순서를 바꾼다 */
SW_TEST_CASE( MacroEditorTest, CreatesAndReordersSteps )
{
    MacroEditorFixture rig;
    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( MacroEditorVerb::NewMacro ) ) );
    SW_REQUIRE_TRUE( rig._pMacros->getMacros().size() == 1 );
    const hashed_string name = rig._pMacros->getMacros().front()._name;

    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( MacroEditorVerb::AddStep ) + 1 ) ); // 두 번째 칸(회복 스킬)
    SW_REQUIRE_TRUE( rig._pMacros->findMacro( name )->_listStep.size() == 2 );
    SW_EXPECT_FALSE( rig._pEditor->pickMacroRow( rig.findRow( MacroEditorVerb::MoveUp ) ) ); // 첫 단계는 위로 못 간다
    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( MacroEditorVerb::MoveDown ) ) );
    SW_EXPECT_TRUE( rig._pMacros->findMacro( name )->_listStep.front()._action._id == hashed_string( "GA_Heal" ) );

    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( MacroEditorVerb::RemoveStep ) ) );
    SW_EXPECT_TRUE( rig._pMacros->findMacro( name )->_listStep.size() == 1 );
    SW_EXPECT_FALSE( rig._pEditor->pickMacroRow( rig.findRow( MacroEditorVerb::RemoveStep ) ) ); // 마지막 단계는 남는다

    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( MacroEditorVerb::NewMacro ) ) ); // 둘째 매크로
    SW_EXPECT_TRUE( rig._pMacros->getMacros().size() == 2 );
}

/** @brief [MacroEditorTest] 방식을 바꾸고 빈 퀵슬롯에 올린다 */
SW_TEST_CASE( MacroEditorTest, TogglesModeAndPutsOnAnEmptySlot )
{
    MacroEditorFixture rig;
    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( MacroEditorVerb::NewMacro ) ) );
    const hashed_string name = rig._pMacros->getMacros().front()._name;

    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( MacroEditorVerb::ToggleMode ) ) );
    SW_EXPECT_TRUE( rig._pMacros->findMacro( name )->_mode == MacroRunMode::Priority );
    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( MacroEditorVerb::AssignQuickSlot ) ) );
    SW_EXPECT_TRUE( rig._pQuickSlot->getBar().getEntry( 2 )._kind == QuickSlotKind::Macro );
}

SW_TEST_FILE_END()
