#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSocketRig.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceState.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/AppearanceTestSlot.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabaseTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"


SW_TEST_FILE_BEGIN( TestResolvedAppearance )

using namespace sw;

namespace
{
    /** @struct ResolvedAppearanceTestAccess @brief `ResolvedAppearance` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ResolvedAppearanceTestAccess
    {
        static constexpr const utf8* kComputeHash     = "computeHash";
        static constexpr const utf8* kComputeMeshHash = "computeMeshHash";

        static uint64 computeHash( const ResolvedAppearance& resolved ) { return test::ReflectedMethod<uint64( const ResolvedAppearance&, uint64 )>::callStatic<ResolvedAppearance>( kComputeHash, resolved, computeMeshHash( resolved ) ); }
        static uint64 computeMeshHash( const ResolvedAppearance& resolved ) { return test::ReflectedMethod<uint64( const ResolvedAppearance& )>::callStatic<ResolvedAppearance>( kComputeMeshHash, resolved ); }
    };

    constexpr const utf8* kSlotsXML = R"(<SlotCatalog>
        <Slot name="Head"/><Slot name="Torso"/><Slot name="MainHand"/><Slot name="OffHand"/>
        <Occupancy id="TwoHanded" slots="MainHand,OffHand"/>
    </SlotCatalog>)";

    constexpr const utf8* kVisualsXML = R"(<ItemVisualCatalog>
        <ItemVisual id="body">
          <Part name="Body" type="Skinned" mesh="body.mesh" material="body.material" sockets="body.sockets.xml"><Variant name="Slim" mesh="slim.mesh" skeleton="slim.skeleton.xml"/></Part>
        </ItemVisual>
        <ItemVisual id="helmet" tags="Helmet.Full"><Part name="Shell" type="SocketPrefab" prefab="helmet.prefab" socket="Head,Neck" offset="0 1 0"/></ItemVisual>
        <ItemVisual id="hood"><Part name="Cloth" type="SocketPrefab" prefab="hood.prefab" socket="Head"/><Part name="Tie" type="SocketPrefab" prefab="tie.prefab" socket="Neck"/></ItemVisual>
        <ItemVisual id="rifle" occupancy="TwoHanded" customization="Gun" tags="Weapon.Rifle">
          <Part name="Gun" type="SocketPrefab" prefab="rifle.prefab" socket="Grip" sockets="rifle.sockets.xml"><Variant name="Long" prefab="rifle_long.prefab"/><MaterialVariant name="Desert" material="desert.material"/></Part>
        </ItemVisual>
        <ItemVisual id="scope"><Part name="Lens" type="SocketPrefab" prefab="lens.prefab" socket="Rail"/></ItemVisual>
        <ItemVisual id="shield" tags="Weapon.Shield"><Part name="Board" type="SocketPrefab" prefab="shield.prefab" socket="Arm"/></ItemVisual>
        <ItemVisual id="armor" defaultState="Worn">
          <Part name="Plate" type="Skinned" mesh="plate.mesh" material="plate.material">
            <Variant name="Torn" mesh="plate_torn.mesh"/><Variant name="Clean" material="plate_clean.material"/>
          </Part>
          <Part name="Strap" type="SocketPrefab" prefab="strap.prefab" socket="Back" breakMode="Detach" impulse="0 2 0"/>
          <Part name="Pad" type="SocketPrefab" prefab="pad.prefab" socket="Shoulder" breakStage="Ruined"/>
          <Part name="Rivet" type="SocketPrefab" prefab="rivet.prefab" socket="Chest"/>
          <State name="Worn"/>
          <State name="Stowed"><Place part="Strap" socket="Hip" offset="1 0 0"/><HidePart part="Rivet"/></State>
          <DamageStage name="Scuffed" threshold="0.25"><Variant part="Plate" name="Torn"/><Material part="Plate" name="_dirt" value="0.5"/></DamageStage>
          <DamageStage name="Ruined" threshold="0.75"/>
        </ItemVisual>
        <ItemVisual id="tattoo">
          <Part name="Ink" type="BodyModification"><Morph name="Flat" weight="0.25"/><Material name="_ink" value="1 0 0 1"/><HideRegion name="Chest"/><HideRegion name="Arm"/></Part>
        </ItemVisual>
        <ItemVisual id="shirt"><Part name="Cover" type="BodyModification"><HideRegion name="Chest"/></Part></ItemVisual>
        <ItemVisual id="cape_knight"><Part name="Crest" type="SocketPrefab" prefab="crest.prefab" socket="Back"/><ForBody bodies="body_other" visual="cape_other"/></ItemVisual>
        <ItemVisual id="cape_other"><Part name="OtherCrest" type="SocketPrefab" prefab="crest_other.prefab" socket="Back"/></ItemVisual>
        <ItemVisual id="body_other"><Part name="Body" type="Skinned" mesh="other.mesh" material="body.material" sockets="body.sockets.xml"/></ItemVisual>
        <ItemVisual id="sectioned_a"><Part name="Suit" type="Skinned" mesh="suit.mesh"><Section name="s0" material="red.material"/></Part></ItemVisual>
        <ItemVisual id="sectioned_b"><Part name="Suit" type="Skinned" mesh="suit.mesh"><Section name="s0" material="blue.material"/></Part></ItemVisual>
    </ItemVisualCatalog>)";

    /** @brief 슬롯 · 외형을 읽은 데이터베이스와 요청 하나입니다. 장비는 형상 변경으로 입혀 아이템 표 없이 외형을 고릅니다. */
    struct AppearanceResolverTest
    {
        ItemCatalog        _noItems; ///< 읽은 데이터베이스는 아이템 카탈로그를 빌린다(`finishLoad`) — 데이터베이스보다 오래 산다
        AppearanceDatabase _database;
        ExpandedAppearance _spec;
        ResolvedAppearance _resolved;

        AppearanceResolverTest()
            : _noItems{}
            , _database{}
            , _spec{}
            , _resolved{}
        {
            // 데이터가 쓰는 테스트 전용 태그다 — 엔진 태그 표에 없으므로 읽기 전에 선언한다.
            for ( const utf8* pTag : { "Weapon.Rifle", "Weapon.Shield", "Faction.Army", "Tidy" } )
            {
                (void)test::TestRunner::declareTestTag( pTag );
            }
            load( kSlotsXML );
            load( kVisualsXML );
            (void)AppearanceDatabaseTestAccess::finishLoad( _database, _noItems ); // 검증 결과가 아니라 아이템 표 묶기가 목적이다
            _spec._bodyVisual = hashed_string( "body" );
        }

        void load( const utf8* pXML ) { SW_REQUIRE_TRUE( _database.loadSectionFromDetachedText( pXML, "test" ) ); }

        AppearanceSlotRequest& equip( const utf8* pSlot, const utf8* pVisual ) { return test::AppearanceTestSlot::equip( _spec, pSlot, pVisual ); }

        void resolve() { ResolvedAppearance::resolve( _database, _spec, _resolved ); }

        [[nodiscard]] const ResolvedPart* findPart( const utf8* pOwner, const utf8* pPart ) const { return _resolved.findPart( hashed_string( pOwner ), hashed_string( pPart ) ); }
        [[nodiscard]] bool                hasOwner( const utf8* pOwner ) const { return _resolved.hasOwner( hashed_string( pOwner ) ); }
        [[nodiscard]] uint32              countTrace( const utf8* pSource ) const { return _resolved.countTrace( hashed_string( pSource ) ); }
    };

    /** @brief 소켓 에셋이 하나도 없는 출처입니다(몸 소켓은 덮어쓰기만으로 생긴다). */
    class NoSocketSource final : public IAppearanceSocketSource
    {
    public:
        const SocketSet* loadSocketSet( const hashed_string& /*path*/ ) override { return nullptr; }
    };
} // namespace

// 몸 · 슬롯 순서로 나오고, 소켓 이름 공간은 주인을 앞에 붙인 출처로 남는다.
SW_TEST_CASE_F( AppearanceResolverTest, BodyThenSlotsInOrder )
{
    equip( "Head", "helmet" );
    equip( "MainHand", "rifle" );
    resolve();

    SW_REQUIRE_EQUAL( _resolved._listPart.size(), size_t{ 3 } );
    SW_EXPECT_TRUE( _resolved._listPart[0]._partName == hashed_string( "Body" ) );
    SW_EXPECT_TRUE( _resolved._listPart[1]._owner == hashed_string( "Head" ) );
    SW_EXPECT_TRUE( _resolved._listPart[2]._asset == hashed_string( "rifle.prefab" ) );
    SW_EXPECT_TRUE( _resolved._listPart[2]._type == AppearancePartType::SocketPrefab );
    SW_EXPECT_TRUE( _resolved._listPart[1]._placement._listSocket.size() == 2 );
    SW_EXPECT_NEAR( _resolved._listPart[1]._placement._offset._y, 1.0f, 1.0e-6f );

    SW_REQUIRE_EQUAL( _resolved._listSocketSource.size(), size_t{ 2 } );
    SW_EXPECT_TRUE( _resolved._listSocketSource[0]._owner.empty() );
    SW_EXPECT_TRUE( _resolved._listSocketSource[1]._owner == hashed_string( "MainHand" ) );
    SW_EXPECT_TRUE( _resolved._listSocketSource[1]._socketSet == hashed_string( "rifle.sockets.xml" ) );
}

// 한 세트에 같은 체형의 변형이 둘이거나 한 변형에 같은 슬롯 조각이 둘이면 로드 오류다 — 뒤 것이 말없이 이기지 않는다.
SW_TEST_CASE( EquipmentSetCatalogTest, VariantDuplicatesAreRefused )
{
    SW_EXPECT_LOG( "Appearance.SetVariantDuplicate" );
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    AppearanceDatabase database;
    SW_EXPECT_FALSE( database.loadSectionFromDetachedText( R"(<EquipmentSetCatalog><Set id="TwoGiants">
        <Piece slot="Head" items="helmet"/>
        <Variant bodyType="Giant"><Piece slot="Head" items="hood"/></Variant>
        <Variant bodyType="Giant"><Piece slot="Head" items="helmet"/></Variant>
    </Set></EquipmentSetCatalog>)",
                                                           "test" ) );
    SW_EXPECT_FALSE( database.loadSectionFromDetachedText( R"(<EquipmentSetCatalog><Set id="TwoHeads">
        <Piece slot="Head" items="helmet"/>
        <Variant bodyType="Giant"><Piece slot="Head" items="hood"/><Piece slot="Head" items="helmet"/></Variant>
    </Set></EquipmentSetCatalog>)",
                                                           "test" ) );
    (void)database.getLoadIssues().report();
}

// 태그 수 효과의 단계는 그 태그를 단 아이템을 받는 칸의 수를 넘지 못하고, 같은 태그의 <TagSet> 은 하나다.
SW_TEST_CASE( EquipmentSetCatalogTest, TagSetTiersAreCheckedAgainstTheSlots )
{
    (void)test::TestRunner::declareTestTag( "EquipmentSetCatalogTest.Ember" );
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
        <Item id="ember_helm" slot="Head" tags="EquipmentSetCatalogTest.Ember"/><Item id="ember_ring" slot="Ring" tags="EquipmentSetCatalogTest.Ember"/><Item id="blade" slot="MainHand"/>
    </ItemCatalog>)",
                                                 "test" ) );
    constexpr const utf8* kTagSlotsXML = R"(<SlotCatalog><Slot name="Head"/><Slot name="Ring1" accept="Ring"/><Slot name="Ring2" accept="Ring"/><Slot name="MainHand"/></SlotCatalog>)";

    AppearanceDatabase fits; // 머리 칸 하나 + 반지 칸 둘 = 셋까지 낀다
    SW_REQUIRE_TRUE( fits.loadSectionFromDetachedText( kTagSlotsXML, "test" ) );
    SW_REQUIRE_TRUE( fits.loadSectionFromDetachedText( R"(<EquipmentSetCatalog><TagSet tag="EquipmentSetCatalogTest.Ember"><Bonus count="3" effects="GE_Ember"/></TagSet></EquipmentSetCatalog>)", "test" ) );
    SW_EXPECT_TRUE( AppearanceDatabaseTestAccess::finishLoad( fits, items ) );

    SW_EXPECT_LOG( "Appearance.TagSetBonusTier" );
    AppearanceDatabase tooMany;
    SW_REQUIRE_TRUE( tooMany.loadSectionFromDetachedText( kTagSlotsXML, "test" ) );
    SW_REQUIRE_TRUE( tooMany.loadSectionFromDetachedText( R"(<EquipmentSetCatalog><TagSet tag="EquipmentSetCatalogTest.Ember"><Bonus count="4" effects="GE_Ember"/></TagSet></EquipmentSetCatalog>)", "test" ) );
    SW_EXPECT_FALSE( AppearanceDatabaseTestAccess::finishLoad( tooMany, items ) );
    (void)tooMany.getLoadIssues().report();

    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    AppearanceDatabase twice;
    SW_EXPECT_FALSE( twice.loadSectionFromDetachedText( R"(<EquipmentSetCatalog>
        <TagSet tag="EquipmentSetCatalogTest.Ember"><Bonus count="1" effects="GE_Ember"/></TagSet>
        <TagSet tag="EquipmentSetCatalogTest.Ember"><Bonus count="2" effects="GE_Ember"/></TagSet>
    </EquipmentSetCatalog>)",
                                                        "test" ) );
    (void)twice.getLoadIssues().report();
}

// 장비를 바꿨다고 알리면 주소 · 판 번호가 그대로여도 다시 푼다 — 지운 장비 자리에 같은 판 번호의 새 장비가 와도 옛 해석이 남지 않는다.
SW_TEST_CASE_F( AppearanceResolverTest, StateResolvesAgainAfterEquipmentChange )
{
    CharacterAppearanceState state;
    state.initialize( _database, _spec );
    SW_EXPECT_TRUE( state.update( _database, nullptr ) );
    SW_EXPECT_FALSE( state.update( _database, nullptr ) ); // 바뀐 것이 없다
    state.markEquipmentChanged();
    SW_EXPECT_TRUE( state.update( _database, nullptr ) );
}

// 같은 사양을 다시 넣으면 다시 해석하지 않는다(조립은 바뀐 것이 없어도 사양을 다시 펼쳐 넣는다). 칸 하나가 달라지면 다시 해석한다.
SW_TEST_CASE_F( AppearanceResolverTest, StateKeepsTheResolveForTheSameSpec )
{
    CharacterAppearanceState state;
    state.initialize( _database, _spec );
    SW_EXPECT_TRUE( state.update( _database, nullptr ) );
    const uint32 resolvedSerial = state.getResolvedSerial();
    state.setSpec( _spec );
    state.setCustomization( _spec._customization );
    SW_EXPECT_FALSE( state.update( _database, nullptr ) );
    SW_EXPECT_EQUAL( resolvedSerial, state.getResolvedSerial() );

    ExpandedAppearance changed = _spec;
    changed._seed += 1;
    state.setSpec( changed );
    SW_EXPECT_TRUE( state.update( _database, nullptr ) );
}

// 미리 해석해도 지금 해석은 그대로이고, 입력이 그대로면 이어지는 `update` 가 그것을 건다. 그 사이 입력이 바뀌면 새 입력으로 다시 해석한다.
SW_TEST_CASE_F( AppearanceResolverTest, StatePreparesTheNextResolveWithoutApplyingIt )
{
    CharacterAppearanceState state;
    state.initialize( _database, _spec );
    SW_EXPECT_TRUE( state.update( _database, nullptr ) );
    SW_EXPECT_FALSE( state.prepare( _database, nullptr ) ); // 바뀐 것이 없다
    SW_EXPECT_TRUE( &state.getNextResolved() == &state.getResolved() );
    const uint32 resolvedSerial = state.getResolvedSerial();
    const size_t partCount      = state.getResolved()._listPart.size();

    equip( "Head", "helmet" );
    state.setSpec( _spec );
    SW_EXPECT_TRUE( state.prepare( _database, nullptr ) );
    SW_EXPECT_FALSE( state.prepare( _database, nullptr ) );
    SW_EXPECT_EQUAL( partCount, state.getResolved()._listPart.size() );
    SW_EXPECT_TRUE( state.getNextResolved()._listPart.size() > partCount );
    SW_EXPECT_EQUAL( resolvedSerial, state.getResolvedSerial() );

    state.markEquipmentChanged();
    SW_EXPECT_TRUE( state.prepare( _database, nullptr ) );
    SW_EXPECT_TRUE( state.update( _database, nullptr ) );
    SW_EXPECT_TRUE( state.getResolved()._listPart.size() > partCount );
    SW_EXPECT_EQUAL( resolvedSerial + 1u, state.getResolvedSerial() );
    SW_EXPECT_FALSE( state.update( _database, nullptr ) );
}

// 아이템 표를 거쳐 외형을 고르고, 표에 없으면 "외형 없음" 을 설명에 남긴다.
SW_TEST_CASE_F( AppearanceResolverTest, ItemCatalogPicksTheVisual )
{
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="iron_helm" category="Armor" slot="Head" maxStack="1" weight="1" visual="helmet"/></ItemCatalog>)", "test" ) );
    load( R"(<CustomizationSchemaCatalog><Schema id="Gun"><Slider name="Wear" min="0" max="1" default="0"/></Schema></CustomizationSchemaCatalog>)" );
    (void)AppearanceDatabaseTestAccess::finishLoad( _database, catalog ); // 생성자가 빈 표로 한 번 묶었다. 다시 묶는 것이 목적이고 검증 결과는 아래 단언이 본다

    AppearanceSlotRequest& helm = equip( "Head", "helmet" );
    helm._itemID                = hashed_string( "iron_helm" );
    helm._visibleVisual         = hashed_string{};
    AppearanceSlotRequest& odd  = equip( "Torso", "armor" );
    odd._itemID                 = hashed_string( "no_such_item" );
    odd._visibleVisual          = hashed_string{};
    resolve();

    const ResolvedPart* pShell = findPart( "Head", "Shell" );
    SW_REQUIRE_NOT_NULL( pShell );
    SW_EXPECT_TRUE( pShell->_itemID == hashed_string( "iron_helm" ) );
    SW_EXPECT_TRUE( pShell->_visualID == hashed_string( "helmet" ) );
    SW_EXPECT_FALSE( hasOwner( "Torso" ) );
    SW_EXPECT_EQUAL( countTrace( "Torso" ), 1u );
    SW_EXPECT_TRUE( _database.findItemVisual( hashed_string( "iron_helm" ) ) != nullptr );
}

// 조건이 깨진 장비는 숨고, 숨은 장비는 점유하지 않는다. 먼저 보이는 장비의 점유가 이긴다.
SW_TEST_CASE_F( AppearanceResolverTest, SuppressedAndOccupiedSlotsHide )
{
    equip( "MainHand", "rifle" );
    equip( "OffHand", "shield" );
    resolve();
    SW_EXPECT_TRUE( hasOwner( "MainHand" ) );
    SW_EXPECT_FALSE( hasOwner( "OffHand" ) );
    SW_EXPECT_EQUAL( countTrace( "MainHand" ), 2u ); // 형상 변경 · 점유

    _spec.findSlot( hashed_string( "MainHand" ) )->_bSuppressed = SW_TRUE;
    resolve();
    SW_EXPECT_FALSE( hasOwner( "MainHand" ) );
    SW_EXPECT_TRUE( hasOwner( "OffHand" ) ); // 숨은 총은 보조 손을 가리지 않는다
}

// 세트를 다 갖추면 그 칸이 완성 외형으로 바뀌고, 숨은 조각은 세지 않으며, 몸 종류별 조각을 쓴다.
SW_TEST_CASE_F( AppearanceResolverTest, SetCompletionReplacesItsSlots )
{
    load( R"(<EquipmentSetCatalog><Set id="Knight">
        <Piece slot="Head" items="helmet"/><Piece slot="OffHand" items="shield"/>
        <Variant bodyType="Giant"><Piece slot="Head" items="hood"/></Variant>
        <Complete visual="cape_knight" slots="OffHand"/>
    </Set></EquipmentSetCatalog>)" );
    equip( "Head", "helmet" );
    equip( "OffHand", "shield" );
    resolve();
    SW_EXPECT_TRUE( findPart( "OffHand", "Crest" ) != nullptr );
    SW_EXPECT_TRUE( findPart( "OffHand", "Board" ) == nullptr );
    SW_EXPECT_TRUE( findPart( "Head", "Shell" ) != nullptr );
    SW_EXPECT_EQUAL( countTrace( "Knight" ), 1u );

    _spec._bodyType = hashed_string( "Giant" );
    resolve();
    SW_EXPECT_TRUE( findPart( "OffHand", "Board" ) != nullptr ); // 거인은 두건이 조각이다

    _spec._bodyType                                         = hashed_string{};
    _spec.findSlot( hashed_string( "Head" ) )->_bSuppressed = SW_TRUE;
    resolve();
    SW_EXPECT_TRUE( findPart( "OffHand", "Board" ) != nullptr );

    // 골격이 다른 몸은 완성 표현도 그 몸의 외형(`<ForBody>`)을 입는다 — 몸 종류(Male · Female)는 골격을 가르지 않는다
    _spec.findSlot( hashed_string( "Head" ) )->_bSuppressed = SW_FALSE;
    _spec._bodyVisual                                       = hashed_string( "body_other" );
    resolve();
    SW_EXPECT_TRUE( findPart( "OffHand", "OtherCrest" ) != nullptr );
    SW_EXPECT_TRUE( findPart( "OffHand", "Crest" ) == nullptr );
}

// 조건은 태그(칸 · 아무 곳) · 캐릭터 태그 · 점유 · 몸 종류 · 체형이고 not 으로 뒤집는다. 조건이 모두 맞아야 동작한다.
SW_TEST_CASE_F( AppearanceResolverTest, RuleConditionsAllHaveToMatch )
{
    load( R"(<AppearanceRuleCatalog>
        <Rule id="TargetTag"><When target="Head" tag="Helmet.Full"/><Hide region="R1"/></Rule>
        <Rule id="WrongTarget"><When target="Torso" tag="Helmet.Full"/><Hide region="R2"/></Rule>
        <Rule id="AnyTag"><When tag="Helmet.Full"/><Hide region="R3"/></Rule>
        <Rule id="Occupied"><When occupied="Head"/><Hide region="R4"/></Rule>
        <Rule id="NotOccupied"><When occupied="Head" not="true"/><Hide region="R5"/></Rule>
        <Rule id="BodyType"><When bodyType="Giant,Dwarf"/><Hide region="R6"/></Rule>
        <Rule id="BodyShape"><When bodyShape="Heavy"/><Hide region="R7"/></Rule>
        <Rule id="CharacterTag"><When characterTag="Faction.Army"/><Hide region="R8"/></Rule>
        <Rule id="Both"><When occupied="Head"/><When occupied="Torso"/><Hide region="R9"/></Rule>
    </AppearanceRuleCatalog>)" );
    equip( "Head", "helmet" );
    _spec._bodyType = hashed_string( "Dwarf" );
    _spec._tags.addTag( "Faction.Army"_tag );
    resolve();

    const auto isHidden = [this]( const utf8* pRegion )
    { return _resolved.isRegionHidden( hashed_string( pRegion ) ); };
    SW_EXPECT_TRUE( isHidden( "R1" ) );
    SW_EXPECT_FALSE( isHidden( "R2" ) );
    SW_EXPECT_TRUE( isHidden( "R3" ) );
    SW_EXPECT_TRUE( isHidden( "R4" ) );
    SW_EXPECT_FALSE( isHidden( "R5" ) );
    SW_EXPECT_TRUE( isHidden( "R6" ) );
    SW_EXPECT_FALSE( isHidden( "R7" ) );
    SW_EXPECT_TRUE( isHidden( "R8" ) );
    SW_EXPECT_FALSE( isHidden( "R9" ) );
    SW_EXPECT_EQUAL( countTrace( "WrongTarget" ), 0u );
}

// 숨김은 대상 · 부품 · 아이템 태그로 걸고 몸은 숨지 않는다. 규칙은 서로의 결과를 조건으로 보지 않는다.
SW_TEST_CASE_F( AppearanceResolverTest, HideRulesDoNotChainAndSpareTheBody )
{
    load( R"(<AppearanceRuleCatalog>
        <Rule id="HideHelmet"><When occupied="Torso"/><Hide target="Head"/></Rule>
        <Rule id="SeesHelmet"><When occupied="Head"/><Hide region="SawHelmet"/></Rule>
        <Rule id="HideTie"><When occupied="Torso"/><Hide target="Hood" part="Tie"/></Rule>
        <Rule id="HideRifles"><When occupied="Torso"/><Hide itemTag="Weapon.Rifle"/></Rule>
    </AppearanceRuleCatalog>)" );
    equip( "Head", "helmet" );
    equip( "Torso", "armor" );
    equip( "MainHand", "rifle" );
    equip( "Hood", "hood" );
    resolve();

    SW_EXPECT_FALSE( hasOwner( "Head" ) );
    SW_EXPECT_TRUE( _resolved.isRegionHidden( hashed_string( "SawHelmet" ) ) ); // 앞 규칙이 숨겼어도 조건은 숨기기 전을 본다
    SW_EXPECT_FALSE( hasOwner( "MainHand" ) );
    SW_EXPECT_TRUE( findPart( "Hood", "Tie" ) == nullptr );
    SW_EXPECT_TRUE( findPart( "Hood", "Cloth" ) != nullptr );
    SW_EXPECT_TRUE( findPart( "", "Body" ) != nullptr );
}

// 같은 대상은 우선순위가 높은 규칙이 이기고 진 규칙도 설명에 남는다. 부품을 지목한 규칙이 전체 규칙보다 앞선다.
SW_TEST_CASE_F( AppearanceResolverTest, HigherPriorityRuleWinsAndLoserIsExplained )
{
    load( R"(<AppearanceRuleCatalog>
        <Rule id="Low" priority="1"><When occupied="Torso"/><SwapMaterial target="Torso" material="low.material"/></Rule>
        <Rule id="High" priority="5"><When occupied="Torso"/><SwapMaterial target="Torso" material="high.material"/></Rule>
        <Rule id="Part" priority="1"><When occupied="Torso"/><SwapMesh target="Torso" part="Plate" mesh="part.mesh"/></Rule>
        <Rule id="All" priority="2"><When occupied="Torso"/><SwapMesh target="Torso" mesh="all.mesh"/></Rule>
    </AppearanceRuleCatalog>)" );
    equip( "Torso", "armor" );
    resolve();

    const ResolvedPart* pPlate = findPart( "Torso", "Plate" );
    SW_REQUIRE_NOT_NULL( pPlate );
    SW_EXPECT_TRUE( pPlate->_material == hashed_string( "high.material" ) );
    SW_EXPECT_TRUE( pPlate->_asset == hashed_string( "part.mesh" ) );
    SW_EXPECT_TRUE( findPart( "Torso", "Strap" )->_asset == hashed_string( "all.mesh" ) );
    SW_EXPECT_TRUE( findPart( "Torso", "Strap" )->_material == hashed_string( "high.material" ) );
    SW_EXPECT_EQUAL( countTrace( "Low" ), 2u ); // 발동 · 짐
}

// 메시 변형은 규칙 > 피해 단계 > 꾸미기 순이고, 부품에 없는 변형은 그 부품에 영향이 없다.
SW_TEST_CASE_F( AppearanceResolverTest, VariantOrderIsRuleThenDamageThenCustomization )
{
    load( R"(<AppearanceRuleCatalog><Rule id="Clean"><When characterTag="Tidy"/><Variant target="Torso" name="Clean"/></Rule></AppearanceRuleCatalog>)" );
    AppearanceSlotRequest& armor = equip( "Torso", "armor" );
    armor._damage                = 0.5f;
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Plate" )->_variant == hashed_string( "Torn" ) );
    SW_EXPECT_TRUE( findPart( "Torso", "Plate" )->_asset == hashed_string( "plate_torn.mesh" ) );
    SW_EXPECT_TRUE( findPart( "Torso", "Plate" )->_damageStage == hashed_string( "Scuffed" ) );
    SW_EXPECT_TRUE( findPart( "Torso", "Strap" )->_variant.empty() );

    _spec._tags.addTag( "Tidy"_tag );
    resolve();
    const ResolvedPart* pPlate = findPart( "Torso", "Plate" );
    SW_EXPECT_TRUE( pPlate->_variant == hashed_string( "Clean" ) );
    SW_EXPECT_TRUE( pPlate->_asset == hashed_string( "plate.mesh" ) ); // 비워 둔 메시는 기본이다
    SW_EXPECT_TRUE( pPlate->_material == hashed_string( "plate_clean.material" ) );
}

// 피해 단계는 머티리얼 값을 더하고, 단계 아래면 멀쩡하다. 입력은 전송 정밀도로 맞춘다.
SW_TEST_CASE_F( AppearanceResolverTest, DamageStageAppliesAboveItsThreshold )
{
    AppearanceSlotRequest& armor = equip( "Torso", "armor" );
    armor._damage                = 0.2f;
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Plate" )->_damageStage.empty() );
    SW_EXPECT_TRUE( _resolved._listMaterialValue.empty() );

    _spec.findSlot( hashed_string( "Torso" ) )->_damage = 0.25f;
    resolve();
    SW_REQUIRE_EQUAL( _resolved._listMaterialValue.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( _resolved._listMaterialValue[0]._part == hashed_string( "Plate" ) );
    SW_EXPECT_TRUE( _resolved._listMaterialValue[0]._owner == hashed_string( "Torso" ) );

    SW_EXPECT_NEAR( ResolvedAppearance::snapDamage( -1.0f ), 0.0f, 1.0e-6f );
    SW_EXPECT_NEAR( ResolvedAppearance::snapDamage( 2.0f ), 1.0f, 1.0e-6f );
    SW_EXPECT_NEAR( ResolvedAppearance::snapDamage( 0.5f ), 128.0f / 255.0f, 1.0e-6f );
}

// 맞아서 · 단계로 떨어진 부품은 그리는 목록에서 떨어진 목록으로 옮겨 간다. 떨어질 수 없는 부품은 요청을 무시한다.
SW_TEST_CASE_F( AppearanceResolverTest, DetachedPartsLeaveTheDrawList )
{
    AppearanceSlotRequest& armor = equip( "Torso", "armor" );
    armor._listDetachedPart      = { hashed_string( "Strap" ), hashed_string( "Rivet" ) };
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Strap" ) == nullptr );
    SW_EXPECT_TRUE( findPart( "Torso", "Rivet" ) != nullptr );
    SW_REQUIRE_EQUAL( _resolved._listDetachedPart.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( _resolved._listDetachedPart[0]._partName == hashed_string( "Strap" ) );
    SW_EXPECT_NEAR( _resolved._listDetachedPart[0]._impulse._y, 2.0f, 1.0e-6f );
    SW_EXPECT_TRUE( _resolved._listDetachedPart[0]._bFromDamageStage == SW_FALSE );

    _spec.findSlot( hashed_string( "Torso" ) )->_listDetachedPart.clear();
    _spec.findSlot( hashed_string( "Torso" ) )->_damage = 0.9f;
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Pad" ) == nullptr );
    SW_EXPECT_TRUE( findPart( "Torso", "Strap" ) != nullptr );
    SW_REQUIRE_EQUAL( _resolved._listDetachedPart.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( _resolved._listDetachedPart[0]._bFromDamageStage == SW_TRUE );
}

// 망가지는 방식 넷: None 은 떨어지지 않고, 나머지는 방식 · 자를 영역 · 변형이 떨어진 부품에 실린다. 단계만 적은 부품은 Detach 다.
SW_TEST_CASE_F( AppearanceResolverTest, BreakModeTravelsWithTheDetachedPart )
{
    load( R"(<ItemVisualCatalog>
        <ItemVisual id="body"><Part name="Body" type="Skinned" mesh="body.mesh"/></ItemVisual>
        <ItemVisual id="brittle">
          <Part name="Fixed" type="SocketPrefab" prefab="a.prefab" socket="Back" breakMode="None"/>
          <Part name="Loose" type="SocketPrefab" prefab="b.prefab" socket="Back" breakMode="Detach"/>
          <Part name="Glass" type="SocketPrefab" prefab="c.prefab" socket="Back" breakMode="Debris" breakStrain="250"/>
          <Part name="Gauntlet" type="SocketPrefab" prefab="d.prefab" socket="Back" breakMode="Sever" severRegion="ArmLeft"/>
          <Part name="Plume" type="SocketPrefab" prefab="e.prefab" socket="Back" breakStage="Ruined"/>
          <DamageStage name="Ruined" threshold="0.75"/>
        </ItemVisual>
    </ItemVisualCatalog>)" );
    AppearanceSlotRequest& request = equip( "Torso", "brittle" );
    request._damage                = 1.0f;
    for ( const utf8* const pPart : { "Fixed", "Loose", "Glass", "Gauntlet" } )
    {
        request._listDetachedPart.push_back( hashed_string( pPart ) );
    }
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Fixed" ) != nullptr );
    SW_REQUIRE_EQUAL( _resolved._listDetachedPart.size(), size_t{ 4 } );
    const auto findDetached = [this]( const utf8* pPart )
    { return VectorUtil::findBy<&ResolvedDetachedPart::_partName>( _resolved._listDetachedPart, hashed_string( pPart ) ); };
    const ResolvedDetachedPart* const pLoose    = findDetached( "Loose" );
    const ResolvedDetachedPart* const pGlass    = findDetached( "Glass" );
    const ResolvedDetachedPart* const pSevered = findDetached( "Gauntlet" );
    const ResolvedDetachedPart* const pStaged    = findDetached( "Plume" );
    SW_REQUIRE_TRUE( pLoose != nullptr && pGlass != nullptr );
    SW_REQUIRE_TRUE( pSevered != nullptr && pStaged != nullptr );
    SW_EXPECT_TRUE( pLoose->_breakMode == AppearanceBreakMode::Detach );
    SW_EXPECT_TRUE( pGlass->_breakMode == AppearanceBreakMode::Debris );
    SW_EXPECT_NEAR( 250.0f, pGlass->_breakStrain, 1.0e-4f );
    SW_EXPECT_TRUE( pSevered->_breakMode == AppearanceBreakMode::Sever );
    SW_EXPECT_TRUE( pSevered->_severRegion == hashed_string( "ArmLeft" ) );
    SW_EXPECT_TRUE( pStaged->_breakMode == AppearanceBreakMode::Detach );
}

// 장비의 움직임(덮는 셋 · 끼는 몽타주)은 보이는 장비만 낸다. 몽타주만 다른 차림도 다른 해시라 다시 조립한다.
SW_TEST_CASE_F( AppearanceResolverTest, VisibleEquipmentGivesItsMotion )
{
    load( R"(<ItemVisualCatalog>
        <ItemVisual id="body"><Part name="Body" type="Skinned" mesh="body.mesh"/></ItemVisual>
        <ItemVisual id="greatsword" motionSet="greatsword.animset.xml" equipMontage="draw_back"/>
        <ItemVisual id="dagger"/>
    </ItemVisualCatalog>)" );
    equip( "Head", "dagger" );
    equip( "MainHand", "greatsword" );
    resolve();
    SW_REQUIRE_EQUAL( _resolved._listMotion.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( _resolved._listMotion[0]._slot == hashed_string( "MainHand" ) );
    SW_EXPECT_TRUE( _resolved._listMotion[0]._motionSet == hashed_string( "greatsword.animset.xml" ) );
    SW_EXPECT_TRUE( _resolved._listMotion[0]._equipMontage == hashed_string( "draw_back" ) );
    ResolvedAppearance otherMontage           = _resolved;
    otherMontage._listMotion[0]._equipMontage = hashed_string( "draw_hip" );
    SW_EXPECT_NOT_EQUAL( ResolvedAppearanceTestAccess::computeHash( otherMontage ), ResolvedAppearanceTestAccess::computeHash( _resolved ) );

    _spec.findSlot( hashed_string( "MainHand" ) )->_bHiddenByPlayer = SW_TRUE;
    resolve();
    SW_EXPECT_TRUE( _resolved._listMotion.empty() );
}

// 외형 상태는 부품을 옮기거나 숨기고, 없는 상태는 기본 상태로 돌아간다.
SW_TEST_CASE_F( AppearanceResolverTest, StateMovesAndHidesParts )
{
    AppearanceSlotRequest& armor = equip( "Torso", "armor" );
    armor._state                 = hashed_string( "Stowed" );
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Rivet" ) == nullptr );
    SW_EXPECT_TRUE( findPart( "Torso", "Strap" )->_placement._listSocket[0] == hashed_string( "Hip" ) );
    SW_EXPECT_TRUE( findPart( "Torso", "Strap" )->_state == hashed_string( "Stowed" ) );

    _spec.findSlot( hashed_string( "Torso" ) )->_state = hashed_string( "Nope" );
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Rivet" ) != nullptr );
    SW_EXPECT_TRUE( findPart( "Torso", "Strap" )->_placement._listSocket[0] == hashed_string( "Back" ) );
    SW_EXPECT_TRUE( findPart( "Torso", "Strap" )->_state == hashed_string( "Worn" ) );
}

// 몸 수정 부품은 그리지 않고 몸에 모프 · 값 · 숨김 영역을 건다. 숨김 영역은 처음 자리를 지켜 한 번만 남는다.
SW_TEST_CASE_F( AppearanceResolverTest, BodyModificationAppliesToTheBody )
{
    equip( "Torso", "tattoo" );
    equip( "Head", "shirt" );
    resolve();
    SW_EXPECT_FALSE( hasOwner( "Torso" ) );
    const ResolvedAppearance::Morph* pMorph = _resolved.findMorph( hashed_string{}, hashed_string( "Flat" ) );
    SW_REQUIRE_NOT_NULL( pMorph );
    SW_EXPECT_NEAR( pMorph->_weight, 0.25f, 1.0e-6f );
    SW_REQUIRE_EQUAL( _resolved._listMaterialValue.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( _resolved._listMaterialValue[0]._owner.empty() );
    SW_EXPECT_NEAR( _resolved._listMaterialValue[0]._value._x, 1.0f, 1.0e-6f );
    SW_REQUIRE_EQUAL( _resolved._listHiddenRegion.size(), size_t{ 2 } );
    SW_EXPECT_TRUE( _resolved._listHiddenRegion[0] == hashed_string( "Chest" ) );
    SW_EXPECT_TRUE( _resolved._listHiddenRegion[1] == hashed_string( "Arm" ) );
}

// 슬라이더 · 색은 정해진 곳으로 가고, 스키마에 없는 값은 버려지며, 조건이 안 맞는 값은 쓰지 않는다.
SW_TEST_CASE_F( AppearanceResolverTest, CharacterCustomizationDrivesItsTargets )
{
    load( R"(<CustomizationSchemaCatalog><Schema id="Human">
        <Slider name="Height" min="0" max="2" default="1">
          <Drive type="Morph" target="Tall" from="0" to="10"/><Drive type="BoneProportion" target="Spine" from="1" to="2"/><Drive type="MaterialScalar" target="_rough"/>
        </Slider>
        <Color name="Dye" default="1 0 0 1"><Drive type="MaterialColor" target="_color"/><Drive type="DyeChannel" target="_dye" channel="2"/><Drive type="PaletteSwap" target="_pal"/></Color>
        <Choice name="Build" default="Normal"><Option name="Normal"/><Option name="Slim" variant="Slim"/></Choice>
        <Choice name="Hood" default="Bare"><Option name="Bare"/><Option name="Up" visual="hood"/></Choice>
        <Slider name="Beard" min="0" max="1" default="0.5"><Condition parameter="Build" options="Slim"/><Drive type="Morph" target="Beard"/></Slider>
    </Schema></CustomizationSchemaCatalog>)" );
    _spec._schema = hashed_string( "Human" );
    _spec._customization.setNumber( hashed_string( "Height" ), 2.0f );
    _spec._customization.setNumber( hashed_string( "Stranger" ), 1.0f );
    resolve();

    SW_EXPECT_NEAR( _resolved.findMorph( hashed_string{}, hashed_string( "Tall" ) )->_weight, 10.0f, 1.0e-5f );
    SW_REQUIRE_EQUAL( _resolved._listBoneProportion.size(), size_t{ 1 } );
    SW_EXPECT_NEAR( _resolved._listBoneProportion[0]._value, 2.0f, 1.0e-5f );
    SW_EXPECT_EQUAL( countTrace( "Stranger" ), 1u );
    SW_EXPECT_TRUE( _resolved.findMorph( hashed_string{}, hashed_string( "Beard" ) ) == nullptr );
    SW_EXPECT_EQUAL( countTrace( "Beard" ), 1u ); // 꺼진 이유가 남는다

    uint32 scalarCount  = 0;
    uint32 dyeChannel   = 0;
    uint32 paletteCount = 0;
    for ( const ResolvedAppearance::MaterialValue& value : _resolved._listMaterialValue )
    {
        scalarCount += value._shape == ResolvedMaterialShape::Scalar ? 1u : 0u;
        dyeChannel += value._target == ResolvedMaterialTarget::DyeChannel ? static_cast<uint32>( value._channel ) : 0u;
        paletteCount += value._target == ResolvedMaterialTarget::PaletteSwap ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( scalarCount, 1u );
    SW_EXPECT_EQUAL( dyeChannel, 2u );
    SW_EXPECT_EQUAL( paletteCount, 1u );

    // 고르기: 몸의 변형을 바꾸고, 외형을 고르면 매개변수 이름이 주인인 항목이 생긴다.
    _spec._customization.setOption( hashed_string( "Build" ), hashed_string( "Slim" ) );
    _spec._customization.setOption( hashed_string( "Hood" ), hashed_string( "Up" ) );
    resolve();
    SW_EXPECT_TRUE( findPart( "", "Body" )->_asset == hashed_string( "slim.mesh" ) );
    SW_EXPECT_TRUE( findPart( "", "Body" )->_skeleton == hashed_string( "slim.skeleton.xml" ) ); // 변형이 스켈레톤도 고른다 — 외형이 런타임에 뼈 비율을 고르는 길이다
    SW_EXPECT_TRUE( findPart( "Hood", "Cloth" ) != nullptr );
    SW_EXPECT_TRUE( _resolved.findMorph( hashed_string{}, hashed_string( "Beard" ) ) != nullptr );
}

// 아이템 꾸미기: 변형 · 머티리얼 변형 · 같은 주인의 추가 외형 · 주인 앞 이름이 붙은 소켓의 부착물.
SW_TEST_CASE_F( AppearanceResolverTest, ItemCustomizationChangesThatItemOnly )
{
    load( R"(<CustomizationSchemaCatalog><Schema id="Gun">
        <Choice name="Barrel" default="Short"><Option name="Short"/><Option name="Long" variant="Long" materialVariant="Desert"/></Choice>
        <Choice name="Sight" default="Iron"><Option name="Iron"/><Option name="Scope" visual="scope"/></Choice>
        <Attachment name="Rail" socket="Rail" default="Red"><Option name="Red" prefab="red_dot.prefab" offset="0 0 1"/></Attachment>
    </Schema></CustomizationSchemaCatalog>)" );
    AppearanceSlotRequest& rifle = equip( "MainHand", "rifle" );
    rifle._customization.setOption( hashed_string( "Barrel" ), hashed_string( "Long" ) );
    rifle._customization.setOption( hashed_string( "Sight" ), hashed_string( "Scope" ) );
    rifle._customization.setOption( hashed_string( "Rail" ), hashed_string( "Red" ) );
    resolve();

    const ResolvedPart* pGun = findPart( "MainHand", "Gun" );
    SW_REQUIRE_NOT_NULL( pGun );
    SW_EXPECT_TRUE( pGun->_asset == hashed_string( "rifle_long.prefab" ) );
    SW_EXPECT_TRUE( pGun->_materialVariant == hashed_string( "Desert" ) );
    SW_EXPECT_TRUE( pGun->_material == hashed_string( "desert.material" ) );
    SW_EXPECT_TRUE( findPart( "MainHand", "Lens" ) != nullptr );
    SW_REQUIRE_EQUAL( _resolved._listAttachment.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( _resolved._listAttachment[0]._placement._listSocket[0] == hashed_string( "MainHand.Rail" ) );
    SW_EXPECT_NEAR( _resolved._listAttachment[0]._placement._offset._z, 1.0f, 1.0e-6f );
}

// 규칙의 소켓 덮어쓰기는 요청의 같은 이름을 바꾸고, 새 이름은 뒤에 붙는다. 규칙 모프는 값을 덮어쓴다.
SW_TEST_CASE_F( AppearanceResolverTest, RuleOverridesSocketsAndMorphs )
{
    load( R"(<AppearanceRuleCatalog>
        <Rule id="Socket"><When occupied="Torso"/><OverrideSocket name="Grip" parent="Hand" offset="0 1 0"/><OverrideSocket name="Extra" parent="Neck"/></Rule>
        <Rule id="Morph"><When occupied="Torso"/><Morph name="Flat" weight="0.75"/></Rule>
    </AppearanceRuleCatalog>)" );
    AppearanceSocketOverride existing;
    existing._name = hashed_string( "Grip" );
    existing._placement._listSocket.push_back( hashed_string( "Old" ) );
    _spec._listSocketOverride.push_back( existing );
    equip( "Torso", "tattoo" );
    resolve();

    SW_REQUIRE_EQUAL( _resolved._listSocketOverride.size(), size_t{ 2 } );
    SW_EXPECT_TRUE( _resolved._listSocketOverride[0]._placement._listSocket[0] == hashed_string( "Hand" ) );
    SW_EXPECT_TRUE( _resolved._listSocketOverride[1]._name == hashed_string( "Extra" ) );
    SW_EXPECT_NEAR( _resolved.findMorph( hashed_string{}, hashed_string( "Flat" ) )->_weight, 0.75f, 1.0e-6f );
    SW_EXPECT_EQUAL( _resolved._listMorph.size(), size_t{ 1 } );
}

// 같은 입력은 같은 해시다. 외형 상태만 바뀌면 병합 메시 해시는 그대로이고 전체 해시만 바뀐다.
SW_TEST_CASE_F( AppearanceResolverTest, MeshHashIgnoresWhatTheBakeDoesNotUse )
{
    AppearanceSlotRequest& armor = equip( "Torso", "armor" );
    armor._state                 = hashed_string( "Worn" );
    resolve();
    const uint64 hash     = _resolved._hash;
    const uint64 meshHash = _resolved._meshHash;
    SW_EXPECT_EQUAL( ResolvedAppearanceTestAccess::computeHash( _resolved ), hash );
    resolve();
    SW_EXPECT_EQUAL( _resolved._hash, hash );

    _spec.findSlot( hashed_string( "Torso" ) )->_state = hashed_string( "Stowed" );
    resolve();
    SW_EXPECT_EQUAL( _resolved._meshHash, meshHash );
    SW_EXPECT_NOT_EQUAL( _resolved._hash, hash );

    _resolved._listTrace.clear(); // 설명은 해시에 들지 않는다
    SW_EXPECT_EQUAL( ResolvedAppearanceTestAccess::computeHash( _resolved ), _resolved._hash );

    _spec.findSlot( hashed_string( "Torso" ) )->_damage = 0.5f; // 메시 변형이 바뀐다
    resolve();
    SW_EXPECT_NOT_EQUAL( _resolved._meshHash, meshHash );
}

// 결함: 구간 머티리얼이 병합 메시에 들어가는데 해시에 없어, 같은 메시의 다른 구간 머티리얼로 갈아입어도 옛 베이크를 다시 썼다.
SW_TEST_CASE_F( AppearanceResolverTest, MeshHashSeesSectionMaterials )
{
    equip( "Torso", "sectioned_a" );
    resolve();
    const uint64 meshHash = _resolved._meshHash;

    _spec.findSlot( hashed_string( "Torso" ) )->_visibleVisual = hashed_string( "sectioned_b" );
    resolve();
    SW_EXPECT_NOT_EQUAL( _resolved._meshHash, meshHash );
}

// 결함: 적용 모양(스칼라 · 벡터)이 다른 같은 값, 떨어진 부품의 에셋 · 배치가 해시에 들지 않았다 — "결과 전체의 해시" 가 다른 결과를 같다고 했다.
SW_TEST_CASE( AppearanceResolverHashTest, HashSeesEveryOutputField )
{
    ResolvedAppearance    base;
    ResolvedAppearance::MaterialValue value;
    value._name  = hashed_string( "_x" );
    value._value = float4( 1.0f, 0.0f, 0.0f, 0.0f );
    base._listMaterialValue.push_back( value );
    ResolvedDetachedPart detached;
    detached._partName = hashed_string( "Strap" );
    detached._asset    = hashed_string( "a.prefab" );
    base._listDetachedPart.push_back( detached );

    ResolvedAppearance scalar           = base;
    scalar._listMaterialValue[0]._shape = ResolvedMaterialShape::Scalar;
    SW_EXPECT_NOT_EQUAL( ResolvedAppearanceTestAccess::computeHash( scalar ), ResolvedAppearanceTestAccess::computeHash( base ) );
    SW_EXPECT_EQUAL( ResolvedAppearanceTestAccess::computeMeshHash( scalar ), ResolvedAppearanceTestAccess::computeMeshHash( base ) ); // 머티리얼 값은 메시를 다시 굽지 않는다(메시 해시 밖)

    ResolvedAppearance otherAsset          = base;
    otherAsset._listDetachedPart[0]._asset = hashed_string( "b.prefab" );
    SW_EXPECT_NOT_EQUAL( ResolvedAppearanceTestAccess::computeHash( otherAsset ), ResolvedAppearanceTestAccess::computeHash( base ) );

    ResolvedAppearance otherPlace                      = base;
    otherPlace._listDetachedPart[0]._placement._offset = float3{ 1.0f, 0.0f, 0.0f };
    SW_EXPECT_NOT_EQUAL( ResolvedAppearanceTestAccess::computeHash( otherPlace ), ResolvedAppearanceTestAccess::computeHash( base ) );

    ResolvedPart spritePart;
    spritePart._type          = AppearancePartType::Sprite;
    ResolvedAppearance sprite = base;
    sprite._listPart.push_back( spritePart );
    SW_EXPECT_EQUAL( ResolvedAppearanceTestAccess::computeMeshHash( sprite ), ResolvedAppearanceTestAccess::computeMeshHash( base ) ); // 스킨드가 아니면 병합에 들지 않는다
}

// 장비 상태를 요청에 옮긴다: 아이템 · 꾸미기 · 떨어진 부품 · 숨김, 피해는 맞은 값과 닳은 값 중 큰 쪽. 빈 칸은 비운다.
SW_TEST_CASE( CharacterAppearanceSpecTest, ApplyEquipmentCopiesTheInstanceState )
{
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="helm" category="Armor" slot="Head" maxStack="1" weight="1" durability="100"/></ItemCatalog>)", "test" ) );
    Equipment equipment{ catalog, "Head", nullptr, nullptr };

    InventorySlot item;
    item._itemID     = hashed_string( "helm" );
    item._count      = 1;
    item._durability = 25.0f;
    item._damage     = 0.5f;
    item._listDetachedPart.push_back( hashed_string( "Visor" ) );
    CustomizationValueSet tint;
    tint.setNumber( hashed_string( "Tint" ), 0.5f );
    tint.setSchemaVersion( 0 );
    SW_REQUIRE_TRUE( item.setCustomization( tint ) );
    vector<InventorySlot> listRemoved;
    SW_REQUIRE_TRUE( equipment.equip( hashed_string( "Head" ), item, listRemoved ) == EquipResult::Ok );

    ExpandedAppearance spec;
    spec._listSlot.resize( 2 );
    spec._listSlot[0]._slot   = hashed_string( "Head" );
    spec._listSlot[0]._state  = hashed_string( "Kept" );
    spec._listSlot[1]._slot   = hashed_string( "Unknown" );
    spec._listSlot[1]._itemID = hashed_string( "stale" );
    spec._listSlot[1]._damage = 1.0f;
    spec._listSlot[1]._listDetachedPart.push_back( hashed_string( "Stale" ) );
    spec.applyEquipment( equipment );

    SW_EXPECT_TRUE( spec._listSlot[0]._itemID == hashed_string( "helm" ) );
    SW_EXPECT_NEAR( spec._listSlot[0]._damage, ResolvedAppearance::snapDamage( 0.75f ), 1.0e-6f ); // 닳음 0.75 > 맞음 0.5
    SW_EXPECT_EQUAL( spec._listSlot[0]._listDetachedPart.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( spec._listSlot[0]._customization.findValue( hashed_string( "Tint" ) ) != nullptr );
    SW_EXPECT_TRUE( spec._listSlot[0]._state == hashed_string( "Kept" ) ); // 외형 상태는 요청의 것이다

    SW_EXPECT_TRUE( spec._listSlot[1]._itemID.empty() );
    SW_EXPECT_NEAR( spec._listSlot[1]._damage, 0.0f, 1.0e-6f );
    SW_EXPECT_TRUE( spec._listSlot[1]._listDetachedPart.empty() );
}

// 부품 숨김 규칙은 입은 순서와 상관없고(A → B 와 B → A 가 같은 결과 · 같은 해시), 겹치면 우선순위가 높은 규칙이 이유가 되며, 하나를 벗으면 그 규칙만 풀린다.
// 캐릭터 조건(태그)이 부품을 숨기고, 스킨드 부품의 숨김은 메시 해시(구운 메시 캐시 키)를 바꾼다 — 서로 다른 숨김 조합이 같은 캐시 항목을 쓰지 않는다.
SW_TEST_CASE_F( AppearanceResolverTest, PartHideRulesIgnoreWearOrderAndReleaseOnlyTheirOwn )
{
    load( R"(<AppearanceRuleCatalog>
        <Rule id="HelmHidesPad" priority="1"><When occupied="Head"/><Hide target="Torso" part="Pad"/></Rule>
        <Rule id="ShieldHidesPad" priority="5"><When target="OffHand" tag="Weapon.Shield"/><Hide target="Torso" part="Pad"/></Rule>
        <Rule id="SlimHidesRivet"><When characterTag="Build.Slim"/><Hide target="Torso" part="Rivet"/></Rule>
        <Rule id="RifleHidesPlate"><When occupied="MainHand"/><Hide target="Torso" part="Plate"/></Rule>
    </AppearanceRuleCatalog>)" );
    const hashed_string torso( "Torso" );
    // 순서 하나: 몸통 → 투구 → 방패
    equip( "Torso", "armor" );
    equip( "Head", "helmet" );
    equip( "OffHand", "shield" );
    resolve();
    const ResolvedAppearance forward = _resolved;
    // 반대 순서
    _spec._listSlot.clear();
    equip( "OffHand", "shield" );
    equip( "Head", "helmet" );
    equip( "Torso", "armor" );
    resolve();
    SW_EXPECT_EQUAL( _resolved._hash, forward._hash );
    SW_EXPECT_EQUAL( _resolved._meshHash, forward._meshHash );
    SW_REQUIRE_EQUAL( _resolved._listPart.size(), forward._listPart.size() );
    for ( size_t index = 0; index < forward._listPart.size(); ++index )
    {
        SW_EXPECT_TRUE( _resolved._listPart[index]._owner == forward._listPart[index]._owner );
        SW_EXPECT_TRUE( _resolved._listPart[index]._partName == forward._listPart[index]._partName );
    }
    SW_EXPECT_TRUE( findPart( "Torso", "Pad" ) == nullptr );
    SW_EXPECT_TRUE( _resolved.findHidingRule( torso, hashed_string( "Pad" ) ) == hashed_string( "ShieldHidesPad" ) ); // 우선순위가 높은 쪽이 이유
    SW_EXPECT_TRUE( findPart( "Torso", "Rivet" ) != nullptr );                                                        // 음성 대조: 태그가 없으면 숨기지 않는다
    SW_EXPECT_TRUE( _resolved.findHidingRule( torso, hashed_string( "Rivet" ) ).empty() );

    // 방패를 벗으면 그 규칙만 풀린다 — 투구 규칙의 숨김은 남는다
    _spec._listSlot.pop_back();
    _spec._listSlot.erase( _spec._listSlot.begin() );
    equip( "Torso", "armor" );
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Pad" ) == nullptr );
    SW_EXPECT_TRUE( _resolved.findHidingRule( torso, hashed_string( "Pad" ) ) == hashed_string( "HelmHidesPad" ) );
    // 투구도 벗으면 보인다
    _spec._listSlot.clear();
    equip( "Torso", "armor" );
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Pad" ) != nullptr );
    const uint64 plainMeshHash = _resolved._meshHash;

    // 캐릭터 조건
    _spec._tags.addTag( "Build.Slim"_tag );
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Rivet" ) == nullptr );
    SW_EXPECT_TRUE( _resolved.findHidingRule( torso, hashed_string( "Rivet" ) ) == hashed_string( "SlimHidesRivet" ) );

    // 스킨드 부품(Plate)을 숨기면 메시 해시가 달라진다
    equip( "MainHand", "rifle" );
    resolve();
    SW_EXPECT_TRUE( findPart( "Torso", "Plate" ) == nullptr );
    SW_EXPECT_NOT_EQUAL( _resolved._meshHash, plainMeshHash );
}

// 에디터가 같은 프리셋 파일을 다시 내보내면 같은 id 를 새 값으로 바꾼다.
SW_TEST_CASE( CharacterAppearanceCatalogTest, SameSourceReloadReplacesThePreset )
{
    CharacterAppearanceCatalog catalog;
    ValidationContext          context;
    XMLDocument                first;
    SW_REQUIRE_TRUE( first.parse( R"(<CharacterAppearance id="Soldier" face="face_a"/>)", "test" ) );
    SW_REQUIRE_TRUE( catalog.loadPresetFromNode( first.getRoot(), context, XMLSourceText{ "presets/soldier.appearance.xml", first.getSourceText() } ) );
    XMLDocument second;
    SW_REQUIRE_TRUE( second.parse( R"(<CharacterAppearance id="Soldier" face="face_b"/>)", "test" ) );
    SW_EXPECT_TRUE( catalog.loadPresetFromNode( second.getRoot(), context, XMLSourceText{ "presets/soldier.appearance.xml", second.getSourceText() } ) );

    SW_EXPECT_FALSE( context.hasError() );
    SW_REQUIRE_EQUAL( catalog.getPresets().size(), size_t{ 1 } );
    const CharacterAppearanceDef* pPreset = catalog.findPreset( hashed_string( "Soldier" ) );
    SW_REQUIRE_NOT_NULL( pPreset );
    SW_REQUIRE_EQUAL( pPreset->_listFace.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( pPreset->_listFace[0] == hashed_string( "face_b" ) );
}

// 다른 파일(카탈로그 파일 · 다른 프리셋 에셋)이 같은 id 를 쓰면 오류를 남기고 먼저 읽은 것을 둔다. 오류에는 두 파일 이름이 다 있다(데이터 작성자가 겹친 쪽을 찾는다).
SW_TEST_CASE( CharacterAppearanceCatalogTest, OtherSourceWithTheSameIDIsRejected )
{
    CharacterAppearanceCatalog catalog;
    ValidationContext          context;
    XMLDocument                catalogDoc;
    SW_REQUIRE_TRUE( catalogDoc.parse( R"(<CharacterAppearanceCatalog><CharacterAppearance id="Soldier" face="face_a"/></CharacterAppearanceCatalog>)", "test" ) );
    SW_REQUIRE_TRUE( catalog.load( catalogDoc.getRoot(), context, XMLSourceText{ "presets.xml", catalogDoc.getSourceText() } ) );
    XMLDocument presetDoc;
    SW_REQUIRE_TRUE( presetDoc.parse( R"(<CharacterAppearance id="Soldier" face="face_b"/>)", "test" ) );
    SW_EXPECT_FALSE( catalog.loadPresetFromNode( presetDoc.getRoot(), context, XMLSourceText{ "presets/soldier.appearance.xml", presetDoc.getSourceText() } ) );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "GameDataXML.DuplicateID" ), uint32{ 1 } );
    SW_REQUIRE_EQUAL( context.getIssues().size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( context.getIssues()[0]._message, string( "presets/soldier.appearance.xml:1: id 'Soldier' is defined twice (first in 'presets.xml')" ) );

    // 프리셋 에셋끼리 겹쳐도 같다
    XMLDocument otherDoc;
    SW_REQUIRE_TRUE( otherDoc.parse( R"(<CharacterAppearance id="Medic" face="face_a"/>)", "test" ) );
    SW_REQUIRE_TRUE( catalog.loadPresetFromNode( otherDoc.getRoot(), context, XMLSourceText{ "presets/medic.appearance.xml", otherDoc.getSourceText() } ) );
    SW_EXPECT_FALSE( catalog.loadPresetFromNode( otherDoc.getRoot(), context, XMLSourceText{ "presets/medic_copy.appearance.xml", otherDoc.getSourceText() } ) );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "GameDataXML.DuplicateID" ), uint32{ 2 } );
    SW_REQUIRE_EQUAL( context.getIssues().size(), size_t{ 2 } );
    SW_EXPECT_EQUAL( context.getIssues()[1]._message, string( "presets/medic_copy.appearance.xml:1: id 'Medic' is defined twice (first in 'presets/medic.appearance.xml')" ) );

    SW_REQUIRE_EQUAL( catalog.getPresets().size(), size_t{ 2 } );
    const CharacterAppearanceDef* pSoldier = catalog.findPreset( hashed_string( "Soldier" ) );
    SW_REQUIRE_NOT_NULL( pSoldier );
    SW_EXPECT_TRUE( pSoldier->_listFace[0] == hashed_string( "face_a" ) );
    SW_EXPECT_TRUE( pSoldier->_source == string( "presets.xml" ) );
}

// 한 파일 안에서 같은 id 를 두 번 적으면 로드가 지고 먼저 적은 것이 남는다. 오류에는 그 파일 이름이 달린다.
SW_TEST_CASE( CharacterAppearanceCatalogTest, RepeatedIDInOneFileIsRejected )
{
    CharacterAppearanceCatalog catalog;
    ValidationContext          context;
    XMLDocument                catalogDoc;
    SW_REQUIRE_TRUE( catalogDoc.parse(
        R"(<CharacterAppearanceCatalog><CharacterAppearance id="Soldier" face="face_a"/><CharacterAppearance id="Soldier" face="face_b"/></CharacterAppearanceCatalog>)", "test" ) );
    SW_EXPECT_FALSE( catalog.load( catalogDoc.getRoot(), context, XMLSourceText{ "presets.xml", catalogDoc.getSourceText() } ) );

    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "GameDataXML.DuplicateID" ), uint32{ 1 } );
    SW_REQUIRE_EQUAL( context.getIssues().size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( context.getIssues()[0]._message, string( "presets.xml:1: id 'Soldier' is defined twice (first in 'presets.xml')" ) );
    SW_EXPECT_TRUE( context.getIssues()[0]._sourceLabel.empty() ); // 파일 이름은 글 머리에 달고 문맥의 출처 이름은 바꾸지 않는다
    SW_REQUIRE_EQUAL( catalog.getPresets().size(), size_t{ 1 } );
    SW_EXPECT_TRUE( catalog.getPresets()[0]._listFace[0] == hashed_string( "face_a" ) );
}

// 정의 하나 안의 자식 목록(프리셋 값 · 견본)에 같은 키를 두 번 적으면 오류에 파일 · 원소 · 주인 id 가 다 있고 먼저 적은 것이 남는다.
SW_TEST_CASE( CharacterAppearanceCatalogTest, RepeatedChildEntryNamesItsOwner )
{
    CharacterAppearanceCatalog catalog;
    ValidationContext          context;
    XMLDocument                presetDoc;
    SW_REQUIRE_TRUE( presetDoc.parse( R"(<CharacterAppearanceCatalog><CharacterAppearance id="Soldier"><Value name="Height" value="0.5"/><Value name="Height" value="0.7"/></CharacterAppearance></CharacterAppearanceCatalog>)",
                                      "test" ) );
    SW_EXPECT_FALSE( catalog.load( presetDoc.getRoot(), context, XMLSourceText{ "presets.xml", presetDoc.getSourceText() } ) );
    SW_REQUIRE_EQUAL( context.getIssues().size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "GameDataXML.DuplicateID" ), uint32{ 1 } );
    SW_EXPECT_EQUAL( context.getIssues()[0]._message, string( "presets.xml:1: <Value> 'Height' is listed twice in 'Soldier'" ) );
    const CharacterAppearanceDef* pSoldier = catalog.findPreset( hashed_string( "Soldier" ) );
    SW_REQUIRE_NOT_NULL( pSoldier );
    SW_REQUIRE_EQUAL( pSoldier->_listValue.size(), size_t{ 1 } );
    SW_EXPECT_NEAR( pSoldier->_listValue[0]._min, 0.5f, MathUtil::kEpsilon );

    CustomizationSchemaCatalog schemas;
    ValidationContext          schemaContext;
    XMLDocument                schemaDoc;
    SW_REQUIRE_TRUE( schemaDoc.parse( R"(<CustomizationSchemaCatalog><Palette id="Lips"><Swatch name="Red" color="0.8 0 0 1"/><Swatch name="Red" color="1 0 0 1"/></Palette></CustomizationSchemaCatalog>)", "test" ) );
    SW_EXPECT_FALSE( schemas.load( schemaDoc.getRoot(), schemaContext, XMLSourceText{ "schemas.xml", {} } ) );
    SW_REQUIRE_EQUAL( schemaContext.getIssues().size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( schemaContext.getIssues()[0]._message, string( "schemas.xml: <Swatch> 'Red' is listed twice in 'Lips'" ) );
    const CustomizationSchemaCatalog::Palette* pLips = schemas.findPalette( hashed_string( "Lips" ) );
    SW_REQUIRE_NOT_NULL( pLips );
    SW_REQUIRE_EQUAL( pLips->_listSwatch.size(), size_t{ 1 } ); // 이름과 색이 함께 빠진다
    SW_EXPECT_NEAR( pLips->_listSwatch[0]._x, 0.8f, MathUtil::kEpsilon );
}

// 소켓 덮어쓰기의 부모 후보가 몸의 본 · 소켓에 하나도 없으면 몸 원점에 말없이 붙지 않고 소켓 표 오류다.
SW_TEST_CASE( AppearanceSocketRigTest, OverrideWithoutAKnownParentIsReported )
{
    CharacterBoneArray bones;
    SW_REQUIRE_TRUE( bones.addBone( hashed_string( "root" ), -1, float4x4::Identity ).has_value() );
    ResolvedAppearance resolved;
    resolved._listPart.push_back( ResolvedPart{} ); // 주인 없는 휘는 스킨드 = 몸, 소켓 에셋 없음
    AppearanceSocketOverride socketOverride;
    socketOverride._name = hashed_string( "Grip" );
    socketOverride._placement._listSocket.push_back( hashed_string( "Nope" ) );
    resolved._listSocketOverride.push_back( socketOverride );

    NoSocketSource      source;
    AppearanceSocketRig fixture;
    ValidationContext   issues;
    SW_EXPECT_FALSE( fixture.rebuild( resolved, bones, source, issues ) );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( issues, "AppearanceSocketRig.OverrideParentUnknown" ), uint32{ 1 } );

    resolved._listSocketOverride[0]._placement._listSocket[0] = hashed_string( "root" );
    ValidationContext knownIssues;
    SW_EXPECT_TRUE( fixture.rebuild( resolved, bones, source, knownIssues ) );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( knownIssues, "AppearanceSocketRig.OverrideParentUnknown" ), uint32{ 0 } );
}

// 이름으로 찾은 소켓은 그 유닛 번호와 유닛 공간 변환을 낸다. 월드 목록 없이 부르는 쪽이 그 유닛 하나의 월드만 곱한다.
SW_TEST_CASE( AppearanceSocketRigTest, SocketUnitTransformNamesItsUnit )
{
    CharacterBoneArray bones;
    SW_REQUIRE_TRUE( bones.addBone( hashed_string( "root" ), -1, float4x4::Identity ).has_value() );
    ResolvedAppearance resolved;
    resolved._listPart.push_back( ResolvedPart{} ); // 몸
    AppearanceSocketOverride socketOverride;
    socketOverride._name              = hashed_string( "Grip" );
    socketOverride._placement._offset = float3( 0.0f, 1.0f, 0.0f );
    socketOverride._placement._listSocket.push_back( hashed_string( "root" ) );
    resolved._listSocketOverride.push_back( socketOverride );

    NoSocketSource      source;
    AppearanceSocketRig fixture;
    ValidationContext   issues;
    SW_REQUIRE_TRUE( fixture.rebuild( resolved, bones, source, issues ) );

    float4x4 inUnit;
    uint32   unitIndex = AppearanceSocketRig::kNoUnit;
    SW_REQUIRE_TRUE( fixture.tryGetSocketUnitTransform( hashed_string( "Grip" ), bones, inUnit, unitIndex ) );
    SW_EXPECT_EQUAL( unitIndex, AppearanceSocketRig::kBodyUnit );
    SW_EXPECT_NEAR( inUnit.getTranslation()._y, 1.0f, MathUtil::kEpsilon );

    uint32 missingUnit = AppearanceSocketRig::kNoUnit;
    SW_EXPECT_FALSE( fixture.tryGetSocketUnitTransform( hashed_string( "Nope" ), bones, inUnit, missingUnit ) );
    SW_EXPECT_EQUAL( missingUnit, AppearanceSocketRig::kNoUnit ); // 못 찾으면 출력 칸을 건드리지 않는다
}

SW_TEST_FILE_END()
