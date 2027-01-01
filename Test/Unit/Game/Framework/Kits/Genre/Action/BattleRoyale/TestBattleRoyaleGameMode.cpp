// BattleRoyaleGameModeTest — 배틀로얄 디렉터: 명령은 판이 열린 동안만 받고, 카탈로그가 없으면 열지 않으며, 낙하 → 전투 → 구역이 점이 되어 판이 끝나는 한 바퀴를 돌고 도중 상태 바이트를 왕복한다. 표에 없는 총은 거절하고, 바닥의 더 나은 총과 탄을 주워 바꿔 든다(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/Component/BattleRoyaleGameModeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestBattleRoyaleGameMode )

using namespace sw;

namespace
{
    /** @struct GameModeComponentTestAccess @brief `GameModeComponent` 의 비공개 값을 테스트에 엽니다. */
    struct GameModeComponentTestAccess
    {
        static constexpr const utf8* kBotsHeldField = "_bBotsHeld";

        static void setBotsHeld( GameModeComponent& self, int32 held ) { test::ReflectedFieldRead::write<bool>( self, kBotsHeldField, held != 0 ); }
    };

    /** @struct BattleRoyaleGameModeComponentTestAccess @brief `BattleRoyaleGameModeComponent` 의 비공개 값을 테스트에 엽니다. */
    struct BattleRoyaleGameModeComponentTestAccess
    {
        static constexpr const utf8* kMatchField = "_match";
        static constexpr const utf8* kPersonField = "_listPerson";
        static constexpr const utf8* kIsDriver = "isDriver";
        static constexpr const utf8* kFindVehicleOf = "findVehicleOf";
        static constexpr const utf8* kTryTakeItem = "tryTakeItem";
        static constexpr const utf8* kEquipWeapon = "equipWeapon";
        static constexpr const utf8* kFindWeaponIndex = "findWeaponIndex";
        static constexpr const utf8* kAttachItem = "attachItem";
        static constexpr const utf8* kWeaponCatalogValueField = "_pWeaponCatalog";
        static constexpr const utf8* kItemCatalogValueField = "_pItemCatalog";
        static constexpr const utf8* kVehicleField = "_listVehicle";
        static constexpr const utf8* kGetPersonCount = "getPersonCount";

        static int32 countCrateItems( const BattleRoyaleGameModeComponent& self )
        {
            int32 count = 0;
            for ( const BattleRoyaleGroundItem& item : self.getGroundItems() )
            {
                count += item._crate >= 0 ? 1 : 0;
            }
            return count;
        }
        static optional<int32> findRemaining( const BattleRoyaleGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<optional<BattleRoyaleMatch>>( self, kMatchField ).transform( &BattleRoyaleMatch::countRemainingPlayers ); }
        static int32 getAttachmentCount( const BattleRoyaleGameModeComponent& self )
        { return test::ReflectedFieldRead::readReference<vector<BattleRoyaleGameModeComponent::Person>>( self, kPersonField ).empty() ? 0 : static_cast<int32>( test::ReflectedFieldRead::readReference<vector<BattleRoyaleGameModeComponent::Person>>( self, kPersonField )[BattleRoyaleGameModeComponent::kPlayer]._listAttachmentID.size() ); }
        static int32 getDrivingWatch( const BattleRoyaleGameModeComponent& self ) { return test::ReflectedMethod<bool( int32 )>::call( self, kIsDriver, BattleRoyaleGameModeComponent::kPlayer ) ? 1 : 0; }
        static float32 getFirstVehicleDamage( const BattleRoyaleGameModeComponent& self )
        {
            if ( self.getVehicles().empty() )
                return 0.0f;
            float32 damage = self.getVehicles().front()._engineDamage;
            for ( const float32 tireDamage : self.getVehicles().front()._listTireDamage )
            {
                damage += tireDamage;
            }
            return damage;
        }
        static float32 getFirstVehicleFuel( const BattleRoyaleGameModeComponent& self ) { return self.getVehicles().empty() ? 0.0f : self.getVehicles().front()._fuel; }
        static int32 getPlayerVehicle( const BattleRoyaleGameModeComponent& self )
        { return test::ReflectedMethod<optional<int32>( int32 )>::call( self, kFindVehicleOf, BattleRoyaleGameModeComponent::kPlayer ).value_or( constant::InvalidIndex::kInt32 ); }
        [[nodiscard]] static bool giveItem( BattleRoyaleGameModeComponent& self, const hashed_string& itemID, int32 count )
        {
            const bool bAccepted = self.isAcceptingInput() && count > 0;
            if ( bAccepted == false || test::ReflectedFieldRead::readReference<BoundAssetRef<ItemCatalog>>( self, kItemCatalogValueField )->find( itemID ) == nullptr )
                return false;
            if ( test::ReflectedFieldRead::readReference<BoundAssetRef<WeaponCatalog>>( self, kWeaponCatalogValueField )->findAttachment( itemID ) != nullptr )
                return test::ReflectedMethod<bool( BattleRoyaleGameModeComponent::Person &, const hashed_string & )>::call( self, kAttachItem, test::ReflectedFieldRead::edit<vector<BattleRoyaleGameModeComponent::Person>>( self, kPersonField )[BattleRoyaleGameModeComponent::kPlayer], itemID );
            const optional<int32> weaponIndex = test::ReflectedMethod<optional<int32>( const hashed_string & )>::call( self, kFindWeaponIndex, itemID );
            if ( weaponIndex.has_value() )
                return test::ReflectedMethod<bool( BattleRoyaleGameModeComponent::Person &, int32 )>::call( self, kEquipWeapon, test::ReflectedFieldRead::edit<vector<BattleRoyaleGameModeComponent::Person>>( self, kPersonField )[BattleRoyaleGameModeComponent::kPlayer], *weaponIndex );
            // 나머지는 바닥 무더기를 줍는 길 그대로다(방어구 · 가방은 입고, 자리가 없으면 거절).
            BattleRoyaleGroundItem item;
            item._itemID = itemID;
            item._count  = count;
            return test::ReflectedMethod<bool( int32, const BattleRoyaleGroundItem & )>::call( self, kTryTakeItem, BattleRoyaleGameModeComponent::kPlayer, item );
        }
        [[nodiscard]] static bool hurtPerson( BattleRoyaleGameModeComponent& self, int32 victim, int32 attacker, float32 damage )
        {
            const BattleRoyalePlayer* const pVictim = test::ReflectedFieldRead::readReference<optional<BattleRoyaleMatch>>( self, kMatchField ).has_value() ? test::ReflectedFieldRead::edit<optional<BattleRoyaleMatch>>( self, kMatchField ).value( SW_FUNCTION_SIGNATURE ).findPlayer( victim ) : nullptr;
            if ( pVictim == nullptr )
                return false;
            // 이미 죽었으면 바라는 상태다. 시나리오는 기절 · 사망을 가리지 않고 두 번 때린다.
            if ( pVictim->isDead() )
                return true;
            return self.isAcceptingInput() && test::ReflectedFieldRead::edit<optional<BattleRoyaleMatch>>( self, kMatchField ).value( SW_FUNCTION_SIGNATURE ).applyDamage( victim, attacker, damage, BattleRoyaleHitZone::Body ) > 0.0f;
        }
        [[nodiscard]] static bool parkVehicle( BattleRoyaleGameModeComponent& self, int32 vehicle, float32 x, float32 y )
        {
            if ( VectorUtil::isValidIndex( test::ReflectedFieldRead::edit<vector<BattleRoyaleVehicle>>( self, kVehicleField ), vehicle ) == false )
                return false;
            test::ReflectedFieldRead::edit<vector<BattleRoyaleVehicle>>( self, kVehicleField )[static_cast<size_t>( vehicle )]._position = float2{ x, y };
            return true;
        }
        [[nodiscard]] static bool placePerson( BattleRoyaleGameModeComponent& self, int32 person, float32 x, float32 y )
        {
            const bool bValidPerson = 0 <= person && person < test::ReflectedMethod<int32()>::call( self, kGetPersonCount );
            if ( self.getPhase() != BattleRoyalePhase::Battle || bValidPerson == false )
                return false;
            test::ReflectedFieldRead::edit<optional<BattleRoyaleMatch>>( self, kMatchField ).value( SW_FUNCTION_SIGNATURE ).setPlayerPosition( person, float2{ x, y } );
            return true;
        }
    };

    /** @struct BattleRoyaleVehicleTestAccess @brief `BattleRoyaleVehicle` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BattleRoyaleVehicleTestAccess
    {
        static constexpr const utf8* kCountOccupants = "countOccupants";

        static int32 countOccupants( const BattleRoyaleVehicle& self ) { return test::ReflectedMethod<int32()>::call( self, kCountOccupants ); }
    };

    // 구역은 곧바로 점이 되어 원 밖 피해(초당 100)로 판이 끝난다 — 사격(명중 0)과 상관없다.
    constexpr const utf8* kBattleRoyaleDirectorXML = R"(<BattleRoyaleCatalog mapSize="50">
  <Player health="50" downedHealth="20" bleedout="10" reviveTime="2" slots="2"/>
  <Flight speed="50" altitude="20" jumpStart="0" jumpEnd="0.5" offset="0.2"/>
  <Fall freeFallSpeed="40" freeFallHorizontal="5" parachuteSpeed="20" parachuteHorizontal="5" autoOpenHeight="5"/>
  <Zone startRadius="0"><Phase wait="0.5" shrink="0.5" ratio="0" damage="100"/></Zone>
  <LootSpot id="supply" table="airdrop" chance="1"/>
</BattleRoyaleCatalog>)";

    // 투척물 · 차량 · 상자 케이스의 규칙 — 구역이 늦게 줄어 판이 그 사이에 끝나지 않는다.
    constexpr const utf8* kBattleRoyaleActionCatalogXML = R"(<BattleRoyaleCatalog mapSize="50">
  <Player health="50" downedHealth="20" bleedout="10" reviveTime="2" slots="8"/>
  <Flight speed="50" altitude="20" jumpStart="0" jumpEnd="0.5" offset="0.2"/>
  <Fall freeFallSpeed="40" freeFallHorizontal="5" parachuteSpeed="20" parachuteHorizontal="5" autoOpenHeight="5"/>
  <Zone startRadius="0"><Phase wait="100" shrink="10" ratio="0.5" damage="1"/></Zone>
  <Throwable id="br_frag" type="Frag" fuse="0.5" radius="5" damage="30" range="14"/>
  <Vehicle speed="10" fuel="100" fuelPerMeter="1" enterRange="3"/>
</BattleRoyaleCatalog>)";

    constexpr const utf8* kBattleRoyaleDirectorProjectileXML = R"(<ProjectileCatalog>
  <Projectile id="light" tags="Ammo.RoyaleLight" damage="10" range="10"/>
  <Projectile id="heavy" tags="Ammo.RoyaleRifle" damage="20" range="20"/>
</ProjectileCatalog>)";

    constexpr const utf8* kBattleRoyaleDirectorWeaponXML = R"xml(<WeaponCatalog>
  <Attachment id="br_suppressor" slot="Muzzle" noiseScale="0.25"/>
  <Attachment id="br_scope" slot="Optic" adsTimeScale="2"/>
  <Weapon id="first" item="pistol" ammo="ammo_light" projectile="light" accepts="tag(Ammo.RoyaleLight)" magazineSize="12" maxReserveAmmo="60"/>
  <Weapon id="better" item="scifi_rifle" ammo="ammo_rifle" projectile="heavy" accepts="tag(Ammo.RoyaleRifle)" magazineSize="24" maxReserveAmmo="120" automatic="true" minSpread="1.5" maxSpread="1.5" adsTime="0.5" adsSpreadScale="0.2" swayAngle="1"/>
</WeaponCatalog>)xml";

    constexpr const utf8* kBattleRoyaleDirectorItemXML = R"(<ItemCatalog>
  <Item id="pistol" name="Pistol"/>
  <Item id="scifi_rifle" name="Rifle"/>
  <Item id="ammo_light" name="Light" maxStack="60" weight="0"/>
  <Item id="ammo_rifle" name="Heavy" maxStack="90" weight="0"/>
  <Item id="br_suppressor" name="Suppressor" weight="0"/>
  <Item id="br_scope" name="Scope" weight="0"/>
  <Item id="br_frag" name="Frag" weight="0"/>
</ItemCatalog>)";

    // 60 m 에서 낙차가 보이는 느린 탄과 영점 눈금이 있는 총. 조준경의 자리 이름은 규칙과 상관없다.
    constexpr const utf8* kBattleRoyaleDropProjectileXML = R"(<ProjectileCatalog>
  <Projectile id="light" tags="Ammo.RoyaleLight" damage="10" range="100" speed="50"/>
</ProjectileCatalog>)";

    constexpr const utf8* kBattleRoyaleZeroedWeaponXML = R"xml(<WeaponCatalog>
  <Attachment id="br_suppressor" slot="Optic"/>
  <Attachment id="br_scope" slot="Rail" autoZero="true"/>
  <Weapon id="first" item="pistol" ammo="ammo_light" projectile="light" accepts="tag(Ammo.RoyaleLight)" zeroStep="5" zeroMax="60" minSpread="0" maxSpread="0"/>
  <Weapon id="better" item="scifi_rifle" ammo="ammo_light" projectile="light" accepts="tag(Ammo.RoyaleLight)"/>
</WeaponCatalog>)xml";

    constexpr const utf8* kBattleRoyaleGameModeXML = R"(<BattleRoyaleGameModeComponent _squadCount="2" _squadSize="1" _seed="7" _playerHitChance="0" _botHitChance="0" _startReserveAmmo="24" _jumpSound="BattleRoyaleJump" _parachuteSound="BattleRoyaleParachute" _weaponTakenSound="BattleRoyaleWeaponTaken" _itemTakenSound="BattleRoyaleItemTaken" _supplyDropSound="BattleRoyaleSupplyDrop" _zoneRevealedSound="BattleRoyaleZoneRevealed" _zoneShrinkSound="BattleRoyaleZoneShrink" _finalZoneSound="BattleRoyaleFinalZone" _wonSound="BattleRoyaleWon" _lostSound="BattleRoyaleLost">
  <_arrEventSound>
    <entry key="PlayerDowned">BattleRoyaleDowned</entry>
    <entry key="PlayerKilled">BattleRoyaleKilled</entry>
    <entry key="ReviveStarted">BattleRoyaleReviveStarted</entry>
    <entry key="ReviveInterrupted">BattleRoyaleReviveBroken</entry>
    <entry key="PlayerRevived">BattleRoyaleRevived</entry>
    <entry key="ArmorBroken">BattleRoyaleArmorBroken</entry>
    <entry key="TeamEliminated"></entry>
    <entry key="SupplyDropLanded"></entry>
    <entry key="MatchEnded"></entry>
  </_arrEventSound>
  <_listWeaponID><item>first</item><item>better</item></_listWeaponID>
</BattleRoyaleGameModeComponent>)";
    /** @brief 씨앗만 다른 디렉터입니다(씨앗을 싣는지 본다). */
    constexpr const utf8* kBattleRoyaleOtherSeedXML = R"(<BattleRoyaleGameModeComponent _squadCount="2" _squadSize="1" _seed="99" _playerHitChance="0" _botHitChance="0" _startReserveAmmo="24" _jumpSound="BattleRoyaleJump" _parachuteSound="BattleRoyaleParachute" _weaponTakenSound="BattleRoyaleWeaponTaken" _itemTakenSound="BattleRoyaleItemTaken" _supplyDropSound="BattleRoyaleSupplyDrop" _zoneRevealedSound="BattleRoyaleZoneRevealed" _zoneShrinkSound="BattleRoyaleZoneShrink" _finalZoneSound="BattleRoyaleFinalZone" _wonSound="BattleRoyaleWon" _lostSound="BattleRoyaleLost">
  <_arrEventSound>
    <entry key="PlayerDowned">BattleRoyaleDowned</entry>
    <entry key="PlayerKilled">BattleRoyaleKilled</entry>
    <entry key="ReviveStarted">BattleRoyaleReviveStarted</entry>
    <entry key="ReviveInterrupted">BattleRoyaleReviveBroken</entry>
    <entry key="PlayerRevived">BattleRoyaleRevived</entry>
    <entry key="ArmorBroken">BattleRoyaleArmorBroken</entry>
    <entry key="TeamEliminated"></entry>
    <entry key="SupplyDropLanded"></entry>
    <entry key="MatchEnded"></entry>
  </_arrEventSound>
  <_listWeaponID><item>first</item><item>better</item></_listWeaponID>
</BattleRoyaleGameModeComponent>)";

    // 보급 상자 표(총 · 탄을 늘 준다)의 무더기 하나가 맵 가운데에 있고 줍는 거리가 맵만 하다 — 어디에 내려도 첫 걸음에 줍는다.
    constexpr const utf8* kBattleRoyaleLootXML = R"(<BattleRoyaleGameModeComponent _squadCount="2" _squadSize="1" _seed="7" _playerHitChance="0" _botHitChance="0" _startReserveAmmo="24" _pickupRadius="100" _lootDataPath="game/definitions/battle_royale/island.loot.xml" _lootSpotType="supply" _jumpSound="BattleRoyaleJump" _parachuteSound="BattleRoyaleParachute" _weaponTakenSound="BattleRoyaleWeaponTaken" _itemTakenSound="BattleRoyaleItemTaken" _supplyDropSound="BattleRoyaleSupplyDrop" _zoneRevealedSound="BattleRoyaleZoneRevealed" _zoneShrinkSound="BattleRoyaleZoneShrink" _finalZoneSound="BattleRoyaleFinalZone" _wonSound="BattleRoyaleWon" _lostSound="BattleRoyaleLost">
  <_arrEventSound>
    <entry key="PlayerDowned">BattleRoyaleDowned</entry>
    <entry key="PlayerKilled">BattleRoyaleKilled</entry>
    <entry key="ReviveStarted">BattleRoyaleReviveStarted</entry>
    <entry key="ReviveInterrupted">BattleRoyaleReviveBroken</entry>
    <entry key="PlayerRevived">BattleRoyaleRevived</entry>
    <entry key="ArmorBroken">BattleRoyaleArmorBroken</entry>
    <entry key="TeamEliminated"></entry>
    <entry key="SupplyDropLanded"></entry>
    <entry key="MatchEnded"></entry>
  </_arrEventSound>
  <_listWeaponID><item>first</item><item>better</item></_listWeaponID>
  <_listLootPosition><item>25,25</item></_listLootPosition>
</BattleRoyaleGameModeComponent>)";

    constexpr const utf8* kBattleRoyaleUnknownWeaponXML = R"(<BattleRoyaleGameModeComponent _squadCount="2" _squadSize="1" _seed="7" _jumpSound="BattleRoyaleJump" _parachuteSound="BattleRoyaleParachute" _weaponTakenSound="BattleRoyaleWeaponTaken" _itemTakenSound="BattleRoyaleItemTaken" _supplyDropSound="BattleRoyaleSupplyDrop" _zoneRevealedSound="BattleRoyaleZoneRevealed" _zoneShrinkSound="BattleRoyaleZoneShrink" _finalZoneSound="BattleRoyaleFinalZone" _wonSound="BattleRoyaleWon" _lostSound="BattleRoyaleLost">
  <_arrEventSound>
    <entry key="PlayerDowned">BattleRoyaleDowned</entry>
    <entry key="PlayerKilled">BattleRoyaleKilled</entry>
    <entry key="ReviveStarted">BattleRoyaleReviveStarted</entry>
    <entry key="ReviveInterrupted">BattleRoyaleReviveBroken</entry>
    <entry key="PlayerRevived">BattleRoyaleRevived</entry>
    <entry key="ArmorBroken">BattleRoyaleArmorBroken</entry>
    <entry key="TeamEliminated"></entry>
    <entry key="SupplyDropLanded"></entry>
    <entry key="MatchEnded"></entry>
  </_arrEventSound>
  <_listWeaponID><item>first</item><item>missing</item></_listWeaponID>
</BattleRoyaleGameModeComponent>)";

    /** @brief 테스트가 직접 부르는 비공개 함수의 이름입니다(`FUNCTION( TestCallable )`). */
    constexpr const utf8* kFindWantedItem = "findWantedItem";

    constexpr float32 kBattleRoyaleGameModeFrame      = 1.0f / 60.0f;
    constexpr int32   kBattleRoyaleGameModeFrameLimit = 600;

    /** @brief 카탈로그를 건 게임 범위와 디렉터 하나입니다. */
    struct BattleRoyaleDirectorTest
    {
        BattleRoyaleCatalog            _catalog{};
        WeaponCatalog                  _weapons{};
        ProjectileCatalog              _projectiles{};
        ItemCatalog                    _items{};
        RecordingSoundPlayer           _soundPlayer{};
        SubsystemCollection            _scope{};
        GameObjectManager              _manager{};
        BattleRoyaleGameModeComponent* _pGameMode{ nullptr };

        [[nodiscard]] bool open( const utf8* pDirectorXML = kBattleRoyaleGameModeXML, const utf8* pCatalogXML = kBattleRoyaleDirectorXML )
        {
            const bool bLoaded = _catalog.loadFromDetachedText( pCatalogXML, "BattleRoyaleGameModeTest" ) && _weapons.loadFromDetachedText( kBattleRoyaleDirectorWeaponXML, "BattleRoyaleGameModeTest" ) &&
                                 _projectiles.loadFromDetachedText( kBattleRoyaleDirectorProjectileXML, "BattleRoyaleGameModeTest" ) && _items.loadFromDetachedText( kBattleRoyaleDirectorItemXML, "BattleRoyaleGameModeTest" );
            const bool bBound  = bLoaded && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const BattleRoyaleCatalog>( &_catalog ) && _scope.registerBorrowed<const WeaponCatalog>( &_weapons ) &&
                                 _scope.registerBorrowed<const ProjectileCatalog>( &_projectiles ) && _scope.registerBorrowed<const ItemCatalog>( &_items );
            if ( bBound == false )
                return false;
            _pGameMode = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<BattleRoyaleGameModeComponent>();
            return _pGameMode != nullptr && XMLSerializer::deserialize( _pGameMode, *BattleRoyaleGameModeComponent::StaticType(), pDirectorXML ).isRead();
        }

        /** @brief 단계가 @p phase 에 닿을 때까지 프레임을 돌립니다. 상한 안에 닿았으면 true 입니다. */
        [[nodiscard]] bool runUntil( BattleRoyalePhase phase )
        {
            for ( int32 frame = 0; frame < kBattleRoyaleGameModeFrameLimit && _pGameMode->getPhase() != phase; ++frame )
            {
                _manager.update( GameSeconds{ kBattleRoyaleGameModeFrame } );
            }
            return _pGameMode->getPhase() == phase;
        }
    };
    /** @brief 쓰기를 새로 누른 입력입니다. */
    BattleRoyaleGameModeComponent::Command makeUsePress()
    {
        BattleRoyaleGameModeComponent::Command command;
        command._bUsePressed = true;
        return command;
    }

    /** @brief 전투까지 돌리고 플레이어를 (25, 25), 1 번을 (28, 25) 에 둡니다. */
    [[nodiscard]] bool runToSkirmish( BattleRoyaleDirectorTest& test )
    {
        return test.runUntil( BattleRoyalePhase::Battle ) && BattleRoyaleGameModeComponentTestAccess::placePerson( *test._pGameMode, BattleRoyaleGameModeComponent::kPlayer, 25.0f, 25.0f ) &&
               BattleRoyaleGameModeComponentTestAccess::placePerson( *test._pGameMode, 1, 28.0f, 25.0f );
    }

    /** @brief 입력 하나를 넣고 고정 걸음이 지나도록 돌립니다. */
    [[nodiscard]] bool press( BattleRoyaleDirectorTest& test, const BattleRoyaleGameModeComponent::Command& command )
    {
        const bool bAccepted = test._pGameMode->submitPlayerInput( command );
        test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame * 8.0f } );
        return bAccepted && test._pGameMode->submitPlayerInput( BattleRoyaleGameModeComponent::Command{} );
    }

    /** @brief 입력 하나를 누른 채 @p frames 프레임을 돌리고, 그동안 조준선이 가장 많이 흔들린 각(라디안)을 돌려줍니다. */
    float32 holdAim( BattleRoyaleDirectorTest& test, const BattleRoyaleGameModeComponent::Command& command, int32 frames )
    {
        float32 maxSway = 0.0f;
        SW_EXPECT_TRUE( test._pGameMode->submitPlayerInput( command ) );
        for ( int32 frame = 0; frame < frames; ++frame )
        {
            test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame } );
            maxSway = MathUtil::max( maxSway, test._pGameMode->computeAimSway( BattleRoyaleGameModeComponent::kPlayer ).getLength() );
        }
        return maxSway;
    }

    constexpr int32 kBattleRoyaleAimFrames = 90; ///< 정조준이 다 되고(0.5 초) 흔들림이 한 번 넘게 벌어지는 시간

    /** @brief 새 판에서 1인칭으로 소총을 정조준한 채 @p move 를 밀었을 때 조준선이 가장 많이 흔들린 각(라디안)입니다. 판을 열지 못하면 0 입니다. */
    float32 measureFirstPersonSway( const float2& move )
    {
        BattleRoyaleDirectorTest test;
        if ( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) == false )
            return 0.0f;
        game::ScopedGameScope scopedScope( test._scope );
        test._manager.beginPlay();
        BattleRoyaleGameModeComponent::Command command;
        command._bViewPressed = true;
        const bool bReady     = runToSkirmish( test ) && BattleRoyaleGameModeComponentTestAccess::giveItem( *test._pGameMode, hashed_string( "scifi_rifle" ), 1 ) && press( test, command );
        SW_EXPECT_TRUE( bReady && test._pGameMode->isFirstPerson() );
        command._bViewPressed = false;
        command._bAimHeld     = true;
        command._move         = move;
        const float32 maxSway = bReady ? holdAim( test, command, kBattleRoyaleAimFrames ) : 0.0f;
        test._manager.endPlay();
        return maxSway;
    }
} // namespace

/** @brief [BattleRoyaleGameModeTest] 다시 연 판은 지난 판의 관전 대상을 버린다 — 남으면 죽은 뒤 지난 판 대상부터 고른다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, RestartForgetsTheSpectatorTarget )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open() );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test::ReflectedFieldRead::edit<int32>( *test._pGameMode, "_spectatorTarget" ) = 1;
    test._manager.endPlay();
    test._manager.beginPlay();
    SW_EXPECT_EQUAL( constant::InvalidIndex::kInt32, test::ReflectedFieldRead::readReference<int32>( *test._pGameMode, "_spectatorTarget" ) );
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 엎드리기 · 시점 전환 · 부착물이 상태로 왕복한다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, ProneViewAndAttachmentSurviveTheState )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    BattleRoyaleGameModeComponent::Command command;
    command._bPronePressed = true;
    command._bViewPressed  = true;
    SW_REQUIRE_TRUE( press( test, command ) );
    SW_EXPECT_EQUAL( 1, ( test._pGameMode->isPersonProne( BattleRoyaleGameModeComponent::kPlayer ) ? 1 : 0 ) );
    SW_EXPECT_TRUE( test._pGameMode->isFirstPerson() );
    SW_EXPECT_TRUE( BattleRoyaleGameModeComponentTestAccess::giveItem( *test._pGameMode, hashed_string( "br_suppressor" ), 1 ) );
    SW_EXPECT_EQUAL( 1, BattleRoyaleGameModeComponentTestAccess::getAttachmentCount( *test._pGameMode ) );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 1, ( test._pGameMode->isPersonProne( BattleRoyaleGameModeComponent::kPlayer ) ? 1 : 0 ) );
    SW_EXPECT_TRUE( test._pGameMode->isFirstPerson() );
    SW_EXPECT_EQUAL( 1, BattleRoyaleGameModeComponentTestAccess::getAttachmentCount( *test._pGameMode ) );
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 소총의 정조준 퍼짐 · 흔들림 수치가 명중 배율을 바꾸고, 숨 참기는 정조준 때만 숨을 써 흔들림을 줄이며, 상태로 왕복한다. 결함: 디렉터가 정조준 입력을 넘기지 않아 수치가 듣지 않았다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, AimingAndHoldingBreathRaiseTheHitScale )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::giveItem( *test._pGameMode, hashed_string( "scifi_rifle" ), 1 ) );
    const float32 hipScale = test._pGameMode->getLongShotScale();
    SW_EXPECT_TRUE( hipScale < 1.0f );

    BattleRoyaleGameModeComponent::Command command;
    command._bHoldBreathHeld = true;
    SW_EXPECT_EQUAL( 0.0f, holdAim( test, command, kBattleRoyaleAimFrames ) );
    SW_EXPECT_EQUAL( 0.0f, test._pGameMode->getAimBlend() );
    SW_EXPECT_EQUAL( 1.0f, test._pGameMode->getBreath() ); // 정조준하지 않으면 숨을 쓰지 않는다

    command._bHoldBreathHeld = false;
    command._bAimHeld        = true;
    const float32 freeSway   = holdAim( test, command, kBattleRoyaleAimFrames );
    SW_EXPECT_EQUAL( 1.0f, test._pGameMode->getAimBlend() );
    SW_EXPECT_TRUE( test._pGameMode->getLongShotScale() > hipScale );

    command._bHoldBreathHeld = true;
    const float32 heldSway   = holdAim( test, command, kBattleRoyaleAimFrames );
    SW_EXPECT_TRUE( heldSway > 0.0f );
    SW_EXPECT_TRUE( heldSway < freeSway * 0.5f );
    SW_EXPECT_EQUAL( 1.0f, test._pGameMode->getLongShotScale() ); // 남은 퍼짐 0.3 도는 60 m 에서 표적 안이다
    const float32 breath = test._pGameMode->getBreath();
    SW_EXPECT_TRUE( breath < 1.0f );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    (void)holdAim( test, BattleRoyaleGameModeComponent::Command{}, kBattleRoyaleAimFrames );
    SW_EXPECT_EQUAL( 0.0f, test._pGameMode->getAimBlend() );
    SW_EXPECT_NEAR( hipScale, test._pGameMode->getLongShotScale(), 1.0e-3f );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 1.0f, test._pGameMode->getAimBlend() );
    SW_EXPECT_EQUAL( breath, test._pGameMode->getBreath() );
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 조준경의 정조준 시간 배율이 정조준을 늦춘다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, ScopeSlowsTheAim )
{
    constexpr int32          kPartialFrames = 12; // 0.2 초 — 정조준 0.5 초의 도중이다
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::giveItem( *test._pGameMode, hashed_string( "scifi_rifle" ), 1 ) );
    BattleRoyaleGameModeComponent::Command command;
    command._bAimHeld = true;
    (void)holdAim( test, command, kPartialFrames );
    const float32 ironBlend = test._pGameMode->getAimBlend();
    (void)holdAim( test, BattleRoyaleGameModeComponent::Command{}, kBattleRoyaleAimFrames );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::giveItem( *test._pGameMode, hashed_string( "br_scope" ), 1 ) );
    (void)holdAim( test, command, kPartialFrames );
    const float32 scopeBlend = test._pGameMode->getAimBlend();
    SW_EXPECT_TRUE( scopeBlend > 0.0f );
    SW_EXPECT_TRUE( scopeBlend < ironBlend * 0.75f );
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 1인칭에서 제자리로 도는 것은 걷기가 아니라 흔들림을 키우지 않는다. 결함: 이동 축의 길이를 걷기로 봐 조준을 돌리기만 해도 흔들림이 두 배가 됐다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, TurningInFirstPersonKeepsTheAimSteady )
{
    const float32 standing = measureFirstPersonSway( float2{ 0.0f, 0.0f } );
    SW_EXPECT_TRUE( standing > 0.0f );
    SW_EXPECT_NEAR( standing, measureFirstPersonSway( float2{ 1.0f, 0.0f } ), 1.0e-6f );
    SW_EXPECT_TRUE( measureFirstPersonSway( float2{ 0.0f, 1.0f } ) > standing * 1.5f );
}

/** @brief [BattleRoyaleGameModeTest] 정조준 버튼을 누른 채라도 자동 플레이가 몰거나 기절하면 정조준이 풀린다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, AimIsReleasedWhenThePlayerLosesControl )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    test::ReflectedFieldRead::edit<int32>( *test._pGameMode, "_squadSize" ) = 2; // 동료가 살아 있어야 죽지 않고 기절한다
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    GameModeComponentTestAccess::setBotsHeld( *test._pGameMode, 1 );
    BattleRoyaleGameModeComponent::Command command;
    command._bAimHeld = true;
    (void)holdAim( test, command, kBattleRoyaleAimFrames );
    SW_EXPECT_EQUAL( 1.0f, test._pGameMode->getAimBlend() );

    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *test._pGameMode, "_bAutoPlay", "true" ) );
    (void)holdAim( test, command, kBattleRoyaleAimFrames );
    SW_EXPECT_EQUAL( 0.0f, test._pGameMode->getAimBlend() );

    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *test._pGameMode, "_bAutoPlay", "false" ) );
    (void)holdAim( test, command, kBattleRoyaleAimFrames );
    SW_EXPECT_EQUAL( 1.0f, test._pGameMode->getAimBlend() );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::hurtPerson( *test._pGameMode, BattleRoyaleGameModeComponent::kPlayer, 2, 1000.0f ) );
    (void)holdAim( test, command, kBattleRoyaleAimFrames );
    SW_EXPECT_TRUE( test._pGameMode->isPlayerDowned() );
    SW_EXPECT_EQUAL( 0.0f, test._pGameMode->getAimBlend() );
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 유한하지 않은 이동 축은 명령째 거절하고, 길이가 1 을 넘는 이동 축은 잘라 빨리 걷지 못한다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, UntrustedMoveIsRefusedOrClamped )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    BattleRoyaleGameModeComponent::Command command;
    command._move     = float2{ std::numeric_limits<float32>::quiet_NaN(), 0.0f };
    command._bAimHeld = true;
    SW_EXPECT_FALSE( test._pGameMode->submitPlayerInput( command ) );
    test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame * 8.0f } );
    SW_EXPECT_EQUAL( 0.0f, test._pGameMode->getAimBlend() );

    const float3 before = test._pGameMode->getPersonPosition( BattleRoyaleGameModeComponent::kPlayer )._value;
    command._move       = float2{ 0.0f, 1000.0f };
    SW_REQUIRE_TRUE( press( test, command ) );
    const float32 walked = float3::getDistance( before, test._pGameMode->getPersonPosition( BattleRoyaleGameModeComponent::kPlayer )._value );
    SW_EXPECT_TRUE( walked > 0.0f );
    SW_EXPECT_TRUE( walked < 1.0f ); // 초속 5 m 로 0.13 초
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 먼 사격의 영점은 부착물의 autoZero 가 정하고 자리 이름은 보지 않는다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, AutoZeroAttachmentZeroesTheLongShot )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    SW_REQUIRE_TRUE( test._projectiles.loadFromDetachedText( kBattleRoyaleDropProjectileXML, "BattleRoyaleGameModeTest" ) );
    SW_REQUIRE_TRUE( test._weapons.loadFromDetachedText( kBattleRoyaleZeroedWeaponXML, "BattleRoyaleGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::giveItem( *test._pGameMode, hashed_string( "pistol" ), 1 ) );
    const float32 ironSight = test._pGameMode->getLongShotScale();
    SW_EXPECT_TRUE( ironSight < 1.0f );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::giveItem( *test._pGameMode, hashed_string( "br_suppressor" ), 1 ) );
    SW_EXPECT_NEAR( ironSight, test._pGameMode->getLongShotScale(), 1.0e-4f );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::giveItem( *test._pGameMode, hashed_string( "br_scope" ), 1 ) );
    SW_EXPECT_NEAR( 1.0f, test._pGameMode->getLongShotScale(), 1.0e-4f );
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 던진 파편은 신관 뒤에 터져 곁의 적을 다치게 하고 위험 지대는 사라진다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, ThrownFragHurtsTheEnemy )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    test::ReflectedFieldRead::edit<float32>( *test._pGameMode, "_botSpeed" ) = 0.1f;
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::giveItem( *test._pGameMode, hashed_string( "br_frag" ), 1 ) );
    BattleRoyaleGameModeComponent::Command command;
    command._bThrowPressed = true;
    SW_REQUIRE_TRUE( press( test, command ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( test._pGameMode->getHazards().size() ) );
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame } );
    }
    SW_EXPECT_EQUAL( 0, static_cast<int32>( test._pGameMode->getHazards().size() ) );
    SW_EXPECT_TRUE( test._pGameMode->getMatch().findPlayer( 1 )->_healthStateMachine.getHealth() < 50.0f );
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 곁의 차에 타서 몰면 연료가 줄고, 죽은 적의 총과 탄은 상자로 남는다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, VehicleBurnsFuelAndTheDeadLeaveACrate )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    test::ReflectedFieldRead::edit<int32>( *test._pGameMode, "_squadCount" ) = 3;
    test::ReflectedFieldRead::edit<sw::vector<sw::float2>>( *test._pGameMode, "_listVehiclePosition" ).push_back( sw::float2{ 25.0f, 25.0f } );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    SW_REQUIRE_TRUE( press( test, makeUsePress() ) );
    SW_EXPECT_EQUAL( 0, BattleRoyaleGameModeComponentTestAccess::getPlayerVehicle( *test._pGameMode ) );
    SW_EXPECT_EQUAL( 1, BattleRoyaleGameModeComponentTestAccess::getDrivingWatch( *test._pGameMode ) );
    BattleRoyaleGameModeComponent::Command drive;
    drive._move     = float2{ 0.0f, 1.0f };
    drive._bAimHeld = true;
    SW_REQUIRE_TRUE( press( test, drive ) );
    SW_EXPECT_EQUAL( 0.0f, test._pGameMode->getAimBlend() ); // 운전석에서는 겨누지 못한다
    SW_EXPECT_TRUE( BattleRoyaleGameModeComponentTestAccess::getFirstVehicleFuel( *test._pGameMode ) < 100.0f );

    SW_EXPECT_EQUAL( 0, BattleRoyaleGameModeComponentTestAccess::countCrateItems( *test._pGameMode ) );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::hurtPerson( *test._pGameMode, 1, BattleRoyaleGameModeComponent::kPlayer, 1000.0f ) );
    test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame * 8.0f } );
    SW_EXPECT_TRUE( BattleRoyaleGameModeComponentTestAccess::countCrateItems( *test._pGameMode ) >= 2 ); // 총과 탄
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 핑은 곁의 무더기 가운데 가장 가까운 것을 찍는다. 결함: 반경 안의 목록 첫 무더기를 찍었다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, PingMarksTheNearestPile )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test.runUntil( BattleRoyalePhase::Battle ) );
    // 적은 핑이 적을 고르는 거리(30 m) 밖이다 — 무더기를 찍는 갈래로 간다.
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::placePerson( *test._pGameMode, BattleRoyaleGameModeComponent::kPlayer, 5.0f, 5.0f ) );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::placePerson( *test._pGameMode, 1, 45.0f, 45.0f ) );

    vector<BattleRoyaleGroundItem>& listItem = test::ReflectedFieldRead::edit<vector<BattleRoyaleGroundItem>>( *test._pGameMode, "_listGroundItem" );
    listItem.clear();
    BattleRoyaleGroundItem pile;
    pile._itemID   = hashed_string( "ammo_light" );
    pile._count    = 1;
    pile._position = float2{ 9.0f, 5.0f }; // 4 m — 목록의 앞
    listItem.push_back( pile );
    pile._position = float2{ 6.0f, 5.0f }; // 1 m — 목록의 뒤
    listItem.push_back( pile );

    PingType type = PingType::Move;
    float3   position{};
    test._pGameMode->describePing( type, position );
    SW_EXPECT_TRUE( type == PingType::Item );
    SW_EXPECT_NEAR( 6.0f, position._x, 1.0e-3f );
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 분대원은 빈 운전석의 차에 타지 않고, 구역 밖의 차는 부품이 상하고, 3인칭 고정 서버는 시점을 바꾸지 않는다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, MateKeepsTheDriverSeatFreeAndTheZoneWearsTheVehicle )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    test::ReflectedFieldRead::edit<sw::vector<sw::float2>>( *test._pGameMode, "_listVehiclePosition" ).push_back( sw::float2{ 25.0f, 25.0f } );
    test::ReflectedFieldRead::edit<sw::BattleRoyaleViewPolicy>( *test._pGameMode, "_viewPolicy" ) = sw::BattleRoyaleViewPolicy::ThirdOnly;
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    BattleRoyaleGameModeComponent::Command view;
    view._bViewPressed = true;
    SW_REQUIRE_TRUE( press( test, view ) );
    SW_EXPECT_FALSE( test._pGameMode->isFirstPerson() );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::placePerson( *test._pGameMode, 1, 60.0f, 60.0f ) );
    SW_REQUIRE_TRUE( press( test, makeUsePress() ) );
    BattleRoyaleGameModeComponent::Command seat;
    seat._bSeatPressed = true;
    SW_REQUIRE_TRUE( press( test, seat ) );
    SW_EXPECT_EQUAL( 0, BattleRoyaleGameModeComponentTestAccess::getDrivingWatch( *test._pGameMode ) );
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::placePerson( *test._pGameMode, 1, 26.0f, 25.0f ) );
    test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame * 8.0f } );
    SW_EXPECT_EQUAL( 1, BattleRoyaleVehicleTestAccess::countOccupants( test._pGameMode->getVehicles().front() ) );

    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::parkVehicle( *test._pGameMode, 0, -100.0f, -100.0f ) );
    test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame * 8.0f } );
    SW_EXPECT_TRUE( BattleRoyaleGameModeComponentTestAccess::getFirstVehicleDamage( *test._pGameMode ) > 0.0f );
    test._manager.endPlay();
}

/**
 * @brief [BattleRoyaleGameModeTest] 결함: 판의 씨앗을
 싣지 않아, 다른 씨앗으로 연 판(서버 월드는 열 때마다 난수)에 상태를 읽으면 비행 경로가 그 판의 것으로 바뀌었다.
 *        씨앗을 싣고 그 씨앗으로 비행 경로를 다시 정한다 — 내리기 전 사람의 자리가 쓴 판과 같다
 */
SW_TEST_CASE( BattleRoyaleGameModeTest, StateCarriesTheMatchSeed )
{
    vector<uint8>    bytes;
    AbsolutePosition written;
    {
        BattleRoyaleDirectorTest first;
        SW_REQUIRE_TRUE( first.open() );
        game::ScopedGameScope scopedScope( first._scope );
        first._manager.beginPlay();
        SW_REQUIRE_TRUE( first._pGameMode->isStarted() );
        first._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame } );
        written = first._pGameMode->getPersonPosition( BattleRoyaleGameModeComponent::kPlayer );
        Archive archive;
        first._pGameMode->writeState( archive );
        bytes.assign( archive.getData(), archive.getData() + archive.getSize() );
        first._manager.endPlay();
    }
    BattleRoyaleDirectorTest second;
    SW_REQUIRE_TRUE( second.open( kBattleRoyaleOtherSeedXML ) );
    game::ScopedGameScope scopedScope( second._scope );
    second._manager.beginPlay();
    SW_REQUIRE_TRUE( second._pGameMode->isStarted() );
    second._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame } );
    SW_EXPECT_TRUE( float3::getDistance( written._value, second._pGameMode->getPersonPosition( BattleRoyaleGameModeComponent::kPlayer )._value ) > 1.0f ); // 다른 씨앗은 다른 비행 경로다
    sw::ComponentStateCodec::restoreComponent( *second._pGameMode, std::move( bytes ) );
    SW_EXPECT_NEAR( 0.0f, float3::getDistance( written._value, second._pGameMode->getPersonPosition( BattleRoyaleGameModeComponent::kPlayer )._value ), 1.0e-3f );
    second._manager.endPlay();
}

/**
 * @brief [BattleRoyaleGameModeTest] 전투 도중의 키 상태를 새 디렉터에 복원하고 같은 프레임을 돌리면 기록과 같은 바이트가 된다
 * @details 결함: 낙하 단계를 위치에서 다시 셈하고 컴퓨터의 길 · 다시 구할 때까지 남은 시간을 비워, 복원 직후 길을 새로 구해 기록과 갈렸다.
 */
SW_TEST_CASE( BattleRoyaleGameModeTest, RestoredKeyStepsLikeTheRecord )
{
    constexpr int32 kStepsAfterKey = 12;
    vector<uint8>   keyBytes;
    vector<uint8>   recordedBytes;
    {
        BattleRoyaleDirectorTest recorded;
        SW_REQUIRE_TRUE( recorded.open() );
        game::ScopedGameScope scopedScope( recorded._scope );
        recorded._manager.beginPlay();
        SW_REQUIRE_TRUE( recorded.runUntil( BattleRoyalePhase::Battle ) );
        for ( int32 frame = 0; frame < 3; ++frame )
        {
            recorded._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame } ); // 컴퓨터가 길을 구하고 기다리는 중에 키를 뜬다
        }
        Archive key;
        recorded._pGameMode->writeState( key );
        keyBytes.assign( key.getData(), key.getData() + key.getSize() );
        for ( int32 frame = 0; frame < kStepsAfterKey; ++frame )
        {
            recorded._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame } );
        }
        Archive after;
        recorded._pGameMode->writeState( after );
        recordedBytes.assign( after.getData(), after.getData() + after.getSize() );
        recorded._manager.endPlay();
    }
    BattleRoyaleDirectorTest replayed;
    SW_REQUIRE_TRUE( replayed.open() );
    game::ScopedGameScope scopedScope( replayed._scope );
    replayed._manager.beginPlay();
    SW_REQUIRE_TRUE( replayed._pGameMode->isStarted() );
    sw::ComponentStateCodec::restoreComponent( *replayed._pGameMode, std::move( keyBytes ) );
    SW_REQUIRE_TRUE( replayed._pGameMode->getPhase() == BattleRoyalePhase::Battle );
    for ( int32 frame = 0; frame < kStepsAfterKey; ++frame )
    {
        replayed._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame } );
    }
    Archive after;
    replayed._pGameMode->writeState( after );
    const vector<uint8> replayedBytes( after.getData(), after.getData() + after.getSize() );
    SW_EXPECT_TRUE( replayedBytes == recordedBytes );
    replayed._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 판이 열리기 전의 입력 명령은 거절한다 — 클라이언트가 먼저 돌아도 판을 바꾸지 않는다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, InputBeforeTheMatchOpensIsRefused )
{
    GameObjectManager              manager;
    BattleRoyaleGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<BattleRoyaleGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->isAcceptingInput() );
    BattleRoyaleGameModeComponent::Command command;
    command._move      = float2{ 1.0f, 0.0f };
    command._bFireHeld = true;
    SW_EXPECT_FALSE( pGameMode->submitPlayerInput( command ) );
    SW_EXPECT_FALSE( BattleRoyaleGameModeComponentTestAccess::findRemaining( *pGameMode ).has_value() );
}

/** @brief [BattleRoyaleGameModeTest] 규칙 카탈로그가 범위에 없으면 오류를 남기고 판을 열지 않는다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, MatchWithoutTheCatalogDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.BoundCatalogMissing" );
    GameObjectManager              manager;
    BattleRoyaleGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<BattleRoyaleGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pGameMode, *BattleRoyaleGameModeComponent::StaticType(), kBattleRoyaleGameModeXML ).isRead() ); // 카탈로그만 빠진 디렉터
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 쓰기 명령으로 비행기에서 내리고, 모두 닿으면 전투가 시작되며, 구역이 점이 되어 마지막 분대가 남으면 판이 끝난다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, DropThenZoneEndsTheMatch )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open() );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( BattleRoyaleDropPhase::OnPlane, test._pGameMode->getPlayerDropPhase() );
    SW_EXPECT_TRUE( test._pGameMode->getPersonPosition( BattleRoyaleGameModeComponent::kPlayer )._value._y > 0.0f );
    test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame } );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( makeUsePress() ) );
    for ( int32 frame = 0; frame < 2; ++frame )
    {
        test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame } );
    }
    SW_EXPECT_EQUAL( BattleRoyaleDropPhase::Falling, test._pGameMode->getPlayerDropPhase() );

    // 낙하 도중의 상태 바이트가 같은 판으로 되살아난다.
    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( BattleRoyaleDropPhase::Falling, test._pGameMode->getPlayerDropPhase() );
    SW_EXPECT_EQUAL( 2, BattleRoyaleGameModeComponentTestAccess::findRemaining( *test._pGameMode ).value() );
    Archive rewritten;
    test._pGameMode->writeState( rewritten );
    SW_EXPECT_EQUAL( written.getSize(), rewritten.getSize() );

    SW_REQUIRE_TRUE( test.runUntil( BattleRoyalePhase::Battle ) );
    SW_EXPECT_EQUAL( BattleRoyaleDropPhase::Landed, test._pGameMode->getPlayerDropPhase() );
    SW_EXPECT_EQUAL( 0.0f, test._pGameMode->getPersonPosition( BattleRoyaleGameModeComponent::kPlayer )._value._y );
    SW_REQUIRE_TRUE( test.runUntil( BattleRoyalePhase::Ended ) );
    SW_EXPECT_FALSE( test._pGameMode->isAcceptingInput() );
    SW_EXPECT_TRUE( BattleRoyaleGameModeComponentTestAccess::findRemaining( *test._pGameMode ).value() <= 1 );
    SW_EXPECT_EQUAL( 1, test._soundPlayer.countPosted( "BattleRoyaleZoneRevealed" ) ); // 단계가 하나인 구역이다
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 죽은 뒤 카메라는 다른 사람을 따르고, 쓰기를 누르면 다음 사람으로 넘어간다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, DeadPlayerUsePicksTheNextPerson )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open() );
    test::ReflectedFieldRead::edit<int32>( *test._pGameMode, "_squadCount" ) = 3; // 죽은 뒤 볼 사람이 둘
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( BattleRoyaleGameModeComponent::kPlayer, test._pGameMode->getCameraPerson() );
    SW_REQUIRE_TRUE( test.runUntil( BattleRoyalePhase::Battle ) ); // 모두 내리기 전에는 판이 피해를 받지 않는다
    BattleRoyaleMatch& match = test::ReflectedFieldRead::edit<sw::optional<BattleRoyaleMatch>>( *test._pGameMode, "_match" ).value();
    (void)match.applyDamage( BattleRoyaleGameModeComponent::kPlayer, 1, 1000.0f, BattleRoyaleHitZone::Limb );

    const int32 first = test._pGameMode->getCameraPerson();
    SW_EXPECT_TRUE( first != BattleRoyaleGameModeComponent::kPlayer );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( makeUsePress() ) );
    const int32 second = test._pGameMode->getCameraPerson();
    SW_EXPECT_TRUE( second != first );
    SW_EXPECT_TRUE( second != BattleRoyaleGameModeComponent::kPlayer );
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 총 목록에 표에 없는 총이 있으면 오류를 남기고 판을 열지 않는다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, UnknownWeaponDoesNotOpen )
{
    SW_EXPECT_LOG( "BattleRoyale.WeaponRefused" );
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleUnknownWeaponXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_EXPECT_FALSE( test._pGameMode->isStarted() );
    test._manager.endPlay();
}

/** @brief [BattleRoyaleGameModeTest] 바닥의 더 나은 총은 탄창을 채워 바꿔 들고 그 탄은 더 넣을 탄이 되며, 든 총과 탄이 상태로 왕복한다 */
SW_TEST_CASE( BattleRoyaleGameModeTest, BetterWeaponAndAmmoArePickedUp )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleLootXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 12, test._pGameMode->getPlayerMagazine() );
    SW_EXPECT_EQUAL( 24, test._pGameMode->getPlayerSpareAmmo() );
    SW_REQUIRE_TRUE( test.runUntil( BattleRoyalePhase::Battle ) );
    test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame * 2.0f } );
    const ItemDef* const pItem = test._pGameMode->findPlayerWeaponItem();
    SW_REQUIRE_NOT_NULL( pItem );
    SW_EXPECT_TRUE( pItem->_id == hashed_string( "scifi_rifle" ) );
    SW_EXPECT_EQUAL( 24, test._pGameMode->getPlayerMagazine() );
    const int32 spareAmmo = test._pGameMode->getPlayerSpareAmmo();
    SW_EXPECT_TRUE( spareAmmo >= 48 );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 24, test._pGameMode->getPlayerMagazine() );
    SW_EXPECT_EQUAL( spareAmmo, test._pGameMode->getPlayerSpareAmmo() );
    test._manager.endPlay();
}

/**
 * @brief [BattleRoyaleGameModeTest] 결함: 죽은 사람의 상자가 가방 묶음을 id · 수로만 놓아 품질이 사라졌다. 상자 무더기가 품질을 싣고, 주운 사람의 가방에서도 그 품질의 칸이다
 * @details 변이: `dropCrate` 가 품질 없이 놓으면 상자 무더기의 품질이 0 이고, `tryTakeItem` 이 품질 없이 넣으면 주운 칸의 품질이 0 이다.
 */
SW_TEST_CASE( BattleRoyaleGameModeTest, CrateKeepsTheStackQuality )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    test::ReflectedFieldRead::edit<int32>( *test._pGameMode, "_squadCount" ) = 3; // 1 번이 죽어도 판이 이어진다
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    const hashed_string          frag( "br_frag" );
    optional<BattleRoyaleMatch>& match = test::ReflectedFieldRead::edit<optional<BattleRoyaleMatch>>( *test._pGameMode, "_match" );
    SW_REQUIRE_TRUE( match.has_value() );
    SW_REQUIRE_EQUAL( 1, match->findPlayerMutable( 1 )->_inventory.addItem( frag, 1, 2 ) ); // 품질 2 묶음을 든 채 죽는다

    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::hurtPerson( *test._pGameMode, 1, BattleRoyaleGameModeComponent::kPlayer, 1000.0f ) );
    test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame * 8.0f } );
    const BattleRoyaleGroundItem* pDropped = nullptr;
    for ( const BattleRoyaleGroundItem& item : test._pGameMode->getGroundItems() )
    {
        if ( item._crate == 1 && item._itemID == frag )
            pDropped = &item;
    }
    SW_REQUIRE_NOT_NULL( pDropped );
    SW_EXPECT_EQUAL( 2, pDropped->_quality );

    // 상자 자리에 서면 줍는다 — 주운 칸도 품질 2 다
    SW_REQUIRE_TRUE( BattleRoyaleGameModeComponentTestAccess::placePerson( *test._pGameMode, BattleRoyaleGameModeComponent::kPlayer, pDropped->_position._x, pDropped->_position._y ) );
    test._manager.update( GameSeconds{ kBattleRoyaleGameModeFrame * 8.0f } );
    const Inventory& bag     = match->findPlayer( BattleRoyaleGameModeComponent::kPlayer )->_inventory;
    int32            quality = -1;
    for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
    {
        if ( bag.getSlot( slot ).isEmpty() == false && bag.getSlot( slot )._itemID == frag )
            quality = MathUtil::max( quality, bag.getSlot( slot )._quality );
    }
    SW_EXPECT_EQUAL( 2, quality );
    test._manager.endPlay();
}

/**
 * @brief [BattleRoyaleGameModeTest] 컴퓨터는 가방에 그 품질로 자리가 없는 탄 무더기를 가지러 가지 않는다 — 주울 수 없는 무더기 앞에 서 있지 않는다. 쌓을 수 있는 품질이면 가지러 간다
 * @details 변이: `findWantedItem` 이 무더기의 품질 없이 자리를 보면 보통 탄 칸의 빈 자리를 세어 품질 2 무더기를 고르고 첫 단언이 진다(줍기 `tryTakeItem` 은 품질로 자리를 봐 실패한다).
 */
SW_TEST_CASE( BattleRoyaleGameModeTest, BotSkipsAmmoItHasNoRoomFor )
{
    BattleRoyaleDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kBattleRoyaleGameModeXML, kBattleRoyaleActionCatalogXML ) );
    test::ReflectedFieldRead::edit<int32>( *test._pGameMode, "_startReserveAmmo" ) = 0; // 예비탄 없이 시작해 탄이 모자라다
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( runToSkirmish( test ) );
    optional<BattleRoyaleMatch>& match = test::ReflectedFieldRead::edit<optional<BattleRoyaleMatch>>( *test._pGameMode, "_match" );
    SW_REQUIRE_TRUE( match.has_value() );

    // 1 번의 가방: 보통 탄 한 칸(자리가 남는다)과 나머지 칸을 채운 수류탄 — 빈 칸이 없어 품질이 다른 탄은 들어갈 데가 없다
    const hashed_string ammo( "ammo_light" );
    Inventory&          botBag = match->findPlayerMutable( 1 )->_inventory;
    botBag.clear();
    SW_REQUIRE_EQUAL( 1, botBag.addItem( ammo, 1 ) );
    const int32 restSlots = botBag.getSlotCount() - 1;
    SW_REQUIRE_EQUAL( restSlots, botBag.addItem( hashed_string( "br_frag" ), restSlots ) );

    vector<BattleRoyaleGroundItem>& listItem = test::ReflectedFieldRead::edit<vector<BattleRoyaleGroundItem>>( *test._pGameMode, "_listGroundItem" );
    listItem.clear();
    BattleRoyaleGroundItem pile;
    pile._itemID   = ammo;
    pile._count    = 10;
    pile._quality  = 2;
    pile._position = float2{ 30.0f, 25.0f }; // 1 번(28, 25)에서 2 m
    listItem.push_back( pile );

    constexpr float32 kLootRange = 40.0f;
    SW_EXPECT_FALSE( test::ReflectedMethod<optional<float2>( int32, float32 )>::call( *test._pGameMode, kFindWantedItem, 1, kLootRange ).has_value() );
    listItem.front()._quality     = 0; // 보통 탄은 든 칸에 쌓인다
    const optional<float2> wanted = test::ReflectedMethod<optional<float2>( int32, float32 )>::call( *test._pGameMode, kFindWantedItem, 1, kLootRange );
    SW_REQUIRE_TRUE( wanted.has_value() );
    SW_EXPECT_NEAR( 30.0f, wanted->_x, 1.0e-3f );
    test._manager.endPlay();
}

SW_TEST_FILE_END()
