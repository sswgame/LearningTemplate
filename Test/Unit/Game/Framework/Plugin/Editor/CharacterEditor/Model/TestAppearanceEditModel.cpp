#include "pch.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"
#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/AppearanceEditModel.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Plugin/Editor/CharacterEditor/Model/AppearanceEditModelTestAccess.h"

SW_TEST_FILE_BEGIN( TestAppearanceEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    CustomizationParamDef makeSlider( const utf8* pName, const utf8* pSymmetry, float32 maxValue )
    {
        CustomizationParamDef param;
        param._name     = hashed_string( pName );
        param._symmetry = hashed_string( pSymmetry );
        param._type     = CustomizationType::Slider;
        param._min      = 0.0f;
        param._max      = maxValue;
        return param;
    }
} // namespace

// 대칭 그룹의 짝은 같은 값으로 함께 바뀌고, 자기 범위로 잘린다. 그룹 밖은 그대로다.
SW_TEST_CASE( AppearanceEditModelTest, SymmetricEditMovesThePartnerWithinItsRange )
{
    const vector<CustomizationParamDef> listParameter = { makeSlider( "earL", "ear", 1.0f ), makeSlider( "earR", "ear", 0.5f ), makeSlider( "nose", "", 1.0f ) };
    CommandStack                        modelStack{ kTestLimit };
    AppearanceEditModel                 model{ modelStack };
    model.setNumberSymmetric( listParameter, listParameter[0], 0.8f );
    const CustomizationValueSet& values = model.getSelection()._customization;
    SW_REQUIRE_TRUE( values.findValue( hashed_string( "earR" ) ) != nullptr );
    SW_EXPECT_EQUAL( 0.8f, values.findValue( hashed_string( "earL" ) )->_number._x );
    SW_EXPECT_EQUAL( 0.5f, values.findValue( hashed_string( "earR" ) )->_number._x );
    SW_EXPECT_TRUE( values.findValue( hashed_string( "nose" ) ) == nullptr );
}

// 대칭 슬라이더 끌기 한 번은 짝 둘을 프레임마다 고쳐도 되돌리기 한 단계다(끄는 동안 쥐고 놓은 뒤 올린다).
SW_TEST_CASE( AppearanceEditModelTest, SymmetricSliderDragIsOneUndoStep )
{
    const vector<CustomizationParamDef> listParameter = { makeSlider( "earL", "ear", 1.0f ), makeSlider( "earR", "ear", 1.0f ) };
    CommandStack                        modelStack{ kTestLimit };
    EditInteraction                     interaction{ EditInteraction::Continuous }; // 창의 읽기 함수 자리 — 슬라이더를 끄는 중이다
    AppearanceEditModel                 model{ modelStack, SW_DELEGATE_LAMBDA( AppearanceEditModel::InteractionDelegate, [&interaction]()
                    { return interaction; } ) };
    for ( uint32 step = 1; step <= 4; ++step )
    {
        model.setNumberSymmetric( listParameter, listParameter[0], 0.2f * static_cast<float32>( step ) );
        model.flushEdit();
    }
    SW_EXPECT_EQUAL( size_t{ 0 }, modelStack.getCommandCount() );
    interaction = EditInteraction::Commit; // 놓았다
    model.flushEdit();
    SW_EXPECT_EQUAL( size_t{ 1 }, modelStack.getCommandCount() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_TRUE( model.getSelection()._customization.findValue( hashed_string( "earL" ) ) == nullptr );
    SW_EXPECT_TRUE( model.getSelection()._customization.findValue( hashed_string( "earR" ) ) == nullptr );
}

// 되돌리기 단계의 바이트는 선택의 반사 직렬화 크기다. 칸 · 층 · 꾸미기 값을 더하면 함께 는다.
SW_TEST_CASE( AppearanceEditModelTest, SnapshotBytesGrowWithNestedLists )
{
    AppearanceSelection selection;
    const uint64        emptyBytes = EditSnapshotBytes::measure( selection );
    SW_EXPECT_TRUE( emptyBytes > 0 );
    AppearanceSlotRequest helm;
    helm._slot = hashed_string( "Head" );
    helm._listDetachedPart.push_back( hashed_string( "Visor" ) );
    selection._listSlot.push_back( helm );
    const uint64 slotBytes = EditSnapshotBytes::measure( selection );
    SW_EXPECT_TRUE( slotBytes > emptyBytes );
    SkinLayerValue rose;
    rose._layer = hashed_string( "rose_tattoo" );
    selection._listSkinLayer.push_back( rose );
    SW_EXPECT_TRUE( EditSnapshotBytes::measure( selection ) > slotBytes );
}

SW_TEST_CASE( AppearanceEditModelTest, AParamWithoutAGroupHasNoPartner )
{
    const CustomizationParamDef nose = makeSlider( "nose", "", 1.0f );
    const CustomizationParamDef chin = makeSlider( "chin", "", 1.0f );
    SW_EXPECT_FALSE( AppearanceEditModelTestAccess::isSymmetryPartner( nose, chin ) );
}

// 세트 장착은 슬롯이 새로 생기거나 아이템이 달라질 때만 변경이다. 같은 세트를 다시 장착하면 무변경이고 되돌리기 단계도 남지 않는다.
SW_TEST_CASE( AppearanceEditModelTest, EquipSetAgainIsNoChange )
{
    AppearanceDatabase database;
    SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<EquipmentSetCatalog><Set id="Knight">
        <Piece slot="Head" items="helmet"/><Piece slot="OffHand" items="shield"/>
    </Set></EquipmentSetCatalog>)",
                                                           "test" ) );
    CommandStack        modelStack{ kTestLimit };
    AppearanceEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.setSlotItem( hashed_string( "Head" ), hashed_string( "hood" ) ) );
    const size_t before = modelStack.getCommandCount();

    SW_EXPECT_FALSE( model.equipSet( database, hashed_string( "Missing" ) ) );
    SW_EXPECT_TRUE( model.equipSet( database, hashed_string( "Knight" ) ) ); // Head 는 아이템이 바뀌고 OffHand 는 새로 생긴다
    SW_EXPECT_EQUAL( before + 1, modelStack.getCommandCount() );
    SW_EXPECT_TRUE( model.findSlotItem( hashed_string( "Head" ) ) == hashed_string( "helmet" ) );
    SW_EXPECT_TRUE( model.findSlotItem( hashed_string( "OffHand" ) ) == hashed_string( "shield" ) );

    SW_EXPECT_FALSE( model.equipSet( database, hashed_string( "Knight" ) ) );
    SW_EXPECT_EQUAL( before + 1, modelStack.getCommandCount() );
}

SW_TEST_FILE_END()
