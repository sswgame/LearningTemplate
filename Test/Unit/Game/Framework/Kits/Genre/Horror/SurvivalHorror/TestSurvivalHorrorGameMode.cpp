// SurvivalHorrorGameModeTest — 생존 공포 디렉터: 명령은 판이 열린 동안만 받고, 배치가 카탈로그 · 방과 다르면 열지 않으며, 열쇠 → 잠긴 문 → 전투 → 목표 방으로 이기고, 전투 중의 상태는 왕복한다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/Component/SurvivalHorrorGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Time/FixedStepTestRun.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestSurvivalHorrorGameMode )

using namespace sw;

namespace
{
    /** @struct SurvivalHorrorGameModeComponentTestAccess @brief `SurvivalHorrorGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SurvivalHorrorGameModeComponentTestAccess
    {
        static constexpr const utf8* kGetHealth = "getHealth";
        static constexpr const utf8* kGetSanity = "getSanity";

        static float32 getHealth( const SurvivalHorrorGameModeComponent& self ) { return test::ReflectedMethod<float32()>::call( self, kGetHealth ); }
        static float32 getSanity( const SurvivalHorrorGameModeComponent& self ) { return test::ReflectedMethod<float32()>::call( self, kGetSanity ); }

        static constexpr const utf8* kBagField = "_bag";
        static constexpr const utf8* kPlayerPositionField = "_playerPosition";
        static constexpr const utf8* kSessionField = "_session";

        static int32 countMonsters( const SurvivalHorrorGameModeComponent& self )
        {
            int32 count = 0;
            for ( size_t spot = 0; spot < self.getStage()._listSpot.size(); ++spot )
            {
                count += self.getStage()._listSpot[spot]._type == SurvivalHorrorInteractionPointType::Monster && self.isSpotUsed( spot ) == false ? 1 : 0;
            }
            return count;
        }
        static int32 getHeldCount( const SurvivalHorrorGameModeComponent& self, const hashed_string& itemID ) { return test::ReflectedFieldRead::readReference<GridInventory>( self, kBagField ).getItemCount( itemID ); }
        static float32 getPlayerX( const SurvivalHorrorGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<float2>( self, kPlayerPositionField )._x; }
        [[nodiscard]] static bool hurtPlayer( SurvivalHorrorGameModeComponent& self, float32 health, float32 sanity )
        {
            const bool bNegative = health < 0.0f || sanity < 0.0f;
            if ( self.isAcceptingInput() == false || bNegative )
                return false;
            test::ReflectedFieldRead::edit<optional<SurvivalHorrorSession>>( self, kSessionField ).value( SW_FUNCTION_SIGNATURE ).applyDamage( health ); // 다했는지는 다음 걸음의 `settle` 이 본다
            test::ReflectedFieldRead::edit<optional<SurvivalHorrorSession>>( self, kSessionField ).value( SW_FUNCTION_SIGNATURE ).loseSanity( sanity, hashed_string( "survivalhorror.hurt" ) );
            return true;
        }
    };

    constexpr const utf8* kSurvivalGameModeXML = R"(<SurvivalHorrorCatalog>
  <Rules maxHealth="100" maxSanity="100" darknessDrain="5" sanityRegen="0" repeatSightingScale="0.5" maxBattery="10" batteryDrain="1" gridWidth="4" gridHeight="2"/>
  <Monster id="zombie" sanityLoss="20" speed="1" toughness="1" damage="0" horror="0"/>
  <Lock id="redDoor" key="keyRed" flag="redDoorOpen"/>
  <Combine id="mixHerb" a="herb" b="herb" out="mix"/>
</SurvivalHorrorCatalog>)";

    constexpr const utf8* kSurvivalGameModeItemsXML = R"(<ItemCatalog>
  <Item id="keyRed"><SurvivalHorrorItem type="Key"/></Item>
  <Item id="herb" maxStack="2"><SurvivalHorrorItem type="Heal" heal="25"/></Item>
  <Item id="mix"><SurvivalHorrorItem type="Heal" heal="60"/></Item>
  <Item id="ammo" maxStack="10"><SurvivalHorrorItem type="Ammo"/></Item>
</ItemCatalog>)";

    constexpr const utf8* kSurvivalGameModeAreas = R"(<AreaGraph><Area id="hall" region="House" x="0" y="0" w="8" h="8"/><Area id="cellar" region="Dark" x="8" y="0" w="8" h="8"/>
  <Area id="exit" region="House" x="16" y="0" w="8" h="8"/><Link from="hall" to="cellar" type="redDoor" requires="redDoorOpen"/><Link from="cellar" to="exit" type="Passage"/></AreaGraph>)";
    constexpr float32     kSurvivalGameModeStep  = 1.0f / 60.0f;

    /** @brief 카탈로그를 건 게임 범위와 방 그래프를 둔 임시 도메인입니다. 테스트 본문이 `ScopedGameScope` 로 겁니다. */
    struct SurvivalGameModeFixture
    {
        test::ScopedScratchDomain _domain{};
        SurvivalHorrorCatalog     _catalog{};
        ItemCatalog               _items{};
        RecordingSoundPlayer      _soundPlayer{};
        SubsystemCollection       _scope{};

        [[nodiscard]] bool setUp()
        {
            (void)_domain.makeDiskFolder( "survival/data" ); // 폴더만 만든다
            return FileUtil::writeFile( _domain.makeDiskPath( "survival/data/house.areas.xml" ), kSurvivalGameModeAreas ).has_value() &&
                   _catalog.loadFromDetachedText( kSurvivalGameModeXML, "SurvivalHorrorGameModeTest" ) &&
                   _items.loadFromDetachedText( kSurvivalGameModeItemsXML, "SurvivalHorrorGameModeTest" ) && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<SurvivalHorrorCatalog>( &_catalog ) && _scope.registerBorrowed<const ItemCatalog>( &_items );
        }

        /** @brief 홀 가운데(4,4)에서 시작해 열쇠 · 지하실의 괴물을 지나 출구로 가는 집입니다. */
        static SurvivalHorrorMapLayout makeStage()
        {
            SurvivalHorrorMapLayout stage;
            stage._startArea  = "hall";
            stage._goalArea   = "exit";
            stage._darkRegion = "Dark";
            SurvivalHorrorInteractionPoint key;
            key._item     = CatalogKey<ItemDef>{ hashed_string( "keyRed" ) };
            key._area     = "hall";
            key._position = float2{ 4.0f, 5.0f };
            stage._listSpot.push_back( key );
            SurvivalHorrorInteractionPoint monster;
            monster._id       = "zombie";
            monster._area     = "cellar";
            monster._position = float2{ 12.0f, 5.0f };
            monster._type     = SurvivalHorrorInteractionPointType::Monster;
            stage._listSpot.push_back( monster );
            return stage;
        }

        static SurvivalHorrorGameModeComponent* addDirector( GameObjectManager& manager, const SurvivalHorrorMapLayout& stage )
        {
            SurvivalHorrorGameModeComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SurvivalHorrorGameModeComponent>();
            const bool                       bSet      = pDirector != nullptr && PropertyTestUtil::applyText( *pDirector, "_areaGraph", test::ScopedScratchDomain::makeID( "survival/data/house.areas.xml" ).str() ) &&
                              PropertyTestUtil::applyText( *pDirector, "_winReward", "20" ) && PropertyTestUtil::applyText( *pDirector, "_resultHold", "1000" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_flashlightSound", "SurvivalHorrorFlashlight" ) && PropertyTestUtil::applyText( *pDirector, "_pickupSound", "SurvivalHorrorPickup" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_healSound", "SurvivalHorrorHeal" ) && PropertyTestUtil::applyText( *pDirector, "_fightSound", "SurvivalHorrorFight" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_shotSound", "SurvivalHorrorShot" ) && PropertyTestUtil::applyText( *pDirector, "_hurtSound", "SurvivalHorrorHurt" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_wonSound", "SurvivalHorrorWon" ) && PropertyTestUtil::applyText( *pDirector, "_lostSound", "SurvivalHorrorLost" );
            // 사건별 소리는 씬이 채우는 데이터다 — 코드로 지은 감독에는 테스트가 세는 칸만 씬과 같은 값으로 넣는다.
            using SoundTable              = EnumArray<SurvivalHorrorEventType, hashed_string>;
            SoundTable* const pEventSound = bSet ? PropertyTestUtil::findValue<SoundTable>( *pDirector, "_arrEventSound" ) : nullptr;
            if ( pEventSound == nullptr || PropertyTestUtil::write( *pDirector, "_stage", stage ) == false )
                return nullptr; // 결과 유지 시간이 길어 미니게임 흐름이 없는 테스트가 끝내기를 부르지 않는다
            ( *pEventSound )[SurvivalHorrorEventType::AreaEntered] = hashed_string( "SurvivalHorrorArea" );
            return pDirector;
        }

        /** @brief 동쪽으로 @p seconds 동안 걷습니다. */
        static void walkEast( GameObjectManager& manager, SurvivalHorrorGameModeComponent& director, float32 seconds )
        {
            SurvivalHorrorCommand command;
            command._move = float2{ 1.0f, 0.0f };
            test::FixedStepTestRun::run( seconds, kSurvivalGameModeStep, [&]()
            {
                (void)director.submitPlayerInput( command ); // 끝난 판이면 거절한다
                manager.update( GameSeconds{ kSurvivalGameModeStep } );
            } );
        }

        static void pressUse( GameObjectManager& manager, SurvivalHorrorGameModeComponent& director )
        {
            SurvivalHorrorCommand command;
            command._bUseTriggered = SW_TRUE;
            (void)director.submitPlayerInput( command ); // 끝난 판이면 거절한다
            manager.update( GameSeconds{ kSurvivalGameModeStep } );
        }
    };
} // namespace

/** @brief [SurvivalHorrorGameModeTest] 판이 열리기 전의 명령은 거절한다 */
SW_TEST_CASE( SurvivalHorrorGameModeTest, CommandsBeforeTheHouseOpensAreRefused )
{
    GameObjectManager                manager;
    SurvivalHorrorGameModeComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SurvivalHorrorGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_EXPECT_FALSE( pDirector->isAcceptingInput() );
    SW_EXPECT_FALSE( pDirector->submitPlayerInput( SurvivalHorrorCommand{} ) );
}

/** @brief [SurvivalHorrorGameModeTest] 카탈로그에 없는 물건 · 방에 없는 자리면 오류를 남기고 판을 열지 않는다 */
SW_TEST_CASE( SurvivalHorrorGameModeTest, StageMustMatchTheCatalogAndTheGraph )
{
    SW_EXPECT_LOG( "SurvivalHorrorMapLayout.UnknownSpot" );
    SurvivalGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope scopedScope( fixture._scope );
    SurvivalHorrorMapLayout   stage = SurvivalGameModeFixture::makeStage();
    stage._listSpot[0]._item    = CatalogKey<ItemDef>{ hashed_string( "keyBlue" ) };
    GameObjectManager                manager;
    SurvivalHorrorGameModeComponent* pDirector = SurvivalGameModeFixture::addDirector( manager, stage );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_EXPECT_FALSE( pDirector->isStarted() );
    manager.endPlay();
}

/** @brief [SurvivalHorrorGameModeTest] 열쇠 없이는 문에 막히고, 열쇠를 주워 열고 들어가면 괴물을 보고 어둠에서 정신력이 깎이며, 싸워 이기고 출구에 들면 이긴다 — 전투 중의 상태는 다른 디렉터로 왕복한다 */
SW_TEST_CASE( SurvivalHorrorGameModeTest, KeyFightAndExit )
{
    SurvivalGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope            scopedScope( fixture._scope );
    GameObjectManager                manager;
    SurvivalHorrorGameModeComponent* pDirector = SurvivalGameModeFixture::addDirector( manager, SurvivalGameModeFixture::makeStage() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_EXPECT_EQUAL( 1, SurvivalHorrorGameModeComponentTestAccess::countMonsters( *pDirector ) );

    SurvivalGameModeFixture::pressUse( manager, *pDirector );
    SW_EXPECT_EQUAL( 1, pDirector->getItemCount() );
    SurvivalGameModeFixture::pressUse( manager, *pDirector ); // 이미 주운 자리다
    SW_EXPECT_EQUAL( 1, pDirector->getItemCount() );

    SurvivalGameModeFixture::walkEast( manager, *pDirector, 2.0f ); // 4 m/s — 홀(4,4)에서 지하실 (12,4) 근처까지
    SW_EXPECT_EQUAL( 0, pDirector->getItemCount() );              // 열쇠는 문에 쓰였다
    SW_EXPECT_TRUE( pDirector->isInDarkness() );
    SW_EXPECT_TRUE( fixture._soundPlayer.countPosted( "SurvivalHorrorArea" ) >= 1 );              // 지하실에 들었다
    SW_EXPECT_TRUE( SurvivalHorrorGameModeComponentTestAccess::getSanity( *pDirector ) < 80.0f ); // 목격 20 + 어둠
    SurvivalGameModeFixture::pressUse( manager, *pDirector );
    SW_REQUIRE_TRUE( pDirector->isFighting() );

    Archive written;
    pDirector->writeState( written );
    GameObjectManager                restoredManager;
    SurvivalHorrorGameModeComponent* pRestored = SurvivalGameModeFixture::addDirector( restoredManager, SurvivalGameModeFixture::makeStage() );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );
    SW_EXPECT_TRUE( pRestored->isFighting() );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    restoredManager.endPlay();

    constexpr int32 kMaxSteps = 1800;
    for ( int32 step = 0; step < kMaxSteps && pDirector->isFighting(); ++step )
    {
        manager.update( GameSeconds{ kSurvivalGameModeStep } );
    }
    SW_EXPECT_EQUAL( 0, SurvivalHorrorGameModeComponentTestAccess::countMonsters( *pDirector ) );
    SurvivalGameModeFixture::walkEast( manager, *pDirector, 2.0f );
    SW_EXPECT_EQUAL( MatchResult::Win, pDirector->getMatchResult() );
    vector<MinigameResultValue> listValue;
    pDirector->collectMinigameResult( listValue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listValue.size() );
    SW_EXPECT_EQUAL( int64{ 20 }, listValue[0]._amount );
    manager.endPlay();
}

/** @brief [SurvivalHorrorGameModeTest] 열쇠 없이 잠긴 문을 밀면 방 안에 멈춘다 */
SW_TEST_CASE( SurvivalHorrorGameModeTest, LockedDoorStopsThePlayer )
{
    SurvivalGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope            scopedScope( fixture._scope );
    GameObjectManager                manager;
    SurvivalHorrorGameModeComponent* pDirector = SurvivalGameModeFixture::addDirector( manager, SurvivalGameModeFixture::makeStage() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SurvivalGameModeFixture::walkEast( manager, *pDirector, 2.0f );
    SW_EXPECT_TRUE( SurvivalHorrorGameModeComponentTestAccess::getPlayerX( *pDirector ) < 8.0f );
    SW_EXPECT_FALSE( pDirector->isInDarkness() );
    manager.endPlay();
}

/** @brief [SurvivalHorrorGameModeTest] 조사자 값이 틀려 전투가 거절되면 탄약을 쓰지 않는다 */
SW_TEST_CASE( SurvivalHorrorGameModeTest, RefusedFightKeepsTheAmmo )
{
    SW_EXPECT_LOG( "SurvivalHorrorEncounter.RefusedInvestigator" );
    SurvivalGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope scopedScope( fixture._scope );
    SurvivalHorrorMapLayout   stage = SurvivalGameModeFixture::makeStage();
    SurvivalHorrorInteractionPoint    ammo;
    ammo._item     = CatalogKey<ItemDef>{ hashed_string( "ammo" ) };
    ammo._area     = "hall";
    ammo._position = float2{ 4.5f, 4.0f }; // 시작 자리(4,4)에서 열쇠보다 가깝다 — 첫 누름이 줍는다
    ammo._count    = 3;
    stage._listSpot.push_back( ammo );
    GameObjectManager                manager;
    SurvivalHorrorGameModeComponent* pDirector = SurvivalGameModeFixture::addDirector( manager, stage );
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pDirector, "_ammoStrength", "1" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *pDirector, "_ammoItem", CatalogKey<ItemDef>{ hashed_string( "ammo" ) } ) );
    SurvivalHorrorInvestigator* const pInvestigator = PropertyTestUtil::findValue<SurvivalHorrorInvestigator>( *pDirector, "_investigator" );
    SW_REQUIRE_NOT_NULL( pInvestigator );
    pInvestigator->_speed = 0.0f; // 전투가 거절하는 값이다
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );

    SurvivalGameModeFixture::pressUse( manager, *pDirector ); // 탄약
    SurvivalGameModeFixture::pressUse( manager, *pDirector ); // 열쇠
    const hashed_string ammoID( "ammo" );
    SW_REQUIRE_EQUAL( 3, pDirector->getSession().getInventory().getItemCount( ammoID ) );
    SurvivalGameModeFixture::walkEast( manager, *pDirector, 2.0f );
    SW_REQUIRE_TRUE( pDirector->isInDarkness() ); // 지하실의 괴물 곁이다
    SurvivalGameModeFixture::pressUse( manager, *pDirector );
    SW_EXPECT_FALSE( pDirector->isFighting() );
    SW_EXPECT_EQUAL( 3, pDirector->getSession().getInventory().getItemCount( ammoID ) );
    manager.endPlay();
}

/** @brief [SurvivalHorrorGameModeTest] 겁먹은 채 연 전투는 탄약이 더하는 힘이 정신력만큼 줄고, 그 값은 저장을 거쳐도 같다 */
SW_TEST_CASE( SurvivalHorrorGameModeTest, ShakyAimWeakensTheAmmoBonus )
{
    SurvivalGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope scopedScope( fixture._scope );
    SurvivalHorrorMapLayout   stage = SurvivalGameModeFixture::makeStage();
    SurvivalHorrorInteractionPoint    ammo;
    ammo._item     = CatalogKey<ItemDef>{ hashed_string( "ammo" ) };
    ammo._area     = "hall";
    ammo._position = float2{ 4.5f, 4.0f }; // 첫 누름이 줍는다
    ammo._count    = 3;
    stage._listSpot.push_back( ammo );
    GameObjectManager                manager;
    SurvivalHorrorGameModeComponent* pDirector = SurvivalGameModeFixture::addDirector( manager, stage );
    SW_REQUIRE_NOT_NULL( pDirector );
    constexpr int32 kAmmoStrength = 6;
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *pDirector, "_ammoStrength", kAmmoStrength ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *pDirector, "_ammoItem", CatalogKey<ItemDef>{ hashed_string( "ammo" ) } ) );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );

    SurvivalGameModeFixture::pressUse( manager, *pDirector ); // 탄약
    SurvivalGameModeFixture::pressUse( manager, *pDirector ); // 열쇠
    SurvivalGameModeFixture::walkEast( manager, *pDirector, 2.0f );
    SW_REQUIRE_TRUE( pDirector->getSanityRatio() < 1.0f ); // 목격과 어둠이 정신력을 깎았다
    SurvivalGameModeFixture::pressUse( manager, *pDirector );
    SW_REQUIRE_TRUE( pDirector->isFighting() );
    const int32* const pAim = PropertyTestUtil::findValue<int32>( *pDirector, "_aimStrength" );
    SW_REQUIRE_NOT_NULL( pAim );
    SW_EXPECT_TRUE( 0 < *pAim && *pAim < kAmmoStrength ); // 정신력이 가득이면 6, 흔들릴수록 준다

    Archive written;
    pDirector->writeState( written );
    GameObjectManager                restoredManager;
    SurvivalHorrorGameModeComponent* pRestored = SurvivalGameModeFixture::addDirector( restoredManager, stage );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );
    SW_EXPECT_TRUE( pRestored->isFighting() );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    restoredManager.endPlay();
    manager.endPlay();
}

/** @brief [SurvivalHorrorGameModeTest] 아이템 상자는 물건이 든 채로도 더 받는다 — 여러 묶음을 넣고, 넣을 것이 없으면 모두 꺼낸다. 열쇠는 가방에 남는다 */
SW_TEST_CASE( SurvivalHorrorGameModeTest, ItemBoxHoldsMoreThanOneStack )
{
    SurvivalGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope   scopedScope( fixture._scope );
    SurvivalHorrorMapLayout stage = SurvivalGameModeFixture::makeStage(); // (4,5) 의 열쇠
    // 시작 자리(4,4)에서 가까운 차례로 쓴다: 약초 0.2 m → 상자 0.6 m → 열쇠 1 m
    SurvivalHorrorInteractionPoint herb;
    herb._item     = CatalogKey<ItemDef>{ hashed_string( "herb" ) };
    herb._area     = "hall";
    herb._position = float2{ 4.2f, 4.0f };
    herb._count    = 2;
    stage._listSpot.push_back( herb );
    SurvivalHorrorInteractionPoint box;
    box._type     = SurvivalHorrorInteractionPointType::ItemBox;
    box._area     = "hall";
    box._position = float2{ 3.4f, 4.0f };
    stage._listSpot.push_back( box );
    GameObjectManager                manager;
    SurvivalHorrorGameModeComponent* pDirector = SurvivalGameModeFixture::addDirector( manager, stage );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    const hashed_string herbID( "herb" );
    const hashed_string ammoID( "ammo" );
    // `_bag` 은 `PROPERTY( CustomSave )` 라 개발 구성 칸이다. 배포 칸만 찾는 `PropertyTestUtil::findValue` 에는 없다
    GridInventory* const pBag = &test::ReflectedFieldRead::edit<GridInventory>( *pDirector, "_bag" );

    SurvivalGameModeFixture::pressUse( manager, *pDirector ); // 약초를 줍는다
    SW_REQUIRE_EQUAL( 2, pBag->getItemCount( herbID ) );
    SurvivalGameModeFixture::pressUse( manager, *pDirector ); // 상자에 넣는다
    SW_EXPECT_EQUAL( 0, pBag->getItemCount( herbID ) );

    SW_REQUIRE_EQUAL( 5, pBag->addItem( ammoID, 5 ) );
    SW_REQUIRE_EQUAL( 1, pBag->addItem( hashed_string( "keyRed" ), 1 ) );
    SurvivalGameModeFixture::pressUse( manager, *pDirector ); // 약초가 든 상자에 탄약도 넣는다
    SW_EXPECT_EQUAL( 0, pBag->getItemCount( ammoID ) );
    SW_EXPECT_EQUAL( 0, pBag->getItemCount( herbID ) );
    SW_EXPECT_EQUAL( 1, pBag->getItemCount( hashed_string( "keyRed" ) ) );

    SurvivalGameModeFixture::pressUse( manager, *pDirector ); // 넣을 것이 없으니 모두 꺼낸다
    SW_EXPECT_EQUAL( 5, pBag->getItemCount( ammoID ) );
    SW_EXPECT_EQUAL( 2, pBag->getItemCount( herbID ) );
    manager.endPlay();
}

/** @brief [SurvivalHorrorGameModeTest] 회복은 섞을 수 있는 약초를 먼저 섞고 그 다음에 쓴다 — 약초도 회복 아이템이라 쓰기가 먼저면 섞을 일이 없었다 */
SW_TEST_CASE( SurvivalHorrorGameModeTest, HealMixesHerbsBeforeUsingThem )
{
    SurvivalGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope          scopedScope( fixture._scope );
    SurvivalHorrorMapLayout        stage = SurvivalGameModeFixture::makeStage();
    SurvivalHorrorInteractionPoint herb;
    herb._item     = CatalogKey<ItemDef>{ hashed_string( "herb" ) };
    herb._area     = "hall";
    herb._position = float2{ 4.2f, 4.0f };
    herb._count    = 2;
    stage._listSpot.push_back( herb );
    GameObjectManager                manager;
    SurvivalHorrorGameModeComponent* pDirector = SurvivalGameModeFixture::addDirector( manager, stage );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SurvivalGameModeFixture::pressUse( manager, *pDirector );
    SW_REQUIRE_TRUE( SurvivalHorrorGameModeComponentTestAccess::hurtPlayer( *pDirector, 50.0f, 0.0f ) );

    SurvivalHorrorCommand heal;
    heal._bHealTriggered = SW_TRUE;
    SW_REQUIRE_TRUE( pDirector->submitPlayerInput( heal ) );
    manager.update( GameSeconds{ kSurvivalGameModeStep } );
    SW_EXPECT_EQUAL( 0, SurvivalHorrorGameModeComponentTestAccess::getHeldCount( *pDirector, hashed_string( "herb" ) ) );
    SW_EXPECT_EQUAL( 1, SurvivalHorrorGameModeComponentTestAccess::getHeldCount( *pDirector, hashed_string( "mix" ) ) );
    SW_EXPECT_NEAR( 50.0f, SurvivalHorrorGameModeComponentTestAccess::getHealth( *pDirector ), 0.001f );
    SW_REQUIRE_TRUE( pDirector->submitPlayerInput( heal ) );
    manager.update( GameSeconds{ kSurvivalGameModeStep } );
    SW_EXPECT_EQUAL( 0, SurvivalHorrorGameModeComponentTestAccess::getHeldCount( *pDirector, hashed_string( "mix" ) ) );
    SW_EXPECT_NEAR( 100.0f, SurvivalHorrorGameModeComponentTestAccess::getHealth( *pDirector ), 0.001f );
    manager.endPlay();
}

/** @brief [SurvivalHorrorGameModeTest] 체력이 남아도 정신력이 다하면 진다 */
SW_TEST_CASE( SurvivalHorrorGameModeTest, EmptySanityLosesTheMatch )
{
    SurvivalGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope            scopedScope( fixture._scope );
    GameObjectManager                manager;
    SurvivalHorrorGameModeComponent* pDirector = SurvivalGameModeFixture::addDirector( manager, SurvivalGameModeFixture::makeStage() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_REQUIRE_TRUE( SurvivalHorrorGameModeComponentTestAccess::hurtPlayer( *pDirector, 0.0f, 99.0f ) );
    manager.update( GameSeconds{ kSurvivalGameModeStep } );
    SW_EXPECT_EQUAL( MatchResult::Ongoing, pDirector->getMatchResult() );
    SW_REQUIRE_TRUE( SurvivalHorrorGameModeComponentTestAccess::hurtPlayer( *pDirector, 0.0f, 1.0f ) );
    manager.update( GameSeconds{ kSurvivalGameModeStep } );
    SW_EXPECT_EQUAL( MatchResult::Lose, pDirector->getMatchResult() );
    SW_EXPECT_NEAR( 100.0f, SurvivalHorrorGameModeComponentTestAccess::getHealth( *pDirector ), 0.001f );
    manager.endPlay();
}

/** @brief [SurvivalHorrorGameModeTest] 가방에 다 들어가지 않으면 줍지 않고 자리에 둔다 */
SW_TEST_CASE( SurvivalHorrorGameModeTest, PickupThatDoesNotFitStaysOnTheSpot )
{
    SurvivalGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope scopedScope( fixture._scope );
    SurvivalHorrorMapLayout   stage = SurvivalGameModeFixture::makeStage();
    stage._listSpot[0]._item    = CatalogKey<ItemDef>{ hashed_string( "herb" ) };
    stage._listSpot[0]._count   = 20; // 두 개씩 겹치는 약초 20 개는 열 칸인데 가방은 4 x 2 다
    GameObjectManager                manager;
    SurvivalHorrorGameModeComponent* pDirector = SurvivalGameModeFixture::addDirector( manager, stage );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );

    SurvivalGameModeFixture::pressUse( manager, *pDirector );
    SW_EXPECT_EQUAL( 0, pDirector->getItemCount() );
    SW_EXPECT_FALSE( pDirector->isSpotUsed( 0 ) );
    manager.endPlay();
}

SW_TEST_FILE_END()
