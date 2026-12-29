#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/string.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidRun.h"
#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidStash.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestExtractionRaidRules )

// 출격 · 탈출 키트의 규칙: 관통 등급, 보관함과 가방의 경계 · 정산, 방어구 · 총 장비 칸, 출혈, 시야 원뿔, 벽의 가림(시야 · 탄 · 걸음), 한 판의 흐름(탈출 · 쓰러짐 · 시간 초과), 거점 창구(팔기 · 사기 · 만들기 · 의뢰), 자동 플레이 명령과 상태 왕복. 키트 Game_ExtractionRaid(nogpu).

using namespace sw;

namespace
{
    /** @struct ExtractionRaidRunTestAccess @brief `ExtractionRaidRun` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ExtractionRaidRunTestAccess
    {
        static constexpr const utf8* kIsInBase = "isInBase";
        static constexpr const utf8* kFindWornWeapon = "findWornWeapon";

        static bool                                isInBase( const ExtractionRaidRun& self ) { return test::ReflectedMethod<bool()>::call( self, kIsInBase ); }
        static const ExtractionRaidWeaponFragment* findWornWeapon( const ExtractionRaidRun& self ) { return test::ReflectedMethod<const ExtractionRaidWeaponFragment*()>::call( self, kFindWornWeapon ); }
    };

    /** @struct ExtractionRaidStashTestAccess @brief `ExtractionRaidStash` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ExtractionRaidStashTestAccess
    {
        static constexpr const utf8* kIsLocked = "isLocked";

        static bool isLocked( const ExtractionRaidStash& self ) { return test::ReflectedMethod<bool()>::call( self, kIsLocked ); }
    };

    constexpr float32 kStep = 0.25f; // 2 의 거듭제곱이라 걸음을 더해도 시계가 어긋나지 않는다

    /** @brief 판이 쓰는 아이템입니다. 탄 · 방어구 · 치료의 수치는 그 아이템 줄의 조각이다. @p pExtraXML 는 덧붙일 `<Item>` 줄이다. */
    string makeItemsXML( const utf8* pExtraXML = "" )
    {
        StringBuilder<constant::buffer::kMax4096> xml;
        xml.append( R"(<ItemCatalog>
        <Item id="round_soft" name="Soft Round" maxStack="30" value="1"><ExtractionRaidAmmo damage="20" penetration="1" bleedChance="1"/></Item>
        <Item id="round_hard" name="Hard Round" maxStack="30" value="3"><ExtractionRaidAmmo damage="30" penetration="3" bleedChance="0"/></Item>
        <Item id="vest_cloth" name="Cloth Vest" slot="Body" value="8"><ExtractionRaidArmor tier="1"/></Item>
        <Item id="vest_plate" name="Plate Vest" slot="Body" value="40"><ExtractionRaidArmor tier="3"/></Item>
        <Item id="field_wrap" name="Field Wrap" maxStack="5" value="5"><ExtractionRaidHeal amount="10" stopsBleed="true"/></Item>
        <Item id="copper_coil" name="Copper Coil" maxStack="10" value="12"/>)" );
        xml.append( pExtraXML ).append( "</ItemCatalog>" );
        return xml.toString();
    }

    /** @brief 기지(0, 0)와 탈출구(0, 20) 사이를 가로막는 벽입니다: x -3 ~ 3, z 9.5 ~ 10.5. 봇(0, 12)은 벽 북쪽에 있다. */
    constexpr const utf8* kWallXML = R"(<Wall x="0" z="10" sizeX="6" sizeZ="1"/>)";

    /** @brief 기지 하나, 탈출구 하나, 상자 하나, 방어구 등급이 @p botArmorTier 인 봇 하나인 작은 판입니다. 보관함 칸은 보급 순서(약한 탄 · 붕대 · 강한 탄 · 조끼)다. @p pWallXML 는 덧붙일 `<Wall>` 줄이다. */
    string makeRaidXML( int32 botArmorTier, const utf8* pWallXML = "" )
    {
        StringBuilder<constant::buffer::kMax4096> xml;
        xml.append( R"(<ExtractionRaidCatalog>
            <Rules raidTime="60" playerHealth="100" playerSpeed="4" bagSlots="4" stashSlots="6" visionRange="16" visionHalfAngle="45" visionNearRadius="2"
                   fireRange="14" fireInterval="0.5" interactRange="1.5" extractTime="1" bluntScale="0.4" tierFalloff="0.5" bleedDamage="2" bleedInterval="1" maxBleedCount="2"/>
            <Base x="0" z="0" radius="4"/>
            <Supply item="round_soft" count="10"/>
            <Supply item="field_wrap" count="2"/>
            <Supply item="round_hard" count="5"/>
            <Supply item="vest_plate" count="1"/>
            <Exit id="north" x="0" z="20" radius="2"/>
            <Crate id="locker" item="copper_coil" count="3" x="0" z="8"/>
            <Bot id="guard" ammo="round_soft" loot="round_hard" lootCount="4" x="0" z="12" facingX="0" facingZ="-1" health="40" sightRange="6" sightHalfAngle="60"
                 hearRadius="1" fireRange="5" fireInterval="1" accuracy="1" armorTier=")" );
        xml.append( botArmorTier ).append( R"("/>)" ).append( pWallXML ).append( "</ExtractionRaidCatalog>" );
        return xml.toString();
    }

    /** @brief 보급이 조끼 둘(천 등급 1 · 판 등급 3, 보관함 칸 0 · 1)뿐이고 가방이 두 칸인 판입니다. 끼고 벗는 차례만 본다. */
    constexpr const utf8* kTwoVestXML = R"(<ExtractionRaidCatalog>
        <Rules bagSlots="2" stashSlots="4"/>
        <Base x="0" z="0" radius="4"/>
        <Supply item="vest_cloth" count="1"/>
        <Supply item="vest_plate" count="1"/>
        <Exit id="north" x="0" z="20"/>
    </ExtractionRaidCatalog>)";

    constexpr int32 kSoftSlot = 0;
    constexpr int32 kWrapSlot = 1;
    constexpr int32 kHardSlot = 2;
    constexpr int32 kVestSlot = 3;
    constexpr int32 kSupplied = 18; // 10 + 2 + 5 + 1

    /** @brief 거점 창구가 있는 판입니다. 보관함 칸 0 은 탄, 칸 1 은 구리입니다. `<Rules>` 의 총은 사거리 4 · 간격 0.5 초라 카빈(14 · 0.25)과 갈립니다. 봇은 (0, 12). */
    constexpr const utf8* kCounterRaidXML = R"(<ExtractionRaidCatalog>
        <Rules bagSlots="4" stashSlots="6" weaponSlot="Weapon" shop="counter" fireRange="4" fireInterval="0.5"/>
        <Base x="0" z="0" radius="4"/>
        <Supply item="round_soft" count="10"/>
        <Supply item="copper_coil" count="5"/>
        <Exit id="north" x="0" z="20" radius="2"/>
        <Bot id="guard" ammo="round_soft" x="0" z="12" facingX="0" facingZ="-1" health="40"/>
    </ExtractionRaidCatalog>)";

    constexpr const utf8* kWeaponItemXML = R"(<Item id="carbine" name="Carbine" slot="Weapon" value="20"><ExtractionRaidWeapon tier="1" fireRange="14" fireInterval="0.25"/></Item>)";

    constexpr const utf8* kShopXML = R"(<ShopCatalog><Shop id="counter" currency="scrip" sellMultiplier="0.5" restockDays="0" buybackLimit="0">
        <Stock item="carbine" price="15"/>
    </Shop></ShopCatalog>)";

    constexpr const utf8* kRecipeXML = R"(<RecipeCatalog><Recipe id="weave_wrap"><In item="copper_coil" count="2"/><Out item="field_wrap" count="1"/></Recipe></RecipeCatalog>)";

    constexpr const utf8* kQuestXML = R"(<QuestCatalog>
        <Quest id="bring_coil" name="Bring"><Stage id="bring" next="paid"><Objective type="Deliver" item="copper_coil" count="1"/></Stage>
            <Stage id="paid" complete="true"><Reward scrip="60"/></Stage></Quest>
        <Quest id="hunt_guard" name="Hunt"><Stage id="hunt" next="paid"><Objective type="Kill" target="guard" count="1"/></Stage>
            <Stage id="paid" complete="true"><Reward scrip="30"/></Stage></Quest>
    </QuestCatalog>)";

    // 커서는 보관함 칸(0 ~ 5) 다음에 거래 줄이 가게 · 제작법 · 의뢰 차례로 선다.
    constexpr int32 kBuyGunCursor     = 6;
    constexpr int32 kCraftWrapCursor  = 7;
    constexpr int32 kBringQuestCursor = 8;
    constexpr int32 kHuntQuestCursor  = 9;

    struct Counter
    {
        ExtractionRaidCatalog       _catalog;
        ItemCatalog                 _items;
        ShopCatalog                 _shops;
        RecipeCatalog               _recipes;
        QuestCatalog                _quests;
        optional<ExtractionRaidRun> _run;

        [[nodiscard]] bool open()
        {
            if ( _catalog.loadFromDetachedText( kCounterRaidXML, "ExtractionRaidTest" ) == false || _items.loadFromDetachedText( makeItemsXML( kWeaponItemXML ).c_str(), "ExtractionRaidTest" ) == false )
                return false;
            if ( _shops.loadFromDetachedText( kShopXML, "ExtractionRaidTest" ) == false || _recipes.loadFromDetachedText( kRecipeXML, "ExtractionRaidTest" ) == false )
                return false;
            if ( _quests.loadFromDetachedText( kQuestXML, "ExtractionRaidTest" ) == false )
                return false;
            const ExtractionRaidCounter counter{ &_shops, &_recipes, &_quests };
            _run = ExtractionRaidRun::make( _catalog, ExtractionRaidStash{ _items, _catalog.getRules(), _quests }, 7, counter );
            return _run.has_value();
        }

        void step( const ExtractionRaidCommand& command ) { _run->update( GameSeconds{ kStep }, command ); }

        /** @brief 커서를 @p cursor 까지 넘깁니다. */
        void select( int32 cursor )
        {
            ExtractionRaidCommand command;
            command._bCursor = true;
            for ( int32 moveCount = 0; moveCount <= kHuntQuestCursor && _run->getCursor() != cursor; ++moveCount )
            {
                step( command );
            }
        }

        void interact( int32 cursor )
        {
            select( cursor );
            ExtractionRaidCommand command;
            command._bInteract = true;
            step( command );
        }

        void sell( int32 stashSlot )
        {
            select( stashSlot );
            ExtractionRaidCommand command;
            command._bSell = true;
            step( command );
        }

        /** @brief 보관함에서 @p itemID 가 든 첫 칸입니다. */
        [[nodiscard]] optional<int32> findStashSlot( const utf8* pItemID ) const
        {
            const Inventory& tab = _run->getStash().getVaultTab();
            for ( int32 slot = 0; slot < tab.getSlotCount(); ++slot )
            {
                const InventorySlot* const pPiece = tab.findFilledSlot( slot );
                if ( pPiece != nullptr && pPiece->_itemID == hashed_string( pItemID ) )
                    return slot;
            }
            return nullopt;
        }
    };

    struct Raid
    {
        ExtractionRaidCatalog       _catalog;
        ItemCatalog                 _items;
        optional<ExtractionRaidRun> _run;

        [[nodiscard]] bool open( int32 botArmorTier = 0, const utf8* pWallXML = "" )
        {
            const string xml = makeRaidXML( botArmorTier, pWallXML );
            if ( _catalog.loadFromDetachedText( xml.c_str(), "ExtractionRaidTest" ) == false )
                return false;
            if ( _items.loadFromDetachedText( makeItemsXML().c_str(), "ExtractionRaidTest" ) == false )
                return false;
            _run = ExtractionRaidRun::make( _catalog, ExtractionRaidStash{ _items, _catalog.getRules() }, 7 );
            return _run.has_value();
        }

        void step( const ExtractionRaidCommand& command = ExtractionRaidCommand{} ) { _run->update( GameSeconds{ kStep }, command ); }

        void wait( int32 stepCount )
        {
            for ( int32 index = 0; index < stepCount; ++index )
            {
                step();
            }
        }

        /** @brief 기지에서 보관함 칸 @p stashSlot 을 통째로 가방에 꺼냅니다(커서를 그 칸까지 옮긴다). */
        void take( int32 stashSlot )
        {
            ExtractionRaidCommand cursor;
            cursor._bCursor = true;
            for ( int32 moveCount = 0; moveCount < kVestSlot + 1 && _run->getCursor() != stashSlot; ++moveCount )
            {
                step( cursor );
            }
            ExtractionRaidCommand interact;
            interact._bInteract = true;
            step( interact );
        }

        /** @brief 기지를 나서 출격하고 봇을 가만히 둡니다. 플레이어는 (0, 5)에 선다. */
        void deployPacified()
        {
            _run->setPacified( true );
            _run->placePlayer( float2{ 0.0f, 5.0f } );
            step();
        }

        void fire()
        {
            ExtractionRaidCommand command;
            command._bFire = true;
            step( command );
        }

        /** @brief 장비 명령을 한 번 냅니다(가방의 더 나은 방어구를 끼거나, 없으면 낀 것을 벗는다). */
        void equip()
        {
            ExtractionRaidCommand command;
            command._bEquip = true;
            step( command );
        }

        /** @brief 자동 플레이 명령으로 한 걸음 갑니다(디렉터가 자동 플레이 때 하는 일). */
        void stepBot() { step( _run->makeBotCommand( GameSeconds{ kStep } ) ); }
    };
} // namespace

/**
 * @brief [ExtractionRaidTest] 카탈로그의 원소를 모두 읽고, 탈출구가 없는 파일과 아이템 카탈로그에 없는 아이템, 탄이 아닌 봇의 탄, 탄이 없는 아이템 카탈로그, 장비 칸에 낄 수 없는 방어구 · 총은 거절한다
 */
SW_TEST_CASE( ExtractionRaidTest, CatalogReadsEveryElementAndRefusesIncompleteData )
{
    ExtractionRaidCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( makeRaidXML( 2 ).c_str(), "ExtractionRaidTest" ) );
    SW_EXPECT_EQUAL( 4, static_cast<int32>( catalog.getSupplies().size() ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( catalog.getExits().size() ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( catalog.getCrateDefs().size() ) );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( catalog.getBots().size() ) );
    SW_EXPECT_EQUAL( 2, catalog.getBots()[0]._armorTier );

    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( makeItemsXML().c_str(), "ExtractionRaidTest" ) );
    SW_EXPECT_TRUE( catalog.validateItems( items ) );

    {
        SW_EXPECT_LOG( "XMLCatalog.NoEntries" ); // 필수 칸(<Rules> · <Base>)은 항목으로 세지 않는다
        SW_EXPECT_LOG( "ExtractionRaidCatalog.Incomplete" );
        ExtractionRaidCatalog incomplete;
        SW_EXPECT_FALSE( incomplete.loadFromDetachedText( R"(<ExtractionRaidCatalog><Rules/><Base/></ExtractionRaidCatalog>)", "ExtractionRaidTest" ) );
    }
    {
        SW_EXPECT_LOG( "ExtractionRaidCatalog.UnknownItem" );
        ExtractionRaidCatalog unknown;
        SW_REQUIRE_TRUE( unknown.loadFromDetachedText( R"(<ExtractionRaidCatalog><Rules/><Base/><Supply item="round_lost"/><Exit id="out"/></ExtractionRaidCatalog>)", "ExtractionRaidTest" ) );
        SW_EXPECT_FALSE( unknown.validateItems( items ) );
    }
    {
        SW_EXPECT_LOG( "ExtractionRaidCatalog.UnknownBotAmmo" );
        ExtractionRaidCatalog badBot; // 있는 아이템이지만 탄이 아니다
        SW_REQUIRE_TRUE( badBot.loadFromDetachedText( R"(<ExtractionRaidCatalog><Rules/><Base/><Exit id="out"/><Bot id="guard" ammo="copper_coil"/></ExtractionRaidCatalog>)", "ExtractionRaidTest" ) );
        SW_EXPECT_FALSE( badBot.validateItems( items ) );
    }
    {
        SW_EXPECT_LOG( "ExtractionRaidCatalog.ArmorNotWearable" );
        ExtractionRaidCatalog headOnly; // 조끼의 slot 은 Body 인데 장비 칸은 Head 다
        SW_REQUIRE_TRUE( headOnly.loadFromDetachedText( R"(<ExtractionRaidCatalog><Rules armorSlot="Head"/><Base/><Exit id="out"/></ExtractionRaidCatalog>)", "ExtractionRaidTest" ) );
        SW_EXPECT_FALSE( headOnly.validateItems( items ) );
    }
    {
        SW_EXPECT_LOG( "ExtractionRaidCatalog.WeaponNotWearable" );
        ItemCatalog armed; // 이 판에는 총 칸이 없다
        SW_REQUIRE_TRUE( armed.loadFromDetachedText( makeItemsXML( kWeaponItemXML ).c_str(), "ExtractionRaidTest" ) );
        SW_EXPECT_FALSE( catalog.validateItems( armed ) );
    }
    {
        SW_EXPECT_LOG( "ExtractionRaidCatalog.NoAmmo" );
        ExtractionRaidCatalog bare;
        ItemCatalog           noAmmo;
        SW_REQUIRE_TRUE( bare.loadFromDetachedText( R"(<ExtractionRaidCatalog><Rules/><Base/><Exit id="out"/></ExtractionRaidCatalog>)", "ExtractionRaidTest" ) );
        SW_REQUIRE_TRUE( noAmmo.loadFromDetachedText( R"(<ItemCatalog><Item id="copper_coil"/></ItemCatalog>)", "ExtractionRaidTest" ) );
        SW_EXPECT_FALSE( bare.validateItems( noAmmo ) );
    }
}

/**
 * @brief [ExtractionRaidTest] 총을 더하는 데 고치는 것은 아이템 한 줄이다 — 판 데이터는 그대로인데 그 아이템이 총 칸에 끼고 더 높은 등급으로 고른다
 */
SW_TEST_CASE( ExtractionRaidTest, OneItemLineAddsAGun )
{
    ExtractionRaidCatalog catalog;
    ItemCatalog           items;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCounterRaidXML, "ExtractionRaidTest" ) );
    SW_REQUIRE_TRUE( items.loadFromDetachedText( makeItemsXML( R"(<Item id="longarm" slot="Weapon"><ExtractionRaidWeapon tier="4" fireRange="21"/></Item>)" ).c_str(), "ExtractionRaidTest" ) );
    ExtractionRaidStash stash{ items, catalog.getRules() };
    SW_EXPECT_EQUAL( 1, stash.supply( hashed_string( "longarm" ), 1 ) );
    SW_EXPECT_TRUE( stash.take( 0, 1 ) == ExtractionRaidTransfer::Done );
    optional<ExtractionRaidRun> run = ExtractionRaidRun::make( catalog, std::move( stash ), 7 );
    SW_REQUIRE_TRUE( run.has_value() );
    ExtractionRaidCommand equip;
    equip._bEquip = true;
    run->update( GameSeconds{ kStep }, equip );
    SW_EXPECT_EQUAL( 4, run->computeWeaponTier() );
    SW_REQUIRE_TRUE( ExtractionRaidRunTestAccess::findWornWeapon( *run ) != nullptr );
    SW_EXPECT_NEAR( 21.0f, ExtractionRaidRunTestAccess::findWornWeapon( *run )->_fireRange, 0.001f );
}

/**
 * @brief [ExtractionRaidTest] 보급 · 상자 · 봇의 탄과 전리품은 참조 표가 아이템 키로 알아 쿠커가 그 아이템을 본다
 * @details 이 칸들이 손 형식(`hashed_string`)이면 쓰는 것만 담는 팩에서 그 아이템이 빠지고 판이 열리지 않는다.
 */
SW_TEST_CASE( ExtractionRaidTest, ItemIDsAreCatalogKeysTheCookSees )
{
    const shared_ptr<const DataCatalogReferenceRules> pRules = DataCatalogReferenceRules::load();
    SW_REQUIRE_TRUE( pRules != nullptr );
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<ExtractionRaidCatalog><Rules/><Base/><Supply item="round_soft"/><Exit id="out"/><Crate id="locker" item="vest_plate"/>
        <Bot id="guard" ammo="round_hard" loot="copper_coil"/></ExtractionRaidCatalog>)",
                                     "ExtractionRaidTest" ) );
    vector<DataCatalogKeyUse> listUse;
    pRules->collectKeyUses( document.getRoot(), listUse );
    for ( const utf8* const pItemID : { "round_soft", "vest_plate", "round_hard", "copper_coil" } )
    {
        const bool bSeen = ContainerUtil::containsIf( listUse, [pItemID]( const DataCatalogKeyUse& use )
        { return use._id == pItemID && use._pField->_tag == "ItemDef"; } );
        SW_EXPECT_TRUE_MSG( bSeen, pItemID );
    }
}

/**
 * @brief [ExtractionRaidTest] 관통 등급이 방어구 등급 이상이면 피해를 다 주고, 모자라면 둔상만 넘어가며 한 등급 더 모자랄 때마다 줄어든다
 */
SW_TEST_CASE( ExtractionRaidTest, PenetrationBelowTheArmorTierOnlyBruises )
{
    ExtractionRaidRules rules;
    rules._bluntScale  = 0.4f;
    rules._tierFalloff = 0.5f;
    ExtractionRaidAmmoFragment ammo;
    ammo._damage      = 20.0f;
    ammo._penetration = 1;

    const ExtractionRaidHit bare = ammo.computeHit( rules, 0 );
    SW_EXPECT_NEAR( 20.0f, bare._damage, 0.001f );
    SW_EXPECT_FALSE( bare._bBlocked );
    const ExtractionRaidHit same = ammo.computeHit( rules, 1 );
    SW_EXPECT_NEAR( 20.0f, same._damage, 0.001f );
    SW_EXPECT_FALSE( same._bBlocked );
    const ExtractionRaidHit oneShort = ammo.computeHit( rules, 2 );
    SW_EXPECT_NEAR( 8.0f, oneShort._damage, 0.001f );
    SW_EXPECT_TRUE( oneShort._bBlocked );
    const ExtractionRaidHit twoShort = ammo.computeHit( rules, 3 );
    SW_EXPECT_NEAR( 4.0f, twoShort._damage, 0.001f );
    SW_EXPECT_TRUE( twoShort._bBlocked );
}

/**
 * @brief [ExtractionRaidTest] 보관함은 출격 중에 잠기고, 주운 것은 출격 중에만 가방에 들어가며, 탈출 정산은 가방을 보관함으로 옮기고 한 번만 된다
 */
SW_TEST_CASE( ExtractionRaidTest, StashLocksWhileDeployedAndSettlesOnce )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( makeItemsXML().c_str(), "ExtractionRaidTest" ) );
    ExtractionRaidRules rules;
    rules._bagSlots   = 2;
    rules._stashSlots = 3;
    ExtractionRaidStash stash{ items, rules };
    const hashed_string soft( "round_soft" );
    const hashed_string salvage( "copper_coil" );

    SW_EXPECT_EQUAL( 10, stash.supply( soft, 10 ) );
    SW_EXPECT_EQUAL( 0, stash.supply( soft, 10 ) ); // 이미 그만큼 있다
    SW_EXPECT_EQUAL( 0, stash.loot( salvage, 1 ) ); // 기지에서는 줍지 못한다
    SW_EXPECT_TRUE( stash.take( 0, 10 ) == ExtractionRaidTransfer::Done );
    SW_EXPECT_EQUAL( 10, stash.countBagItems() );
    SW_EXPECT_EQUAL( 0, stash.countVaultItems() );

    stash.deploy();
    SW_EXPECT_TRUE( stash.take( 0, 1 ) == ExtractionRaidTransfer::Locked );
    SW_EXPECT_TRUE( stash.store( 0, 1 ) == ExtractionRaidTransfer::Locked );
    SW_EXPECT_EQUAL( 0, stash.supply( soft, 10 ) );
    SW_EXPECT_EQUAL( 3, stash.loot( salvage, 3 ) );
    SW_EXPECT_TRUE( stash.consume( soft, 4 ) );
    SW_EXPECT_EQUAL( 0, stash.countVaultItems() ); // 출격 중에는 보관함이 그대로다

    const ExtractionRaidSettlement settlement = stash.settle( true );
    SW_EXPECT_EQUAL( 9, settlement._keptCount );
    SW_EXPECT_EQUAL( 0, settlement._lostCount );
    SW_EXPECT_EQUAL( 6 * 1 + 3 * 12, settlement._keptValue );
    SW_EXPECT_EQUAL( 0, stash.countBagItems() );
    SW_EXPECT_EQUAL( 9, stash.countVaultItems() );
    SW_EXPECT_FALSE( ExtractionRaidStashTestAccess::isLocked( stash ) );

    const ExtractionRaidSettlement again = stash.settle( true );
    SW_EXPECT_EQUAL( 0, again._keptCount );
    SW_EXPECT_EQUAL( 9, stash.countVaultItems() );
}

/**
 * @brief [ExtractionRaidTest] 돌아오지 못한 출격은 가방을 다 잃고 보관함은 나설 때 그대로다. 탈출했어도 보관함에 자리가 없는 칸은 잃는다
 */
SW_TEST_CASE( ExtractionRaidTest, LostRaidEmptiesTheBagAndFullStashLosesTheRest )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( makeItemsXML().c_str(), "ExtractionRaidTest" ) );
    const hashed_string soft( "round_soft" );
    const hashed_string salvage( "copper_coil" );
    ExtractionRaidRules rules;
    rules._bagSlots   = 2;
    rules._stashSlots = 2;
    {
        ExtractionRaidStash stash{ items, rules };
        SW_EXPECT_EQUAL( 10, stash.supply( soft, 10 ) );
        SW_EXPECT_TRUE( stash.take( 0, 4 ) == ExtractionRaidTransfer::Done );
        stash.deploy();
        SW_EXPECT_EQUAL( 2, stash.loot( salvage, 2 ) );
        const ExtractionRaidSettlement settlement = stash.settle( false );
        SW_EXPECT_EQUAL( 0, settlement._keptCount );
        SW_EXPECT_EQUAL( 6, settlement._lostCount );
        SW_EXPECT_EQUAL( 0, stash.countBagItems() );
        SW_EXPECT_EQUAL( 6, stash.getVaultItemCount( soft ) );
    }
    rules._stashSlots = 1;
    {
        ExtractionRaidStash stash{ items, rules };
        SW_EXPECT_EQUAL( 5, stash.supply( soft, 5 ) );
        SW_EXPECT_TRUE( stash.take( 0, 5 ) == ExtractionRaidTransfer::Done );
        stash.deploy();
        SW_EXPECT_EQUAL( 3, stash.loot( salvage, 3 ) );
        const ExtractionRaidSettlement settlement = stash.settle( true ); // 칸 하나뿐인 보관함에 탄이 먼저 들어간다
        SW_EXPECT_EQUAL( 5, settlement._keptCount );
        SW_EXPECT_EQUAL( 3, settlement._lostCount );
        SW_EXPECT_EQUAL( 5, stash.countVaultItems() );
        SW_EXPECT_EQUAL( 0, stash.countBagItems() );
    }
}

/**
 * @brief [ExtractionRaidTest] 뚫은 탄만 출혈을 남기고, 출혈은 간격마다 겹 수만큼 체력을 깎으며 상한까지만 겹치고, 멎으면 더 깎이지 않는다
 */
SW_TEST_CASE( ExtractionRaidTest, BleedDrainsHealthUntilStopped )
{
    ExtractionRaidRules rules; // 출혈 2 / 1 초, 상한은 아래에서 2 겹
    rules._maxBleedCount = 2;
    ExtractionRaidBody body;
    SW_REQUIRE_TRUE( body._health.initialize( HealthRules{} ) ); // 체력 100, 재생 없음

    body.takeHit( rules, ExtractionRaidHit{ 10.0f, true }, true ); // 막힌 탄은 피를 내지 않는다
    SW_EXPECT_EQUAL( 0, body._bleedCount );
    body.takeHit( rules, ExtractionRaidHit{ 10.0f, false }, false ); // 뚫었지만 출혈 굴림이 빗나갔다
    SW_EXPECT_EQUAL( 0, body._bleedCount );
    body.takeHit( rules, ExtractionRaidHit{ 10.0f, false }, true );
    SW_EXPECT_EQUAL( 1, body._bleedCount );
    SW_EXPECT_NEAR( 70.0f, body._health.getHealth(), 0.001f );

    for ( int32 index = 0; index < 10; ++index ) // 2.5 초: 1 초 · 2 초에 한 번씩
    {
        body.updateBleed( rules, GameSeconds{ kStep } );
    }
    SW_EXPECT_NEAR( 66.0f, body._health.getHealth(), 0.001f );

    body.takeHit( rules, ExtractionRaidHit{ 10.0f, false }, true );
    body.takeHit( rules, ExtractionRaidHit{ 10.0f, false }, true );
    SW_EXPECT_EQUAL( 2, body._bleedCount ); // 상한
    SW_EXPECT_NEAR( 46.0f, body._health.getHealth(), 0.001f );
    body.updateBleed( rules, GameSeconds{ kStep } );
    body.updateBleed( rules, GameSeconds{ kStep } ); // 3 초: 두 겹이 4 를 깎는다
    SW_EXPECT_NEAR( 42.0f, body._health.getHealth(), 0.001f );

    body.stopBleed();
    for ( int32 index = 0; index < 12; ++index )
    {
        body.updateBleed( rules, GameSeconds{ kStep } );
    }
    SW_EXPECT_EQUAL( 0, body._bleedCount );
    SW_EXPECT_NEAR( 42.0f, body._health.getHealth(), 0.001f );
}

/**
 * @brief [ExtractionRaidTest] 기지에서는 보관함에서 꺼내고 넣을 수 있고, 기지를 나선 걸음에 출격해 보관함이 잠긴다
 */
SW_TEST_CASE( ExtractionRaidTest, LeavingTheBaseDeploysAndLocksTheStash )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open() );
    ExtractionRaidRun& run = *raid._run;
    SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Base );
    SW_EXPECT_EQUAL( kSupplied, run.getStash().countVaultItems() );
    SW_EXPECT_EQUAL( 0, run.getStash().countBagItems() );

    raid.take( kSoftSlot );
    SW_EXPECT_EQUAL( 10, run.getStash().countBagItems() );
    ExtractionRaidCommand store;
    store._bStore = true;
    raid.step( store );
    SW_EXPECT_EQUAL( 0, run.getStash().countBagItems() );
    SW_EXPECT_EQUAL( kSupplied, run.getStash().countVaultItems() );
    raid.take( kSoftSlot );
    SW_EXPECT_FALSE( ExtractionRaidStashTestAccess::isLocked( run.getStash() ) );

    ExtractionRaidCommand walk;
    walk._move = float2{ 0.0f, 1.0f };
    for ( int32 index = 0; index < 8 && run.getPhase() == ExtractionRaidPhase::Base; ++index ) // 초당 4 m 로 반지름 4 m 를 나선다
    {
        raid.step( walk );
    }
    SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Raid );
    SW_EXPECT_TRUE( ExtractionRaidStashTestAccess::isLocked( run.getStash() ) );
    SW_EXPECT_TRUE( run.getRaidTimeLeft() > 59.0f );
    SW_EXPECT_EQUAL( 10, run.getStash().countBagItems() );
    SW_EXPECT_EQUAL( kSupplied - 10, run.getStash().countVaultItems() );
}

/**
 * @brief [ExtractionRaidTest] 시야 원뿔 밖의 봇은 보이지 않아 겨눌 수 없고(탄도 쓰지 않는다), 돌아보면 맞힌다. 기척 반지름 안은 등 뒤여도 보인다
 */
SW_TEST_CASE( ExtractionRaidTest, VisionConeDecidesWhatThePlayerCanShoot )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open() );
    ExtractionRaidRun& run = *raid._run;
    raid.take( kSoftSlot );
    raid.deployPacified();
    SW_REQUIRE_TRUE( run.getPhase() == ExtractionRaidPhase::Raid );

    run.placePlayer( float2{ 0.0f, 6.0f } ); // 봇은 (0, 12) — 6 m 앞
    run.facePlayer( float2{ 0.0f, -1.0f } ); // 등지고 선다
    SW_EXPECT_FALSE( run.isBotVisible( 0 ) );
    SW_EXPECT_EQUAL( 0, run.countVisibleBots() );
    raid.fire();
    SW_EXPECT_EQUAL( 0, run.getShotCount() );
    SW_EXPECT_EQUAL( 10, run.getStash().countBagItems() );

    run.facePlayer( float2{ 1.0f, 0.0f } ); // 옆(90 도)도 반각 45 도 밖이다
    SW_EXPECT_FALSE( run.isBotVisible( 0 ) );

    run.facePlayer( float2{ 0.0f, 1.0f } );
    SW_EXPECT_TRUE( run.isBotVisible( 0 ) );
    SW_EXPECT_EQUAL( 1, run.countVisibleBots() );
    raid.fire();
    SW_EXPECT_EQUAL( 1, run.getShotCount() );
    SW_EXPECT_EQUAL( 9, run.getStash().countBagItems() );
    SW_EXPECT_NEAR( 20.0f, run.getBots()[0]._body._health.getHealth(), 0.001f ); // 40 에서 맨몸에 20
    SW_EXPECT_EQUAL( 1, run.getBots()[0]._body._bleedCount );

    run.placePlayer( float2{ 0.0f, 10.5f } ); // 1.5 m — 기척 반지름 2 m 안
    run.facePlayer( float2{ 0.0f, -1.0f } );
    SW_EXPECT_TRUE( run.isBotVisible( 0 ) );
}

/**
 * @brief [ExtractionRaidTest] 등급 3 방어구를 입은 봇에게 관통 1 탄은 막혀 둔상만 주고 피를 내지 못한다. 가방의 가장 높은 관통 탄(3)은 뚫는다
 */
SW_TEST_CASE( ExtractionRaidTest, ArmoredBotStopsLowPenetrationRounds )
{
    {
        Raid raid;
        SW_REQUIRE_TRUE( raid.open( 3 ) );
        ExtractionRaidRun& run = *raid._run;
        raid.take( kSoftSlot );
        raid.deployPacified();
        run.placePlayer( float2{ 0.0f, 6.0f } );
        raid.fire();
        SW_EXPECT_EQUAL( 1, run.getShotCount() );
        SW_EXPECT_EQUAL( 1, run.getBlockedCount() );
        SW_EXPECT_NEAR( 36.0f, run.getBots()[0]._body._health.getHealth(), 0.001f ); // 20 x 0.4 x 0.5
        SW_EXPECT_EQUAL( 0, run.getBots()[0]._body._bleedCount );
    }
    {
        Raid raid;
        SW_REQUIRE_TRUE( raid.open( 3 ) );
        ExtractionRaidRun& run = *raid._run;
        raid.take( kSoftSlot );
        raid.take( kHardSlot );
        SW_REQUIRE_TRUE( run.findLoadedAmmo() != nullptr );
        SW_EXPECT_TRUE( run.findLoadedAmmo()->_id == hashed_string( "round_hard" ) );
        raid.deployPacified();
        run.placePlayer( float2{ 0.0f, 6.0f } );
        raid.fire();
        SW_EXPECT_EQUAL( 0, run.getBlockedCount() );
        SW_EXPECT_NEAR( 10.0f, run.getBots()[0]._body._health.getHealth(), 0.001f ); // 40 에서 30
        SW_EXPECT_EQUAL( 4, run.getStash().getBag().getItemCount( hashed_string( "round_hard" ) ) );
    }
}

/**
 * @brief [ExtractionRaidTest] 봇은 시야 원뿔 안의 플레이어를 쏜다. 맨몸은 피해를 다 받고 피를 흘리며, 장비 칸에 낀 등급 3 조끼는 둔상만 넘기고 가방에 든 조끼는 막지 않는다. 치료는 체력을 채우고 피를 멎게 한다
 */
SW_TEST_CASE( ExtractionRaidTest, BotHitsAreBluntedByWornArmorAndHealStopsTheBleed )
{
    {
        Raid raid;
        SW_REQUIRE_TRUE( raid.open() );
        ExtractionRaidRun& run = *raid._run;
        raid.take( kWrapSlot );
        raid.deployPacified();
        SW_EXPECT_EQUAL( 0, run.computeArmorTier() );
        run.setPacified( false );
        run.placePlayer( float2{ 0.0f, 8.0f } ); // 봇의 4 m 앞 — 시야 6 m · 사거리 5 m 안
        raid.step();                             // 간격 1 초의 첫 발(명중률 1)
        SW_EXPECT_TRUE( run.getBots()[0]._bAlerted );
        SW_EXPECT_NEAR( 80.0f, run.getPlayer()._health.getHealth(), 0.001f );
        SW_EXPECT_EQUAL( 1, run.getPlayer()._bleedCount );

        run.setPacified( true );
        ExtractionRaidCommand heal;
        heal._bHeal = true;
        raid.step( heal );
        SW_EXPECT_NEAR( 90.0f, run.getPlayer()._health.getHealth(), 0.001f );
        SW_EXPECT_EQUAL( 0, run.getPlayer()._bleedCount );
        SW_EXPECT_EQUAL( 1, run.getStash().countBagItems() );
    }
    {
        Raid raid;
        SW_REQUIRE_TRUE( raid.open() );
        ExtractionRaidRun& run = *raid._run;
        raid.take( kVestSlot );
        raid.equip();
        raid.deployPacified();
        SW_EXPECT_EQUAL( 3, run.computeArmorTier() );
        run.setPacified( false );
        run.placePlayer( float2{ 0.0f, 8.0f } );
        raid.step();
        SW_EXPECT_NEAR( 96.0f, run.getPlayer()._health.getHealth(), 0.001f ); // 20 x 0.4 x 0.5
        SW_EXPECT_EQUAL( 0, run.getPlayer()._bleedCount );
    }
    {
        Raid raid;
        SW_REQUIRE_TRUE( raid.open() );
        ExtractionRaidRun& run = *raid._run;
        raid.take( kVestSlot ); // 끼지 않고 가방에 든 채 나선다
        raid.deployPacified();
        SW_EXPECT_EQUAL( 0, run.computeArmorTier() );
        run.setPacified( false );
        run.placePlayer( float2{ 0.0f, 8.0f } );
        raid.step();
        SW_EXPECT_NEAR( 80.0f, run.getPlayer()._health.getHealth(), 0.001f );
        SW_EXPECT_EQUAL( 1, run.getPlayer()._bleedCount );
    }
}

/**
 * @brief [ExtractionRaidTest] 장비 명령은 가방에서 낀 것보다 등급이 높은 방어구 가운데 가장 높은 것을 끼고 끼던 것을 가방에 돌려주며, 나은 것이 없으면 낀 것을 벗는다
 */
SW_TEST_CASE( ExtractionRaidTest, EquipWearsTheBestCarriedArmorAndTakesItOff )
{
    ExtractionRaidCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kTwoVestXML, "ExtractionRaidTest" ) );
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( makeItemsXML().c_str(), "ExtractionRaidTest" ) );
    optional<ExtractionRaidRun> made = ExtractionRaidRun::make( catalog, ExtractionRaidStash{ items, catalog.getRules() }, 7 );
    SW_REQUIRE_TRUE( made.has_value() );
    ExtractionRaidRun&         run   = *made;
    const ExtractionRaidStash& stash = run.getStash();
    const hashed_string        body( "Body" );
    const hashed_string        cloth( "vest_cloth" );
    const hashed_string        plate( "vest_plate" );
    ExtractionRaidCommand      take;
    take._bInteract = true;
    ExtractionRaidCommand next;
    next._bCursor = true;
    ExtractionRaidCommand equip;
    equip._bEquip = true;

    run.update( GameSeconds{ kStep }, equip ); // 가방도 장비 칸도 비었다
    SW_EXPECT_EQUAL( 0, run.computeArmorTier() );
    SW_EXPECT_EQUAL( 0, stash.countCarriedItems() );

    run.update( GameSeconds{ kStep }, take );     // 천 조끼(등급 1)
    SW_EXPECT_EQUAL( 0, run.computeArmorTier() ); // 가방에 든 것은 막지 않는다
    run.update( GameSeconds{ kStep }, equip );
    SW_EXPECT_EQUAL( 1, run.computeArmorTier() );
    SW_EXPECT_EQUAL( 0, stash.countBagItems() );
    SW_EXPECT_EQUAL( 1, stash.countCarriedItems() );

    run.update( GameSeconds{ kStep }, next );
    run.update( GameSeconds{ kStep }, take );  // 판 조끼(등급 3)
    run.update( GameSeconds{ kStep }, equip ); // 더 높은 것으로 바꿔 끼고 천 조끼는 가방으로 온다
    SW_EXPECT_EQUAL( 3, run.computeArmorTier() );
    SW_REQUIRE_TRUE( stash.getEquipment().findEquipped( body ) != nullptr );
    SW_EXPECT_TRUE( stash.getEquipment().findEquipped( body )->_itemID == plate );
    SW_EXPECT_EQUAL( 1, stash.getBag().getItemCount( cloth ) );
    SW_EXPECT_EQUAL( 2, stash.countCarriedItems() );

    run.update( GameSeconds{ kStep }, equip ); // 가방에 나은 것이 없다 — 벗는다
    SW_EXPECT_EQUAL( 0, run.computeArmorTier() );
    SW_EXPECT_TRUE( stash.getEquipment().findEquipped( body ) == nullptr );
    SW_EXPECT_EQUAL( 2, stash.countBagItems() );

    run.update( GameSeconds{ kStep }, equip ); // 앞 칸의 천 조끼가 아니라 등급이 가장 높은 판 조끼를 낀다
    SW_EXPECT_EQUAL( 3, run.computeArmorTier() );
    SW_EXPECT_EQUAL( 1, stash.getBag().getItemCount( cloth ) );
    SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Base );
}

/**
 * @brief [ExtractionRaidTest] 낀 방어구도 출격에 건 것이다 — 탈출하면 가방과 함께 보관함으로 가고, 쓰러지면 함께 잃는다. 어느 쪽이든 장비 칸은 빈다
 */
SW_TEST_CASE( ExtractionRaidTest, WornArmorSettlesWithTheBag )
{
    const hashed_string vest( "vest_plate" );
    {
        Raid raid;
        SW_REQUIRE_TRUE( raid.open() );
        ExtractionRaidRun& run = *raid._run;
        raid.take( kSoftSlot );
        raid.take( kVestSlot );
        raid.equip();
        SW_EXPECT_EQUAL( 10, run.getStash().countBagItems() );
        SW_EXPECT_EQUAL( 11, run.getStash().countCarriedItems() );
        raid.deployPacified();
        SW_EXPECT_EQUAL( 3, run.computeArmorTier() ); // 출격해도 낀 채다
        run.placePlayer( float2{ 0.0f, 20.0f } );
        raid.step();
        raid.wait( 4 );
        SW_REQUIRE_TRUE( run.getPhase() == ExtractionRaidPhase::Settled );
        SW_EXPECT_TRUE( run.getResult() == ExtractionRaidResult::Extracted );
        SW_EXPECT_EQUAL( 11, run.getSettlement()._keptCount );
        SW_EXPECT_EQUAL( 0, run.getSettlement()._lostCount );
        SW_EXPECT_EQUAL( 10 * 1 + 40, run.getSettlement()._keptValue );
        SW_EXPECT_EQUAL( 0, run.computeArmorTier() );
        SW_EXPECT_EQUAL( 0, run.getStash().countCarriedItems() );
        SW_EXPECT_EQUAL( 1, run.getStash().getVaultItemCount( vest ) );
        SW_EXPECT_EQUAL( kSupplied, run.getStash().countVaultItems() );
    }
    {
        Raid raid;
        SW_REQUIRE_TRUE( raid.open() );
        ExtractionRaidRun& run = *raid._run;
        raid.take( kSoftSlot );
        raid.take( kVestSlot );
        raid.equip();
        raid.deployPacified();
        run.hurtPlayer( 500.0f );
        raid.step();
        SW_REQUIRE_TRUE( run.getPhase() == ExtractionRaidPhase::Settled );
        SW_EXPECT_TRUE( run.getResult() == ExtractionRaidResult::Downed );
        SW_EXPECT_EQUAL( 0, run.getSettlement()._keptCount );
        SW_EXPECT_EQUAL( 11, run.getSettlement()._lostCount );
        SW_EXPECT_EQUAL( 0, run.computeArmorTier() );
        SW_EXPECT_EQUAL( 0, run.getStash().getVaultItemCount( vest ) );
        SW_EXPECT_EQUAL( kSupplied - 11, run.getStash().countVaultItems() );
    }
}

/**
 * @brief [ExtractionRaidTest] 기지 안의 플레이어는 봇이 보지 못하고, 쫓던 봇도 놓친다
 */
SW_TEST_CASE( ExtractionRaidTest, BaseHidesThePlayerFromBots )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open() );
    ExtractionRaidRun& run = *raid._run;
    raid.deployPacified();
    run.setPacified( false );
    run.placePlayer( float2{ 0.0f, 8.0f } );
    raid.step();
    SW_REQUIRE_TRUE( run.getBots()[0]._bAlerted );
    const float32 healthAfterFirstShot = run.getPlayer()._health.getHealth();

    run.placePlayer( float2{ 0.0f, 0.0f } ); // 기지 한가운데
    SW_EXPECT_TRUE( ExtractionRaidRunTestAccess::isInBase( run ) );
    raid.wait( 8 );
    SW_EXPECT_FALSE( run.getBots()[0]._bAlerted );
    SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Raid ); // 기지로 돌아와도 출격은 이어진다(탈출구로만 끝난다)
    SW_EXPECT_TRUE( ExtractionRaidStashTestAccess::isLocked( run.getStash() ) );
    // 맞은 피해는 첫 발뿐이다(출혈은 이어진다)
    SW_EXPECT_TRUE( run.getPlayer()._health.getHealth() > healthAfterFirstShot - 10.0f );
}

/**
 * @brief [ExtractionRaidTest] 상자와 쓰러진 봇을 뒤져 가방을 채우고 탈출구에서 버티면 탈출한다. 가방이 통째로 보관함으로 간다
 */
SW_TEST_CASE( ExtractionRaidTest, ExtractingMovesTheBagIntoTheStash )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open() );
    ExtractionRaidRun& run = *raid._run;
    raid.take( kSoftSlot );
    raid.deployPacified();
    const int32 stashBefore = run.getStash().countVaultItems();

    ExtractionRaidCommand interact;
    interact._bInteract = true;
    run.placePlayer( float2{ 0.0f, 8.0f } ); // 상자 위
    raid.step( interact );
    SW_EXPECT_EQUAL( 13, run.getStash().countBagItems() );
    SW_EXPECT_EQUAL( 0, run.getCrateLeft( 0 ) );

    run.placePlayer( float2{ 0.0f, 9.0f } );
    raid.fire(); // 20
    raid.wait( 2 );
    raid.fire(); // 40 — 쓰러진다
    SW_EXPECT_EQUAL( 0, run.countLivingBots() );
    run.placePlayer( float2{ 0.0f, 12.0f } ); // 주검 위
    raid.step( interact );
    SW_EXPECT_EQUAL( 0, run.getBots()[0]._lootLeft );
    SW_EXPECT_EQUAL( 15, run.getStash().countBagItems() ); // 탄 8 + 구리 3 + 강한 탄 4

    run.placePlayer( float2{ 0.0f, 20.0f } ); // 탈출구
    raid.step();
    SW_EXPECT_TRUE( run.getExtractTimeLeft() > 0.0f );
    SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Raid );
    raid.wait( 4 ); // 1 초
    SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Settled );
    SW_EXPECT_TRUE( run.getResult() == ExtractionRaidResult::Extracted );
    SW_EXPECT_EQUAL( 15, run.getSettlement()._keptCount );
    SW_EXPECT_EQUAL( 0, run.getSettlement()._lostCount );
    SW_EXPECT_EQUAL( 8 * 1 + 3 * 12 + 4 * 3, run.getSettlement()._keptValue );
    SW_EXPECT_EQUAL( 0, run.getStash().countBagItems() );
    SW_EXPECT_EQUAL( stashBefore + 15, run.getStash().countVaultItems() );
    SW_EXPECT_FALSE( ExtractionRaidStashTestAccess::isLocked( run.getStash() ) );
}

/**
 * @brief [ExtractionRaidTest] 탈출구를 벗어나면 버틴 시간이 처음으로 돌아간다
 */
SW_TEST_CASE( ExtractionRaidTest, LeavingTheExitRestartsTheHold )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open() );
    ExtractionRaidRun& run = *raid._run;
    raid.deployPacified();
    run.placePlayer( float2{ 0.0f, 20.0f } );
    raid.wait( 3 );
    SW_EXPECT_TRUE( run.getExtractTimeLeft() > 0.0f );
    run.placePlayer( float2{ 0.0f, 15.0f } );
    raid.step();
    SW_EXPECT_NEAR( 0.0f, run.getExtractTimeLeft(), 0.001f );
    run.placePlayer( float2{ 0.0f, 20.0f } );
    raid.wait( 4 );
    SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Raid ); // 다시 1 초를 다 버텨야 한다
    raid.step();
    SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Settled );
}

/**
 * @brief [ExtractionRaidTest] 쓰러지거나 시간이 다하면 가방을 잃고 보관함은 나설 때 그대로다
 */
SW_TEST_CASE( ExtractionRaidTest, DownedOrExpiredRaidLosesTheBag )
{
    {
        Raid raid;
        SW_REQUIRE_TRUE( raid.open() );
        ExtractionRaidRun& run = *raid._run;
        raid.take( kSoftSlot );
        raid.deployPacified();
        const int32 stashBefore = run.getStash().countVaultItems();
        run.hurtPlayer( 500.0f );
        raid.step();
        SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Settled );
        SW_EXPECT_TRUE( run.getResult() == ExtractionRaidResult::Downed );
        SW_EXPECT_EQUAL( 10, run.getSettlement()._lostCount );
        SW_EXPECT_EQUAL( 0, run.getSettlement()._keptCount );
        SW_EXPECT_EQUAL( 0, run.getStash().countBagItems() );
        SW_EXPECT_EQUAL( stashBefore, run.getStash().countVaultItems() );
    }
    {
        Raid raid;
        SW_REQUIRE_TRUE( raid.open() );
        ExtractionRaidRun& run = *raid._run;
        raid.take( kSoftSlot );
        raid.deployPacified();
        const int32 stashBefore = run.getStash().countVaultItems();
        run.setRaidClock( Duration::fromMilliseconds( 500 ) );
        raid.step();
        SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Raid );
        raid.step();
        SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Settled );
        SW_EXPECT_TRUE( run.getResult() == ExtractionRaidResult::Expired );
        SW_EXPECT_EQUAL( 10, run.getSettlement()._lostCount );
        SW_EXPECT_EQUAL( 0, run.getStash().countBagItems() );
        SW_EXPECT_EQUAL( stashBefore, run.getStash().countVaultItems() );

        raid.step(); // 정산한 판은 더 돌지 않는다
        SW_EXPECT_EQUAL( 10, run.getSettlement()._lostCount );
    }
}

/**
 * @brief [ExtractionRaidTest] 출격 중의 상태 바이트를 새로 만든 판에 읽으면 같은 판이 되고, 같은 명령에 같은 결과를 낸다(보관함 · 가방 · 낀 방어구 · 봇 · 난수까지 실린다)
 */
SW_TEST_CASE( ExtractionRaidTest, StateBytesRestoreTheSameRaid )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open() );
    ExtractionRaidRun& run = *raid._run;
    raid.take( kSoftSlot );
    raid.take( kVestSlot );
    raid.equip();
    raid.deployPacified();
    run.placePlayer( float2{ 0.0f, 6.0f } );
    raid.fire();
    run.setPacified( false );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( StateIO::writeBytes( run, bytes ) );
    Raid restored;
    SW_REQUIRE_TRUE( restored.open() );
    Archive reading( bytes.data(), bytes.size() );
    SW_REQUIRE_TRUE( restored._run->readState( reading ) );
    const ExtractionRaidRun& other = *restored._run;
    SW_EXPECT_TRUE( other.getPhase() == ExtractionRaidPhase::Raid );
    SW_EXPECT_TRUE( ExtractionRaidStashTestAccess::isLocked( other.getStash() ) );
    SW_EXPECT_EQUAL( 9, other.getStash().countBagItems() );
    SW_EXPECT_EQUAL( kSupplied - 11, other.getStash().countVaultItems() );
    // 낀 조끼는 가방이 아니라 장비 칸으로 돌아온다(새로 만든 판은 맨몸이었다).
    SW_EXPECT_EQUAL( 3, other.computeArmorTier() );
    SW_REQUIRE_TRUE( other.getStash().getEquipment().findEquipped( hashed_string( "Body" ) ) != nullptr );
    SW_EXPECT_EQUAL( 0, other.getStash().getBag().getItemCount( hashed_string( "vest_plate" ) ) );
    SW_EXPECT_EQUAL( 1, other.getShotCount() );
    SW_EXPECT_NEAR( 20.0f, other.getBots()[0]._body._health.getHealth(), 0.001f );
    SW_EXPECT_EQUAL( 1, other.getBots()[0]._body._bleedCount );

    for ( int32 index = 0; index < 12; ++index ) // 봇이 다가와 쏘고(조끼가 둔상으로 줄인다) 봇은 피를 흘린다
    {
        raid.step();
        restored.step();
    }
    SW_EXPECT_NEAR( run.getPlayer()._health.getHealth(), other.getPlayer()._health.getHealth(), 0.0001f );
    SW_EXPECT_NEAR( run.getBots()[0]._body._health.getHealth(), other.getBots()[0]._body._health.getHealth(), 0.0001f );
    SW_EXPECT_NEAR( run.getBots()[0]._position._y, other.getBots()[0]._position._y, 0.0001f );
    SW_EXPECT_TRUE( run.getPlayer()._health.getHealth() < 100.0f );

    // 봇 수가 다른 데이터의 판은 이 바이트를 받지 않는다.
    ExtractionRaidCatalog empty;
    SW_REQUIRE_TRUE( empty.loadFromDetachedText( R"(<ExtractionRaidCatalog><Rules/><Base/><Exit id="out"/></ExtractionRaidCatalog>)", "ExtractionRaidTest" ) );
    optional<ExtractionRaidRun> mismatched = ExtractionRaidRun::make( empty, ExtractionRaidStash{ raid._items, empty.getRules() }, 7 );
    SW_REQUIRE_TRUE( mismatched.has_value() );
    Archive readingMismatched( bytes.data(), bytes.size() );
    SW_EXPECT_FALSE( mismatched->readState( readingMismatched ) );
    SW_EXPECT_TRUE( mismatched->getPhase() == ExtractionRaidPhase::Base ); // 거절하면 그대로다
}

/**
 * @brief [ExtractionRaidTest] 벽은 가로지르거나 가장자리에 닿는 선분을 막고 비껴가는 선분은 두며, 봇의 자리가 벽 안인 파일은 읽지 않는다
 */
SW_TEST_CASE( ExtractionRaidTest, WallBlocksCrossingSegmentsAndRefusesWalledPlacements )
{
    ExtractionRaidCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( makeRaidXML( 0, kWallXML ).c_str(), "ExtractionRaidTest" ) );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( catalog.getWallDefs().size() ) );
    SW_EXPECT_TRUE( catalog.isBlocked( float2{ 0.0f, 6.0f }, float2{ 0.0f, 12.0f } ) );    // 가로지른다
    SW_EXPECT_TRUE( catalog.isBlocked( float2{ -5.0f, 5.0f }, float2{ 5.0f, 15.0f } ) );   // 비스듬히 가로지른다
    SW_EXPECT_TRUE( catalog.isBlocked( float2{ 3.0f, 0.0f }, float2{ 3.0f, 20.0f } ) );    // 가장자리에 닿아도 막힌다
    SW_EXPECT_FALSE( catalog.isBlocked( float2{ 4.0f, 6.0f }, float2{ 4.0f, 12.0f } ) );   // 옆을 지난다
    SW_EXPECT_FALSE( catalog.isBlocked( float2{ -5.0f, 5.0f }, float2{ -3.5f, 15.0f } ) ); // 비스듬히 비껴간다
    SW_EXPECT_FALSE( catalog.isBlocked( float2{ 0.0f, 6.0f }, float2{ 0.0f, 9.0f } ) );    // 닿기 전에 끝난다
    SW_EXPECT_TRUE( catalog.isBlocked( float2{ 0.0f, 10.0f }, float2{ 0.0f, 10.0f } ) );   // 벽 안의 점
    SW_EXPECT_FALSE( catalog.isBlocked( float2{ 0.0f, 9.0f }, float2{ 0.0f, 9.0f } ) );

    {
        SW_EXPECT_LOG( "ExtractionRaidCatalog.InsideWall" );
        ExtractionRaidCatalog walled; // 봇(0, 12)을 덮는 벽
        SW_EXPECT_FALSE( walled.loadFromDetachedText( makeRaidXML( 0, R"(<Wall x="0" z="12" sizeX="2" sizeZ="2"/>)" ).c_str(), "ExtractionRaidTest" ) );
    }
}

/**
 * @brief [ExtractionRaidTest] 벽 너머의 봇은 원뿔 · 사거리 안이어도 보이지 않아 쏘지 못하고, 봇도 벽 너머의 플레이어를 보지 못하며 쫓다가도 놓친다
 */
SW_TEST_CASE( ExtractionRaidTest, WallHidesThePlayerAndBotsFromEachOther )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open( 0, kWallXML ) );
    ExtractionRaidRun& run = *raid._run;
    raid.take( kSoftSlot );
    raid.deployPacified();
    SW_REQUIRE_TRUE( run.getPhase() == ExtractionRaidPhase::Raid );

    run.placePlayer( float2{ 0.0f, 6.0f } ); // 봇(0, 12)을 바라보지만 사이에 벽이 있다
    run.facePlayer( float2{ 0.0f, 1.0f } );
    SW_EXPECT_FALSE( run.isBotVisible( 0 ) );
    SW_EXPECT_EQUAL( 0, run.countVisibleBots() );
    raid.fire();
    SW_EXPECT_EQUAL( 0, run.getShotCount() );
    SW_EXPECT_EQUAL( 10, run.getStash().countBagItems() );

    // 벽이 없는 판에서는 (0, 8)의 플레이어가 맞는다(BotHitsAreBluntedByWornArmorAndHealStopsTheBleed).
    run.setPacified( false );
    run.placePlayer( float2{ 0.0f, 8.0f } );
    raid.step();
    SW_EXPECT_FALSE( run.getBots()[0]._bAlerted );
    SW_EXPECT_NEAR( 100.0f, run.getPlayer()._health.getHealth(), 0.001f );

    run.placePlayer( float2{ 0.0f, 11.0f } ); // 벽 북쪽, 봇의 1 m 앞
    raid.step();
    SW_EXPECT_TRUE( run.getBots()[0]._bAlerted );
    SW_EXPECT_NEAR( 80.0f, run.getPlayer()._health.getHealth(), 0.001f );

    run.placePlayer( float2{ 0.0f, 8.0f } ); // 벽 뒤로 숨으면 쫓던 봇이 놓친다
    raid.step();
    SW_EXPECT_FALSE( run.getBots()[0]._bAlerted );
    SW_EXPECT_NEAR( 80.0f, run.getPlayer()._health.getHealth(), 0.001f ); // 더 맞지 않았다(출혈의 첫 틱은 1 초 뒤다)

    run.setPacified( true );
    run.placePlayer( float2{ 4.0f, 12.0f } ); // 벽을 돌아 트인 자리
    run.facePlayer( float2{ -1.0f, 0.0f } );
    SW_EXPECT_TRUE( run.isBotVisible( 0 ) );
    raid.fire();
    SW_EXPECT_EQUAL( 1, run.getShotCount() );
}

/**
 * @brief [ExtractionRaidTest] 플레이어는 벽을 지나지 못하고, 비스듬히 밀면 벽을 따라 미끄러져 끝을 돌아간다
 */
SW_TEST_CASE( ExtractionRaidTest, WallStopsThePlayerWhoSlidesAlongIt )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open( 0, kWallXML ) );
    ExtractionRaidRun& run = *raid._run;
    raid.deployPacified();
    run.placePlayer( float2{ 0.0f, 8.0f } );

    ExtractionRaidCommand north;
    north._move = float2{ 0.0f, 1.0f };
    for ( int32 index = 0; index < 4; ++index ) // 한 걸음에 1 m — 벽(z 9.5 부터) 앞 9 에서 멈춘다
    {
        raid.step( north );
    }
    SW_EXPECT_NEAR( 0.0f, run.getPosition()._x, 0.001f );
    SW_EXPECT_NEAR( 9.0f, run.getPosition()._y, 0.001f );

    ExtractionRaidCommand diagonal;
    diagonal._move = float2{ 1.0f, 1.0f };
    raid.step( diagonal );
    raid.step( diagonal ); // 막힌 z 를 빼고 x 로만 간다
    SW_EXPECT_TRUE( run.getPosition()._x > 1.0f );
    SW_EXPECT_NEAR( 9.0f, run.getPosition()._y, 0.001f );
    for ( int32 index = 0; index < 4; ++index ) // 벽 끝(x 3)을 지나면 다시 비스듬히 간다
    {
        raid.step( diagonal );
    }
    SW_EXPECT_TRUE( run.getPosition()._x > 3.0f );
    SW_EXPECT_TRUE( run.getPosition()._y > 10.0f );
}

/**
 * @brief [ExtractionRaidTest] 자동 플레이 명령은 기지에서 탄 · 치료 · 방어구를 꺼내고 방어구를 끼며, 길의 상자를 뒤지고 봇을 쏘아 쓰러뜨려 주검을 뒤진 뒤 탈출구에서 버텨 탈출한다
 */
SW_TEST_CASE( ExtractionRaidTest, BotCommandPacksFightsLootsAndExtracts )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open() );
    ExtractionRaidRun& run = *raid._run;

    for ( int32 index = 0; index < 7; ++index ) // 꺼내기 넷 + 커서 넘기기 셋
    {
        raid.stepBot();
    }
    SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Base );
    SW_EXPECT_EQUAL( kSupplied, run.getStash().countBagItems() );
    SW_EXPECT_EQUAL( 0, run.getStash().countVaultItems() );
    SW_EXPECT_EQUAL( 0, run.computeArmorTier() ); // 조끼는 방금 꺼냈다. 다음 걸음에 낀다
    raid.stepBot();
    SW_EXPECT_EQUAL( 3, run.computeArmorTier() );
    SW_EXPECT_EQUAL( kSupplied - 1, run.getStash().countBagItems() );

    // 출격 시간 60 초는 240 걸음이다. 그 전에 끝나야 시간 초과가 아니라 탈출이다.
    for ( int32 index = 0; index < 120 && run.getPhase() != ExtractionRaidPhase::Settled; ++index )
    {
        raid.stepBot();
    }
    SW_REQUIRE_TRUE( run.getPhase() == ExtractionRaidPhase::Settled );
    SW_EXPECT_TRUE( run.getResult() == ExtractionRaidResult::Extracted );
    SW_EXPECT_EQUAL( 0, run.countLivingBots() );
    SW_EXPECT_EQUAL( 2, run.getShotCount() ); // 가방의 가장 높은 관통 탄(30)이 체력 40 을 두 발에 끝낸다
    SW_EXPECT_EQUAL( 0, run.getBots()[0]._lootLeft );
    // 낀 조끼(등급 3)가 봇의 관통 1 탄을 둔상 4 로 줄여 붕대를 쓰지 않는다. 조끼를 껴 빈 가방 칸에 상자의 구리 3 이 들어간다. 정산: 보급 18(낀 조끼 포함) - 쏜 2 + 구리 3 + 주검의 4.
    SW_EXPECT_EQUAL( kSupplied - 2 + 3 + 4, run.getSettlement()._keptCount );
    SW_EXPECT_EQUAL( 0, run.getSettlement()._lostCount );
    SW_EXPECT_EQUAL( 0, run.getCrateLeft( 0 ) );
}

/**
 * @brief [ExtractionRaidTest] 자동 플레이 명령은 탈출구까지의 곧은 길을 벽이 막으면 벽 끝을 돌아 탈출한다
 */
SW_TEST_CASE( ExtractionRaidTest, BotCommandWalksAroundAWall )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open( 0, kWallXML ) );
    ExtractionRaidRun& run = *raid._run;
    run.setPacified( true );

    float32 widest = 0.0f;
    for ( int32 index = 0; index < 120 && run.getPhase() != ExtractionRaidPhase::Settled; ++index )
    {
        raid.stepBot();
        widest = MathUtil::max( widest, MathUtil::abs( run.getPosition()._x ) );
    }
    SW_REQUIRE_TRUE( run.getPhase() == ExtractionRaidPhase::Settled ); // 벽 앞에 서 있었다면 240 걸음째의 시간 초과다
    SW_EXPECT_TRUE( run.getResult() == ExtractionRaidResult::Extracted );
    SW_EXPECT_TRUE( widest > 3.0f ); // 벽(x -3 ~ 3)의 끝을 돌았다
    SW_EXPECT_EQUAL( 0, run.getSettlement()._lostCount );
}

/**
 * @brief [ExtractionRaidTest] 거점 창구에서 의뢰를 받아 내고, 만들고, 팔고, 산다. 산 총은 총 칸에 껴야 그 사거리 · 간격으로 쏘고, 처치 의뢰의 보상까지 상태 바이트에 실린다
 */
SW_TEST_CASE( ExtractionRaidTest, CounterTradesAndTheBoughtGunAndQuestsCarryOver )
{
    Counter counter;
    SW_REQUIRE_TRUE( counter.open() );
    ExtractionRaidRun&         run   = *counter._run;
    const ExtractionRaidStash& stash = run.getStash();
    const hashed_string        salvage( "copper_coil" );
    SW_EXPECT_EQUAL( 0, run.computeMoney() );

    counter.interact( kBringQuestCursor ); // 받기
    SW_EXPECT_EQUAL( 5, stash.getVaultItemCount( salvage ) );
    counter.interact( kBringQuestCursor ); // 내기: 구리 하나 → scrip 60
    SW_EXPECT_EQUAL( 4, stash.getVaultItemCount( salvage ) );
    SW_EXPECT_EQUAL( 60, run.computeMoney() );
    SW_EXPECT_EQUAL( 1, run.countCompletedQuests() );
    counter.interact( kBringQuestCursor ); // 끝난 의뢰는 다시 받지 않는다
    SW_EXPECT_EQUAL( 4, stash.getVaultItemCount( salvage ) );

    counter.interact( kCraftWrapCursor ); // 구리 둘 → 붕대 하나
    SW_EXPECT_EQUAL( 2, stash.getVaultItemCount( salvage ) );
    SW_EXPECT_EQUAL( 1, stash.getVaultItemCount( hashed_string( "field_wrap" ) ) );

    const optional<int32> salvageSlot = counter.findStashSlot( "copper_coil" );
    SW_REQUIRE_TRUE( salvageSlot.has_value() );
    counter.sell( *salvageSlot ); // 값 12 x 0.5 x 2 개
    SW_EXPECT_EQUAL( 0, stash.getVaultItemCount( salvage ) );
    SW_EXPECT_EQUAL( 72, run.computeMoney() );

    counter.interact( kBuyGunCursor );
    SW_EXPECT_EQUAL( 57, run.computeMoney() );
    const optional<int32> gunSlot = counter.findStashSlot( "carbine" );
    SW_REQUIRE_TRUE( gunSlot.has_value() );

    counter.interact( kHuntQuestCursor );
    counter.interact( 0 ); // 탄
    counter.interact( *gunSlot );
    SW_EXPECT_EQUAL( 0, run.computeWeaponTier() ); // 가방에 든 총은 쏘지 않는다
    ExtractionRaidCommand equip;
    equip._bEquip = true;
    counter.step( equip );
    SW_EXPECT_EQUAL( 1, run.computeWeaponTier() );

    run.setPacified( true );
    run.placePlayer( float2{ 0.0f, 5.0f } ); // 봇까지 7 m — <Rules> 의 총(4 m)으로는 닿지 않는다
    counter.step( ExtractionRaidCommand{} ); // 기지를 나선 걸음은 출격만 한다
    ExtractionRaidCommand fire;
    fire._bFire = true;
    counter.step( fire );
    counter.step( fire ); // 간격 0.25 초라 잇따른 걸음에 다 나간다
    SW_EXPECT_EQUAL( 2, run.getShotCount() );
    SW_EXPECT_EQUAL( 0, run.countLivingBots() );
    SW_EXPECT_EQUAL( 87, run.computeMoney() );
    SW_EXPECT_EQUAL( 2, run.countCompletedQuests() );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( StateIO::writeBytes( run, bytes ) );
    Counter restored;
    SW_REQUIRE_TRUE( restored.open() );
    Archive reading( bytes.data(), bytes.size() );
    SW_REQUIRE_TRUE( restored._run->readState( reading ) );
    SW_EXPECT_EQUAL( 87, restored._run->computeMoney() );
    SW_EXPECT_EQUAL( 2, restored._run->countCompletedQuests() );
    SW_EXPECT_EQUAL( 1, restored._run->computeWeaponTier() );
}

/**
 * @brief [ExtractionRaidTest] 총 칸이 빈 판은 <Rules> 의 사거리로 쏘고, 출격 중에는 창구가 닫혀 의뢰도 제작도 받지 않는다
 */
SW_TEST_CASE( ExtractionRaidTest, BareHandsUseTheRulesGunAndTheCounterClosesOnDeploy )
{
    Counter counter;
    SW_REQUIRE_TRUE( counter.open() );
    ExtractionRaidRun& run = *counter._run;
    counter.interact( 0 );
    run.setPacified( true );
    run.placePlayer( float2{ 0.0f, 5.0f } );
    counter.step( ExtractionRaidCommand{} );
    ExtractionRaidCommand fire;
    fire._bFire = true;
    counter.step( fire );
    SW_EXPECT_TRUE( run.getPhase() == ExtractionRaidPhase::Raid );
    SW_EXPECT_EQUAL( 0, run.getShotCount() );

    ExtractionRaidStash stash{ counter._items, counter._catalog.getRules(), counter._quests };
    SW_EXPECT_EQUAL( 5, stash.supply( hashed_string( "copper_coil" ), 5 ) );
    stash.deploy();
    SW_EXPECT_FALSE( stash.useQuest( hashed_string( "bring_coil" ) ) );
    SW_EXPECT_FALSE( stash.craft( counter._recipes, hashed_string( "weave_wrap" ) ) );
    SW_EXPECT_EQUAL( 5, stash.getVaultItemCount( hashed_string( "copper_coil" ) ) );
}

/**
 * @brief [ExtractionRaidTest] 창구가 못 하는 데이터(없는 가게 · 제작대가 필요한 제작법 · 없는 처치 대상)는 판을 열지 않는다
 */
SW_TEST_CASE( ExtractionRaidTest, CounterRefusesDataItCannotRun )
{
    Counter counter;
    SW_REQUIRE_TRUE( counter.open() );
    {
        SW_EXPECT_LOG( "ExtractionRaidCatalog.UnknownShop" );
        ShopCatalog other;
        SW_REQUIRE_TRUE( other.loadFromDetachedText( R"(<ShopCatalog><Shop id="elsewhere" currency="scrip" buybackLimit="0"><Stock item="carbine" price="15"/></Shop></ShopCatalog>)", "ExtractionRaidTest" ) );
        SW_EXPECT_FALSE( counter._catalog.validateCounter( ExtractionRaidCounter{ &other, nullptr, nullptr }, counter._items ) );
    }
    {
        SW_EXPECT_LOG( "ExtractionRaidCatalog.StockNotSupported" );
        ShopCatalog limited;
        SW_REQUIRE_TRUE( limited.loadFromDetachedText( R"(<ShopCatalog><Shop id="counter" currency="scrip" buybackLimit="0"><Stock item="carbine" price="15" count="1"/></Shop></ShopCatalog>)",
                                                       "ExtractionRaidTest" ) );
        SW_EXPECT_FALSE( counter._catalog.validateCounter( ExtractionRaidCounter{ &limited, nullptr, nullptr }, counter._items ) );
    }
    {
        SW_EXPECT_LOG( "ExtractionRaidCatalog.RecipeNotCraftable" );
        RecipeCatalog stationRecipes;
        SW_REQUIRE_TRUE( stationRecipes.loadFromDetachedText( R"(<RecipeCatalog><Recipe id="forge" station="Anvil"><In item="copper_coil" count="1"/><Out item="field_wrap" count="1"/></Recipe></RecipeCatalog>)",
                                                              "ExtractionRaidTest" ) );
        SW_EXPECT_FALSE( counter._catalog.validateCounter( ExtractionRaidCounter{ &counter._shops, &stationRecipes, nullptr }, counter._items ) );
    }
    {
        SW_EXPECT_LOG( "ExtractionRaidCatalog.UnsupportedQuest" );
        QuestCatalog unknownTarget;
        SW_REQUIRE_TRUE( unknownTarget.loadFromDetachedText( R"(<QuestCatalog><Quest id="hunt_ghost" name="Ghost"><Stage id="hunt" next="paid"><Objective type="Kill" target="ghost" count="1"/></Stage>
            <Stage id="paid" complete="true"><Reward scrip="1"/></Stage></Quest></QuestCatalog>)",
                                                             "ExtractionRaidTest" ) );
        SW_EXPECT_FALSE( counter._catalog.validateCounter( ExtractionRaidCounter{ &counter._shops, nullptr, &unknownTarget }, counter._items ) );
    }
}

SW_TEST_FILE_END()
