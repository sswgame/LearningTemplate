// GameMacroEditorTest: 편집 화면의 줄(화면 없이 `populateRows` · `pickMacroRow`, nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Macro/GameMacroEditorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Macro/GameMacroComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGameMacroEditor )

using namespace sw;

namespace
{
    /** @struct GameMacroEditorComponentTestAccess @brief `GameMacroEditorComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameMacroEditorComponentTestAccess
    {
        static constexpr const utf8* kPopulateRows = "populateRows";

        static void populateRows( GameMacroEditorComponent& self, vector<PanelRow>& outListRow ) { test::ReflectedMethod<void( vector<PanelRow>& )>::call( self, kPopulateRows, outListRow ); }
    };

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

        /** @brief 줄 명령(함수 이름) @p pCommand 의 첫 줄 번호입니다. */
        int32 findRow( const utf8* pCommand ) const
        {
            vector<PanelRow> listRow;
            GameMacroEditorComponentTestAccess::populateRows( *_pEditor, listRow );
            for ( size_t index = 0; index < listRow.size(); ++index )
            {
                if ( listRow[index]._command == hashed_string( pCommand ) )
                    return static_cast<int32>( index );
            }
            return static_cast<int32>( listRow.size() );
        }
    };
} // namespace

/** @brief [GameMacroEditorTest] 매크로가 없으면 퀵슬롯 칸에서 새로 만들고, 단계를 더하고 순서를 바꾼다 */
SW_TEST_CASE( GameMacroEditorTest, CreatesAndReordersSteps )
{
    GameMacroEditorFixture fixture;
    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "newMacro" ) ) );
    SW_REQUIRE_TRUE( fixture._pMacros->getMacros().size() == 1 );
    const hashed_string name = fixture._pMacros->getMacros().front()._name;

    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "addStep" ) + 1 ) ); // 두 번째 칸(회복 스킬)
    SW_REQUIRE_TRUE( fixture._pMacros->findMacro( name )->_listStep.size() == 2 );
    SW_EXPECT_FALSE( fixture._pEditor->pickMacroRow( fixture.findRow( "moveStepUp" ) ) ); // 첫 단계는 위로 못 간다
    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "moveStepDown" ) ) );
    SW_EXPECT_TRUE( fixture._pMacros->findMacro( name )->_listStep.front()._action._entryID == hashed_string( "GA_Heal" ) );

    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "removeStep" ) ) );
    SW_EXPECT_TRUE( fixture._pMacros->findMacro( name )->_listStep.size() == 1 );
    SW_EXPECT_FALSE( fixture._pEditor->pickMacroRow( fixture.findRow( "removeStep" ) ) ); // 마지막 단계는 남는다

    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "newMacro" ) ) ); // 둘째 매크로
    SW_EXPECT_TRUE( fixture._pMacros->getMacros().size() == 2 );
}

/** @brief [GameMacroEditorTest] 방식을 바꾸고 빈 퀵슬롯에 올린다 */
SW_TEST_CASE( GameMacroEditorTest, TogglesModeAndPutsOnAnEmptySlot )
{
    GameMacroEditorFixture fixture;
    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "newMacro" ) ) );
    const hashed_string name = fixture._pMacros->getMacros().front()._name;

    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "toggleMode" ) ) );
    SW_EXPECT_TRUE( fixture._pMacros->findMacro( name )->_mode == GameMacroRunMode::Priority );
    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "assignQuickSlot" ) ) );
    SW_EXPECT_TRUE( fixture._pQuickSlot->getBar().getEntry( 2 )._type == QuickSlotType::Macro );
}

/** @brief [GameMacroEditorTest] 화면에서 단계의 체력 조건과 중단 체력을 돌리고, 공유 글에 남는다 */
SW_TEST_CASE( GameMacroEditorTest, CyclesHealthConditions )
{
    GameMacroEditorFixture fixture;
    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "newMacro" ) ) );
    const hashed_string name = fixture._pMacros->getMacros().front()._name;

    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "cycleStepHealth" ) ) );
    SW_EXPECT_EQUAL( 0.75f, fixture._pMacros->findMacro( name )->_listStep.front()._maxHealthRatio );
    SW_REQUIRE_TRUE( fixture._pEditor->pickMacroRow( fixture.findRow( "cycleStopHealth" ) ) );
    SW_EXPECT_EQUAL( 0.25f, fixture._pMacros->findMacro( name )->_stopHealthRatio );
    const optional<GameMacro> shared = GameMacro::fromText( fixture._pMacros->findMacro( name )->toText() );
    SW_REQUIRE_TRUE( shared.has_value() );
    SW_EXPECT_EQUAL( 0.75f, shared->_listStep.front()._maxHealthRatio );
    // 정책에 자원 속성이 없으면 자원 줄이 없다
    vector<PanelRow> listRow;
    GameMacroEditorComponentTestAccess::populateRows( *fixture._pEditor, listRow );
    SW_EXPECT_TRUE( fixture.findRow( "cycleStepAttribute" ) == static_cast<int32>( listRow.size() ) );
    SW_EXPECT_FALSE( fixture._pMacros->cycleStepAttribute( name, 0 ) );
}

SW_TEST_FILE_END()
