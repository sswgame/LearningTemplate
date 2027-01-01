// CharacterSpawnerTest — 캐릭터 카탈로그의 항목 하나로 몸을 세우고, 굴린 크기 · 장비가 그 개체의 것으로 남는다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/NavPath.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterIdentityComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterSpawner.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabaseTestAccess.h"

SW_TEST_FILE_BEGIN( TestCharacterSpawner )

using namespace sw;

namespace
{
    /** @brief 몸 프리팹 · 전리품 표를 임시 도메인에 쓰고, 그것을 가리키는 카탈로그를 읽습니다. */
    struct CharacterSpawnerFixture
    {
        static constexpr float32     kFrame       = 1.0f / 60.0f;
        static constexpr float32     kNear        = 1.0e-4f;
        static constexpr float32     kBodyRadius  = 0.3f; ///< 프리팹의 캡슐 반지름(m)
        static constexpr float32     kAgentRadius = 0.2f; ///< 프리팹의 군중 반지름(m)
        static constexpr uint32      kSeedCount   = 32;   ///< 두 모자가 모두 나오기에 넉넉한 개체 수
        static constexpr const utf8* kBodyFile    = "body.prefab.xml";
        static constexpr const utf8* kLootFile    = "hats.loot.xml";

        CharacterSpawnerFixture()
        {
            SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( kBodyFile ),
                                                  R"(<Prefab formatVersion="0" name="Body"><GameObject _schemaVersion="0" _name="Body" _bActive="true"><_listComponent>)"
                                                  R"(<CharacterControllerComponent _localID="7101" _radius="0.3" _halfHeight="0.5"/>)"
                                                  R"(<NavMeshAgentComponent _localID="7102" _agentType="Humanoid" _radius="0.2"/>)"
                                                  R"(<CharacterEquipmentComponent _localID="7103"/>)"
                                                  R"(</_listComponent></GameObject></Prefab>)" )
                                 .has_value() );
            SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( kLootFile ),
                                                  R"(<LootCatalog><Table id="hats"><Entry item="helm"/><Entry item="hood"/></Table></LootCatalog>)" )
                                 .has_value() );
        }

        /** @brief `<Character id="guard">` 하나를 든 카탈로그 글입니다. @p pChildren 은 항목 안에 더할 원소입니다. */
        [[nodiscard]] static string makeCatalogText( const utf8* pMinScale, const utf8* pMaxScale, const utf8* pChildren )
        {
            const string bodyID = test::ScopedScratchDomain::makeID( kBodyFile ).str();
            const string lootID = test::ScopedScratchDomain::makeID( kLootFile ).str();

            StringBuilder<constant::buffer::kMax1024> text;
            text.appendFormat( R"(<CharacterCatalog loot="%#"><Character id="guard" body="%#"><Scale min="%#" max="%#"/>%#</Character></CharacterCatalog>)", lootID.c_str(), bodyID.c_str(), pMinScale,
                               pMaxScale, pChildren );
            return string( text.view() );
        }
        [[nodiscard]] static bool readCatalog( CharacterCatalog& outCatalog, const utf8* pMinScale, const utf8* pMaxScale, const utf8* pChildren )
        {
            return outCatalog.loadFromDetachedText( makeCatalogText( pMinScale, pMaxScale, pChildren ), "test" );
        }
        /** @brief 카탈로그 글을 도메인에 `guard.characters.xml` 로 씁니다. */
        [[nodiscard]] bool writeCatalog( const string& text ) const { return FileUtil::writeFile( _domain.makeDiskPath( "guard.characters.xml" ), text ).has_value(); }

    private:
        test::ScopedScratchDomain _domain{};
    };

    /** @brief 장비를 입을 수 있는 씬입니다(아이템 · 칸 카탈로그와 열린 월드). */
    struct CharacterWorldFixture
    {
        CharacterWorldFixture()
        {
            SW_REQUIRE_TRUE( _items.loadFromDetachedText( R"(<ItemCatalog>
                <Item id="helm" category="Armor" slot="Head" maxStack="1" weight="1"/>
                <Item id="hood" category="Armor" slot="Head" maxStack="1" weight="1"/>
                <Item id="sword" category="Armor" slot="MainHand" maxStack="1" weight="1"/>
            </ItemCatalog>)",
                                                          "test" ) );
            SW_REQUIRE_TRUE( _database.loadSectionFromDetachedText( R"(<SlotCatalog><Slot name="Head"/><Slot name="MainHand"/></SlotCatalog>)", "test" ) );
            SW_REQUIRE_TRUE( AppearanceDatabaseTestAccess::finishLoad( _database, _items ) );
            SW_REQUIRE_TRUE( _scope.registerBorrowed( &_database ) );
            SceneSubsystem& sceneManager = _scope.emplaceSubsystem<SceneSubsystem>();
            SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
            _scopedGame.emplace( _scope );
            Scene* const pScene = sceneManager.createEmptyActiveScene( "scenes/characterspawner.scene" );
            SW_REQUIRE_NOT_NULL( pScene );
            _pManager = pScene->getObjectManager();
            if ( _pManager->hasBegunPlay() == false )
                _pManager->beginPlay();
        }
        ~CharacterWorldFixture()
        {
            if ( _pManager != nullptr )
                _pManager->endPlay();
        }
        CharacterWorldFixture( const CharacterWorldFixture& )            = delete;
        CharacterWorldFixture& operator=( const CharacterWorldFixture& ) = delete;

        GameObjectManager& manager() { return *_pManager; }
        void               update() { _pManager->update( GameSeconds{ CharacterSpawnerFixture::kFrame } ); }

        /** @brief @p character 가 칸 @p pSlot 에 입은 아이템입니다. 입지 않았으면 빈 이름입니다. */
        [[nodiscard]] static hashed_string findWorn( const GameObject& character, const utf8* pSlot )
        {
            const CharacterEquipmentComponent* const pEquipment = character.getComponent<CharacterEquipmentComponent>();
            if ( pEquipment == nullptr || pEquipment->isStarted() == false )
                return hashed_string{};
            const InventorySlot* const pWorn = pEquipment->requireEquipment().findEquipped( hashed_string( pSlot ) );
            return pWorn != nullptr ? pWorn->_itemID : hashed_string{};
        }
        /** @brief @p source 를 세이브(`GameStateSnapshot`)처럼 오브젝트 상태와 코덱 상태로 떠 새 오브젝트에 되살립니다. 장비는 코덱 상태에만 실린다. 되살린 것은 다음 `update` 에서 시작합니다. 뜨거나 읽지 못하면 nullptr 입니다. */
        [[nodiscard]] GameObject* copyBySave( const GameObject& source )
        {
            vector<uint8> objectBytes;
            vector<uint8> componentBytes;
            const bool    bObjectSaved    = ObjectStateSerializer::save( &source, objectBytes, ObjectSaveParams{ SerializePurpose::SaveGame } );
            const bool    bComponentSaved = ComponentStateCodec::captureObject( source, componentBytes );
            if ( bObjectSaved == false || bComponentSaved == false )
                return nullptr;
            GameObject* const pRestored = _pManager->createGameObject( hashed_string( "Restored" ) );
            if ( ObjectStateSerializer::load( pRestored, objectBytes.data(), objectBytes.size(), ObjectLoadContext{ SerializePurpose::SaveGame } ) == 0 )
                return nullptr;
            ComponentStateCodec::restoreObject( *pRestored, componentBytes );
            return pRestored;
        }

    private:
        ItemCatalog                      _items{};
        AppearanceDatabase               _database{};
        SubsystemCollection              _scope{};
        optional<game::ScopedGameScope>  _scopedGame{};
        GameObjectManager*               _pManager{ nullptr };
    };
} // namespace

/** @brief [CharacterSpawnerTest] 같은 씨앗은 같은 크기 · 장비를, 다른 씨앗은 범위 안의 다른 개체를 낸다 */
SW_TEST_CASE( CharacterSpawnerTest, SameSeedRollsTheSameIndividual )
{
    using Fixture = CharacterSpawnerFixture;
    const Fixture    fixture;
    CharacterCatalog catalog;
    SW_REQUIRE_TRUE( Fixture::readCatalog( catalog, "0.9", "1.2", R"(<Equipment slot="Head" loot="hats"/><Equipment slot="MainHand" item="sword"/>)" ) );
    const CharacterDef* const pDef = catalog.find( hashed_string( "guard" ) );
    SW_REQUIRE_NOT_NULL( pDef );

    uint32  helmCount     = 0;
    float32 smallestScale = pDef->_scale._max;
    float32 largestScale  = pDef->_scale._min;
    for ( uint32 seed = 1; seed <= Fixture::kSeedCount; ++seed )
    {
        const optional<CharacterRoll> first  = CharacterRoll::tryMake( catalog, *pDef, seed );
        const optional<CharacterRoll> second = CharacterRoll::tryMake( catalog, *pDef, seed );
        SW_REQUIRE_TRUE( first.has_value() && second.has_value() );
        SW_REQUIRE_TRUE( first->_listEquipment.size() == 2 && second->_listEquipment.size() == 2 );
        const float32 scale = first->_identity._scale;
        SW_EXPECT_TRUE( scale == second->_identity._scale );
        SW_EXPECT_TRUE( first->_listEquipment[0]._item == second->_listEquipment[0]._item );
        SW_EXPECT_TRUE( first->_listEquipment[1]._item.key() == hashed_string( "sword" ) );
        SW_EXPECT_TRUE( pDef->_scale._min <= scale && scale <= pDef->_scale._max );
        smallestScale = MathUtil::min( smallestScale, scale );
        largestScale  = MathUtil::max( largestScale, scale );
        if ( first->_listEquipment[0]._item.key() == hashed_string( "helm" ) )
            ++helmCount;
    }
    SW_EXPECT_TRUE( smallestScale < largestScale );
    SW_EXPECT_TRUE( 0 < helmCount && helmCount < Fixture::kSeedCount ); // 두 모자가 모두 나왔다
}

/** @brief [CharacterSpawnerTest] 항목 하나로 몸이 서고, 굴린 크기 · 장비가 세이브를 왕복한다 — 크기를 다시 곱하거나 장비를 다시 굴리지 않는다 */
SW_TEST_CASE( CharacterSpawnerTest, IndividualSurvivesSaveAndLoad )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavmeshNoSurface" ); // 에이전트만 있고 내비 표면은 없는 씬이다
    using Fixture = CharacterSpawnerFixture;
    constexpr uint32 kSeed = 7;
    const Fixture    fixture;
    CharacterCatalog catalog;
    SW_REQUIRE_TRUE( Fixture::readCatalog( catalog, "0.9", "1.2", R"(<Equipment slot="Head" loot="hats"/>)" ) );
    CharacterWorldFixture world;

    const float3      position{ 3.0f, 0.0f, -2.0f };
    GameObject* const pGuard = CharacterSpawner::spawn( world.manager(), catalog, CatalogKey<CharacterDef>{ hashed_string( "guard" ) }, position, kSeed );
    SW_REQUIRE_NOT_NULL( pGuard );
    SW_EXPECT_TRUE( pGuard->getPrimarySceneComponent()->getWorldPosition() == position );
    world.update();
    const hashed_string hat = CharacterWorldFixture::findWorn( *pGuard, "Head" );
    SW_REQUIRE_TRUE( hat == hashed_string( "helm" ) || hat == hashed_string( "hood" ) );
    const CharacterIdentityComponent* const pIdentity = pGuard->getComponent<CharacterIdentityComponent>();
    SW_REQUIRE_NOT_NULL( pIdentity );
    SW_EXPECT_TRUE( pIdentity->getPendingEquipment().empty() );
    const float32 scale = pIdentity->getIdentity()._scale;
    SW_EXPECT_NEAR( scale, pGuard->getPrimarySceneComponent()->getLocalScale()._x, Fixture::kNear );

    const GameObject* const pRestored = world.copyBySave( *pGuard );
    SW_REQUIRE_NOT_NULL( pRestored );
    world.update();

    const CharacterIdentityComponent* const pLoaded = pRestored->getComponent<CharacterIdentityComponent>();
    SW_REQUIRE_NOT_NULL( pLoaded );
    SW_EXPECT_TRUE( pLoaded->getIdentity()._characterID.key() == hashed_string( "guard" ) );
    SW_EXPECT_EQUAL( kSeed, pLoaded->getIdentity()._seed );
    SW_EXPECT_TRUE( pLoaded->getIdentity()._scale == scale );
    SW_EXPECT_NEAR( scale, pRestored->getPrimarySceneComponent()->getLocalScale()._x, Fixture::kNear );
    SW_EXPECT_TRUE( CharacterWorldFixture::findWorn( *pRestored, "Head" ) == hat );
}

/** @brief [CharacterSpawnerTest] 배율 1.5 인 개체는 물리 캡슐과 군중 반지름이 함께 1.5 배다 */
SW_TEST_CASE( CharacterSpawnerTest, ScaleReachesTheCapsuleAndTheCrowd )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavmeshNoSurface" ); // 에이전트만 있고 내비 표면은 없는 씬이다
    using Fixture = CharacterSpawnerFixture;
    constexpr float32 kScale = 1.5f;
    const Fixture     fixture;
    CharacterCatalog  catalog;
    SW_REQUIRE_TRUE( Fixture::readCatalog( catalog, "1.5", "1.5", "" ) );
    CharacterWorldFixture world;
    GameObject* const     pGuard = CharacterSpawner::spawn( world.manager(), catalog, CatalogKey<CharacterDef>{ hashed_string( "guard" ) }, float3{}, 1 );
    SW_REQUIRE_NOT_NULL( pGuard );
    world.update();

    const CharacterControllerComponent* const pBody  = pGuard->getComponent<CharacterControllerComponent>();
    const NavMeshAgentComponent* const        pAgent = pGuard->getComponent<NavMeshAgentComponent>();
    SW_REQUIRE_TRUE( pBody != nullptr && pAgent != nullptr );
    SW_EXPECT_NEAR( Fixture::kBodyRadius * kScale, pBody->getScaledCapsule()._radius, Fixture::kNear );
    const NavAgentTypeDef     type{};
    const NavCrowdAgentParams params = pAgent->makeCrowdParams( type );
    SW_EXPECT_NEAR( Fixture::kAgentRadius * kScale, params._radius, Fixture::kNear );
    SW_EXPECT_NEAR( type._height * kScale, params._height, Fixture::kNear );
}

/** @brief [CharacterSpawnerTest] 행동 `character.spawn` 은 대상 자리에 카탈로그의 캐릭터를 세운다 — 데이터만으로 스폰한다 */
SW_TEST_CASE( CharacterSpawnerTest, ActionSpawnsAtTheTarget )
{
    using Fixture = CharacterSpawnerFixture;
    const Fixture fixture;
    SW_REQUIRE_TRUE( fixture.writeCatalog( Fixture::makeCatalogText( "1", "1", "" ) ) );
    CharacterWorldFixture world;
    GameObject* const     pMarker = world.manager().createGameObject( hashed_string( "Marker" ) );
    const float3          position{ 4.0f, 1.0f, 2.0f };
    pMarker->addComponent<SceneComponent>()->setWorldPosition( position );

    StringBuilder<constant::buffer::kMax256> text;
    text.appendFormat( "character.spawn(catalog=%#, character=guard)", test::ScopedScratchDomain::makeID( "guard.characters.xml" ).str().c_str() );
    GameActionCall call;
    SW_REQUIRE_TRUE( GameActionCall::compileText( text.view(), "test", call ) );
    ActionContext context;
    GameplayAuthorityInfo::setActionTarget( context._world, pMarker );
    SW_REQUIRE_TRUE( call.invoke( context ) == ActionResult::Succeeded );
    const auto& listIdentity = world.manager().getComponentRegistry().getAll<CharacterIdentityComponent>();
    SW_REQUIRE_TRUE( listIdentity.size() == 1 );
    SW_EXPECT_TRUE( listIdentity[0]->getOwner().getPrimarySceneComponent()->getWorldPosition() == position );
}

/** @brief [CharacterCatalogTest] 가장 큰 개체가 구운 내비메시의 반지름(Humanoid 0.4 m)을 넘으면 카탈로그를 읽지 못한다 */
SW_TEST_CASE( CharacterCatalogTest, TooLargeForTheNavMeshIsRefused )
{
    using Fixture = CharacterSpawnerFixture;
    const Fixture    fixture;
    CharacterCatalog catalog;
    SW_EXPECT_LOG( "CharacterCatalog.TooLargeForNavMesh" );
    SW_EXPECT_FALSE( Fixture::readCatalog( catalog, "1", "2.5", "" ) );
}

/** @brief [CharacterCatalogTest] 장비 줄은 item 과 loot 중 하나만 적고, 있는 표를 굴리며, 칸을 두 번 쓰지 않는다 */
SW_TEST_CASE( CharacterCatalogTest, BrokenEquipmentRowsAreRefused )
{
    using Fixture = CharacterSpawnerFixture;
    const Fixture fixture;
    struct Row
    {
        const utf8* _pEquipment;
        const utf8* _pErrorID;
    };
    constexpr Row kArrRow[] = {
        { R"(<Equipment slot="Head" item="helm" loot="hats"/>)", "CharacterCatalog.EquipmentSource" },
        { R"(<Equipment slot="Head"/>)", "CharacterCatalog.EquipmentSource" },
        { R"(<Equipment slot="Head" loot="boots"/>)", "CharacterCatalog.UnknownLootTable" },
        { R"(<Equipment slot="Head" item="helm"/><Equipment slot="Head" item="hood"/>)", "CharacterCatalog.DuplicateSlot" },
    };
    for ( const Row& row : kArrRow )
    {
        CharacterCatalog catalog;
        SW_EXPECT_LOG( row._pErrorID );
        SW_EXPECT_FALSE( Fixture::readCatalog( catalog, "1", "1", row._pEquipment ) );
    }
}

SW_TEST_FILE_END()
