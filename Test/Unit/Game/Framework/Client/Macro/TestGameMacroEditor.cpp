// GameMacroEditorTest: 편집 화면의 줄(화면 없이 `populateRows` · `pickMacroRow`, nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Macro/GameMacroEditorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Macro/GameMacroComponent.h"
#include "Game/Framework/Runtime/Gameplay/QuickSlot/QuickSlotComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGameMacroEditor )

using namespace sw;

namespace
{
    /** @brief 퀵슬롯 · 매크로 · 편집기를 단 캐릭터 하나입니다. 퀵슬롯 0 에 포션, 1 에 회복 스킬이 있습니다. */
    struct GameMacroEditorFixture
    {
        GameObjectManager     _manager;
        QuickSlotComponent*   _pQuickSlot{ nullptr };
        GameMacroComponent*  _pMacros{ nullptr };
        GameMacroEditorComponent* _pEditor{ nullptr };

        GameMacroEditorFixture()
        {
            GameObject* const pObject = _manager.createGameObject( hashed_string( "MacroUser" ) );
            _pQuickSlot               = pObject->addComponent<QuickSlotComponent>();
            _pMacros                  = pObject->addComponent<GameMacroComponent>();
            _pEditor                  = pObject->addComponent<GameMacroEditorComponent>();
            SW_REQUIRE_TRUE( _pQuickSlot->assignItem( 0, hashed_string( "potion_health" ) ) );
            SW_REQUIRE_TRUE( _pQuickSlot->assignAbility( 1, hashed_string( "GA_Heal" ) ) );
        }

        /** @brief 동작 @p verb 의 첫 줄 번호입니다. */
        int32 findRow( GameMacroEditorCommand verb ) const
        {
            vector<PanelRow> listRow;
            _pEditor->populateRows( listRow );
            for ( size_t index = 0; index < listRow.size(); ++index )
            {
                if ( listRow[index]._command == static_cast<int32>( verb ) )
                    return static_cast<int32>( index );
            }
            return static_cast<int32>( listRow.size() );
        }
    };
} // namespace

/** @brief [GameMacroEditorTest] 매크로가 없으면 퀵슬롯 칸에서 새로 만들고, 단계를 더하고 순서를 바꾼다 */
SW_TEST_CASE( GameMacroEditorTest, CreatesAndReordersSteps )
{
    GameMacroEditorFixture rig;
    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::NewMacro ) ) );
    SW_REQUIRE_TRUE( rig._pMacros->getMacros().size() == 1 );
    const hashed_string name = rig._pMacros->getMacros().front()._name;

    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::AddStep ) + 1 ) ); // 두 번째 칸(회복 스킬)
    SW_REQUIRE_TRUE( rig._pMacros->findMacro( name )->_listStep.size() == 2 );
    SW_EXPECT_FALSE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::MoveUp ) ) ); // 첫 단계는 위로 못 간다
    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::MoveDown ) ) );
    SW_EXPECT_TRUE( rig._pMacros->findMacro( name )->_listStep.front()._action._entryID == hashed_string( "GA_Heal" ) );

    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::RemoveStep ) ) );
    SW_EXPECT_TRUE( rig._pMacros->findMacro( name )->_listStep.size() == 1 );
    SW_EXPECT_FALSE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::RemoveStep ) ) ); // 마지막 단계는 남는다

    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::NewMacro ) ) ); // 둘째 매크로
    SW_EXPECT_TRUE( rig._pMacros->getMacros().size() == 2 );
}

/** @brief [GameMacroEditorTest] 방식을 바꾸고 빈 퀵슬롯에 올린다 */
SW_TEST_CASE( GameMacroEditorTest, TogglesModeAndPutsOnAnEmptySlot )
{
    GameMacroEditorFixture rig;
    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::NewMacro ) ) );
    const hashed_string name = rig._pMacros->getMacros().front()._name;

    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::ToggleMode ) ) );
    SW_EXPECT_TRUE( rig._pMacros->findMacro( name )->_mode == GameMacroRunMode::Priority );
    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::AssignQuickSlot ) ) );
    SW_EXPECT_TRUE( rig._pQuickSlot->getBar().getEntry( 2 )._kind == QuickSlotKind::Macro );
}

/** @brief [GameMacroEditorTest] 화면에서 단계의 체력 조건과 중단 체력을 돌리고, 공유 글에 남는다 */
SW_TEST_CASE( GameMacroEditorTest, CyclesHealthConditions )
{
    GameMacroEditorFixture rig;
    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::NewMacro ) ) );
    const hashed_string name = rig._pMacros->getMacros().front()._name;

    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::CycleStepHealth ) ) );
    SW_EXPECT_EQUAL( 0.75f, rig._pMacros->findMacro( name )->_listStep.front()._maxHealthRatio );
    SW_REQUIRE_TRUE( rig._pEditor->pickMacroRow( rig.findRow( GameMacroEditorCommand::CycleStopHealth ) ) );
    SW_EXPECT_EQUAL( 0.25f, rig._pMacros->findMacro( name )->_stopHealthRatio );
    const optional<GameMacro> shared = GameMacro::fromText( rig._pMacros->findMacro( name )->toText() );
    SW_REQUIRE_TRUE( shared.has_value() );
    SW_EXPECT_EQUAL( 0.75f, shared->_listStep.front()._maxHealthRatio );
    // 정책에 자원 속성이 없으면 자원 줄이 없다
    vector<PanelRow> listRow;
    rig._pEditor->populateRows( listRow );
    SW_EXPECT_TRUE( rig.findRow( GameMacroEditorCommand::CycleStepAttribute ) == static_cast<int32>( listRow.size() ) );
    SW_EXPECT_FALSE( rig._pMacros->cycleStepAttribute( name, 0 ) );
}

SW_TEST_FILE_END()
