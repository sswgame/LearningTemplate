// CharacterSpawnerTest — 캐릭터 카탈로그의 항목 하나로 몸을 세우고, 굴린 크기 · 장비가 그 개체의 것으로 남는다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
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
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterIdentityComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterLookState.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterSpawner.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamingRosterComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectedMethod.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Character/ScopedCharacterCatalog.h"

SW_TEST_FILE_BEGIN( TestCharacterSpawner )

using namespace sw;

namespace
{
    /** @brief 몸 프리팹 · 전리품 표를 임시 도메인에 쓰고, 그것을 가리키는 카탈로그를 냅니다. */
    struct CharacterSpawnerFixture
    {
        static constexpr float32     kFrame          = 1.0f / 60.0f;
        static constexpr float32     kNear           = 1.0e-4f;
        static constexpr float32     kBodyRadius     = 0.3f; ///< 프리팹의 캡슐 반지름(m)
        static constexpr float32     kAgentRadius    = 0.2f; ///< 프리팹의 군중 반지름(m)
        static constexpr uint32      kSeedCount      = 32;   ///< 두 모자가 모두 나오기에 넉넉한 개체 수
        static constexpr const utf8* kLootFile       = "hats.loot.xml";
        static constexpr const utf8* kBodyComponents = R"(<CharacterControllerComponent _localID="7101" _radius="0.3" _halfHeight="0.5"/>)"
                                                       R"(<NavMeshAgentComponent _localID="7102" _agentType="Humanoid" _radius="0.2"/>)"
                                                       R"(<CharacterEquipmentComponent _localID="7103"/>)"
                                                       R"(<TameableComponent _localID="7104"/>)";

        CharacterSpawnerFixture()
            : _files{ "guard_body.prefab.xml", kBodyComponents }
        {
            _files.writeFile( kLootFile, R"(<LootCatalog><Table id="hats"><Entry item="helm"/><Entry item="hood"/></Table></LootCatalog>)" );
        }

        /** @brief 크기 범위가 있는 `<Character>` 하나입니다. @p pChildren 은 항목 안에 더할 원소입니다. */
        [[nodiscard]] string makeCharacter( const utf8* pID, const utf8* pMinScale, const utf8* pMaxScale, const utf8* pChildren ) const
        {
            StringBuilder<constant::buffer::kMax1024> children;
            children.appendFormat( R"(<Scale min="%#" max="%#"/>%#)", pMinScale, pMaxScale, pChildren );
            return _files.makeCharacter( pID, children.view() );
        }
        /** @brief "guard" 하나를 든 카탈로그 글을 파일 없이 읽습니다(거절 케이스). */
        [[nodiscard]] bool readGuard( CharacterCatalog& outCatalog, const utf8* pMinScale, const utf8* pMaxScale, const utf8* pChildren ) const
        {
            return outCatalog.loadFromDetachedText( test::ScopedCharacterCatalog::makeText( makeCharacter( "guard", pMinScale, pMaxScale, pChildren ), kLootFile ), "test" );
        }
        /** @brief @p characters 를 든 카탈로그를 @p pFile 로 씁니다. */
        [[nodiscard]] AssetRef<CharacterCatalog> write( const utf8* pFile, const string& characters ) const { return _files.write( pFile, test::ScopedCharacterCatalog::makeText( characters, kLootFile ) ); }

    private:
        test::ScopedCharacterCatalog _files;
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

        /** @brief 살아 있는 캐릭터 @p pID 의 몸입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] GameObject* findCharacter( const utf8* pID ) const
        {
            for ( CharacterIdentityComponent* const pIdentity : _pManager->getComponentRegistry().getAll<CharacterIdentityComponent>() )
            {
                const bool bMatches = pIdentity->getIdentity()._characterID.key() == hashed_string( pID );
                if ( bMatches && pIdentity->getOwner().isDestroyed() == false )
                    return &pIdentity->getOwner();
            }
            return nullptr;
        }

    private:
        ItemCatalog                      _items{};
        AppearanceDatabase               _database{};
        SubsystemCollection              _scope{};
        optional<game::ScopedGameScope>  _scopedGame{};
        GameObjectManager*               _pManager{ nullptr };
    };

    /** @brief 몸을 바꿔도 이어져야 하는 개체의 값(크기 · 모자)입니다. 크기는 비트까지 같아야 한다. */
    struct Individual
    {
        hashed_string _hat{};
        float32       _scale{ 0.0f };

        explicit Individual( const GameObject& body )
            : _hat{ CharacterWorldFixture::findWorn( body, "Head" ) }
            , _scale{ body.getComponent<CharacterIdentityComponent>()->getIdentity()._scale }
        {
        }
        /** @brief @p body 가 같은 개체이고 루트에도 그 배율이 걸렸으면 true 입니다. */
        [[nodiscard]] bool isWornBy( const GameObject& body ) const
        {
            const Individual other{ body };
            const float32    rootScale = body.getPrimarySceneComponent()->getLocalScale()._x;
            return other._hat == _hat && other._scale == _scale && MathUtil::abs( rootScale - _scale ) < CharacterSpawnerFixture::kNear;
        }
    };

    /** @brief "guard" 를 영입할 수 있는 편성과 그 몸을 세웁니다. 디렉터(`ArenaGameModeComponent`)가 하는 일 가운데 편성에 닿는 것만이다. */
    struct PartyGuardFixture
    {
        CharacterWorldFixture      _world{};
        AssetRef<CharacterCatalog> _catalog{};
        hashed_string              _id{ "guard" };

        PartyGuardFixture( const CharacterSpawnerFixture& files, const utf8* pFile )
            : _catalog{ files.write( pFile, files.makeCharacter( "guard", "0.9", "1.2", R"(<Equipment slot="Head" loot="hats"/><Recruit type="Companion"/>)" ) ) }
        {
        }
        [[nodiscard]] PartyComponent* addParty( const utf8* pName )
        {
            PartyComponent* const pParty                                                = _world.manager().createGameObject( hashed_string( pName ) )->addComponent<PartyComponent>();
            ReflectedFieldRead::edit<AssetRef<CharacterCatalog>>( *pParty, "_catalog" ) = _catalog;
            return pParty;
        }
        /** @brief 일원의 몸을 세워 기록을 입힙니다. 몸은 다음 `update` 에서 시작합니다. */
        [[nodiscard]] GameObject* spawnBody( const PartyComponent& party )
        {
            GameObject* const pBody = PrefabCache::spawnInScene( _world.manager(), _catalog.load()->find( _id )->_body.path(), SpawnLifetime::Derived, "Ally" );
            if ( pBody != nullptr )
                party.restoreBody( _id, *pBody );
            return pBody;
        }
        /** @brief @p from 의 지금 편성을 저장해 @p to 에 불러옵니다. */
        [[nodiscard]] static bool copyBySave( PartyComponent& from, PartyComponent& to )
        {
            Archive written;
            from.writeState( written );
            Archive reading( written.getData(), written.getSize() );
            return to.readState( reading );
        }
    };
} // namespace

/** @brief [CharacterSpawnerTest] 같은 씨앗은 같은 크기 · 장비를, 다른 씨앗은 범위 안의 다른 개체를 낸다 */
SW_TEST_CASE( CharacterSpawnerTest, SameSeedRollsTheSameIndividual )
{
    using Fixture = CharacterSpawnerFixture;
    const Fixture                          fixture;
    const AssetRef<CharacterCatalog>       catalog  = fixture.write( "same_seed.characters.xml", fixture.makeCharacter( "guard", "0.9", "1.2", R"(<Equipment slot="Head" loot="hats"/><Equipment slot="MainHand" item="sword"/>)" ) );
    const SharedAssetRef<CharacterCatalog> pCatalog = catalog.load();
    SW_REQUIRE_TRUE( pCatalog != nullptr );
    const CatalogKey<CharacterDef> guard{ hashed_string( "guard" ) };
    const CharacterDef* const      pDef = pCatalog->find( guard );
    SW_REQUIRE_NOT_NULL( pDef );

    uint32  helmCount     = 0;
    float32 smallestScale = pDef->_scale._max;
    float32 largestScale  = pDef->_scale._min;
    for ( uint32 seed = 1; seed <= Fixture::kSeedCount; ++seed )
    {
        const optional<CharacterRecord> first  = CharacterRecord::tryRoll( catalog, guard, seed );
        const optional<CharacterRecord> second = CharacterRecord::tryRoll( catalog, guard, seed );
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
    const Fixture                    fixture;
    const AssetRef<CharacterCatalog> catalog = fixture.write( "saved_guard.characters.xml", fixture.makeCharacter( "guard", "0.9", "1.2", R"(<Equipment slot="Head" loot="hats"/>)" ) );
    CharacterWorldFixture            world;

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

/** @brief [CharacterSpawnerTest] 결함: 길든 생물이 진화 · 보관 · 저장 · 소환을 지나면 굴린 크기와 장비를 잃었다 — 몸을 다시 세워도 같은 개체다 */
SW_TEST_CASE( CharacterSpawnerTest, TamedCreatureKeepsSizeAndEquipment )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavmeshNoSurface" ); // 에이전트만 있고 내비 표면은 없는 씬이다
    using Fixture = CharacterSpawnerFixture;
    const Fixture fixture;
    string        characters = fixture.makeCharacter( "guard", "0.9", "1.2",
                                                      R"(<Equipment slot="Head" loot="hats"/><Tame controllerPrefab="common/prefabs/taming/tamed_controller.prefab.xml" food="taming_meat"><Evolve to="captain" friendship="60"/></Tame>)" );
    characters += fixture.makeCharacter( "captain", "1", "1", R"(<Tame controllerPrefab="common/prefabs/taming/tamed_controller.prefab.xml" food="taming_meat"/>)" );
    const AssetRef<CharacterCatalog> catalog = fixture.write( "tamed_guard.characters.xml", characters );

    CharacterWorldFixture        world;
    GameObject* const            pOwner  = world.manager().createGameObject( hashed_string( "Owner" ) );
    TamingRosterComponent* const pRoster = pOwner->addComponent<TamingRosterComponent>();
    pOwner->addComponent<SceneComponent>(); // 소환은 주인 곁에 세운다
    GameObject* const pGuard = CharacterSpawner::spawn( world.manager(), catalog, CatalogKey<CharacterDef>{ hashed_string( "guard" ) }, float3{}, 7 );
    SW_REQUIRE_NOT_NULL( pGuard );
    world.update();
    const Individual guard{ *pGuard };
    SW_REQUIRE_TRUE( guard._scale != 1.0f && guard._hat.empty() == false );

    TamedCreatureRecord tamed;
    tamed._loyalty = 60; // 저절로 진화한다
    ReflectedMethod<void( const GameObjectHandle&, const TamedCreatureRecord& )>::call( *pGuard->getComponent<TameableComponent>(), "restoreTamed", pOwner->getHandle(), tamed );
    world.update();
    world.update();
    GameObject* const pEvolved = world.findCharacter( "captain" );
    SW_REQUIRE_NOT_NULL( pEvolved );
    SW_EXPECT_NULL( world.findCharacter( "guard" ) );
    SW_EXPECT_TRUE( guard.isWornBy( *pEvolved ) );

    SW_REQUIRE_TRUE( pRoster->store( *pEvolved ) );
    world.update();
    SW_EXPECT_NULL( world.findCharacter( "captain" ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ObjectStateSerializer::save( pOwner, bytes, ObjectSaveParams{ SerializePurpose::SaveGame } ) );
    GameObject* const pRestored = world.manager().createGameObject( hashed_string( "Restored" ) );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pRestored, bytes.data(), bytes.size(), ObjectLoadContext{ SerializePurpose::SaveGame } ) != 0 );
    world.update();
    TamingRosterComponent* const pRestoredRoster = pRestored->getComponent<TamingRosterComponent>();
    SW_REQUIRE_TRUE( pRestoredRoster != nullptr && pRestoredRoster->getStoredCount() == 1 );
    SW_REQUIRE_TRUE( pRestoredRoster->summon( 0 ) );
    world.update();
    const GameObject* const pSummoned = world.findCharacter( "captain" );
    SW_REQUIRE_NOT_NULL( pSummoned );
    SW_EXPECT_TRUE( guard.isWornBy( *pSummoned ) );
}

/** @brief [CharacterSpawnerTest] 결함: 편성의 일원은 늘 같은 크기에 장비가 없었다 — 영입할 때 굴린 크기 · 장비가 몸을 걷고, 저장하고, 다시 세운 뒤에도 같다 */
SW_TEST_CASE( CharacterSpawnerTest, PartyMemberKeepsSizeAndEquipment )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavmeshNoSurface" ); // 에이전트만 있고 내비 표면은 없는 씬이다
    const CharacterSpawnerFixture files;
    PartyGuardFixture             party{ files, "party_guard.characters.xml" };
    PartyComponent* const         pParty  = party.addParty( "Player" );
    PartyComponent* const         pLoaded = party.addParty( "LoadedPlayer" );
    party._world.update();
    SW_REQUIRE_TRUE( pParty->recruit( party._id ) == PartyResult::Joined );
    GameObject* const pFirst = party.spawnBody( *pParty );
    SW_REQUIRE_NOT_NULL( pFirst );
    party._world.update();
    const Individual member{ *pFirst };
    SW_REQUIRE_TRUE( member._scale != 1.0f && member._hat.empty() == false );
    SW_EXPECT_TRUE( member.isWornBy( *pFirst ) );

    pParty->storeBody( party._id, *pFirst );
    party._world.manager().destroyGameObject( pFirst );
    SW_REQUIRE_TRUE( PartyGuardFixture::copyBySave( *pParty, *pLoaded ) );
    const GameObject* const pSecond = party.spawnBody( *pLoaded );
    SW_REQUIRE_NOT_NULL( pSecond );
    party._world.update();
    SW_EXPECT_TRUE( member.isWornBy( *pSecond ) );
}

/** @brief [CharacterSpawnerTest] 결함: 일원의 몸을 세우고 시작하기 전에 저장하면 굴린 장비를 잃었다 — 시작 앞뒤 어느 때 저장해도 같은 장비를 한 벌만 입는다 */
SW_TEST_CASE( CharacterSpawnerTest, PartyMemberKeepsEquipmentWheneverSaved )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavmeshNoSurface" ); // 에이전트만 있고 내비 표면은 없는 씬이다
    const CharacterSpawnerFixture files;
    PartyGuardFixture             party{ files, "party_guard_any_time.characters.xml" };
    PartyComponent* const         pParty       = party.addParty( "Player" );
    PartyComponent* const         pSavedBefore = party.addParty( "SavedBeforeStart" );
    PartyComponent* const         pSavedAfter  = party.addParty( "SavedAfterStart" );
    party._world.update();
    SW_REQUIRE_TRUE( pParty->recruit( party._id ) == PartyResult::Joined );
    GameObject* const pBody = party.spawnBody( *pParty );
    SW_REQUIRE_NOT_NULL( pBody );
    vector<uint8> equipmentBytes;
    SW_REQUIRE_TRUE( StateIO::writeBytes( *pBody->getComponent<CharacterEquipmentComponent>(), equipmentBytes ) );
    SW_REQUIRE_TRUE( equipmentBytes.empty() ); // 시작 전의 몸은 장비 상태를 싣지 않는다 — 편성의 기록만 굴린 장비를 안다
    SW_REQUIRE_TRUE( PartyGuardFixture::copyBySave( *pParty, *pSavedBefore ) );

    party._world.update();
    const Individual member{ *pBody };
    SW_REQUIRE_TRUE( member._hat.empty() == false );
    SW_REQUIRE_TRUE( PartyGuardFixture::copyBySave( *pParty, *pSavedAfter ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( *pBody->getComponent<CharacterEquipmentComponent>(), equipmentBytes ) );

    const GameObject* const pBefore = party.spawnBody( *pSavedBefore );
    GameObject* const       pAfter  = party.spawnBody( *pSavedAfter );
    SW_REQUIRE_TRUE( pBefore != nullptr && pAfter != nullptr );
    CharacterEquipmentComponent* const pAfterEquipment = pAfter->getComponent<CharacterEquipmentComponent>();
    ComponentStateCodec::restoreComponent( *pAfterEquipment, std::move( equipmentBytes ) ); // 매니저가 짝 열쇠로 입히는 몸의 상태다
    party._world.update();
    SW_EXPECT_TRUE( member.isWornBy( *pBefore ) );
    SW_EXPECT_TRUE( member.isWornBy( *pAfter ) );
    SW_EXPECT_EQUAL( 0, pAfterEquipment->countItem( member._hat ) ); // 굴린 것을 또 입으면 벗은 한 벌이 가방에 남는다
}

/** @brief [CharacterSpawnerTest] 스폰한 캐릭터를 시작하기 전에 저장해도 굴린 크기 · 장비가 남는다 */
SW_TEST_CASE( CharacterSpawnerTest, IndividualSavedBeforeItStartsKeepsItsRoll )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavmeshNoSurface" ); // 에이전트만 있고 내비 표면은 없는 씬이다
    const CharacterSpawnerFixture    fixture;
    const AssetRef<CharacterCatalog> catalog = fixture.write( "unstarted_guard.characters.xml", fixture.makeCharacter( "guard", "0.9", "1.2", R"(<Equipment slot="Head" loot="hats"/>)" ) );
    CharacterWorldFixture            world;
    GameObject* const                pGuard = CharacterSpawner::spawn( world.manager(), catalog, CatalogKey<CharacterDef>{ hashed_string( "guard" ) }, float3{}, 7 );
    SW_REQUIRE_NOT_NULL( pGuard );
    const GameObject* const pRestored = world.copyBySave( *pGuard );
    SW_REQUIRE_NOT_NULL( pRestored );
    world.update();
    const Individual guard{ *pGuard };
    SW_REQUIRE_TRUE( guard._hat.empty() == false );
    SW_EXPECT_TRUE( guard.isWornBy( *pRestored ) );
}

/** @brief [CharacterSpawnerTest] 결함: 접속한 클라이언트의 몸은 서버가 굴린 크기 · 장비를 받지 못했다 — 모습의 바이트만으로 같은 개체를 세우고, 벗은 것도 따라간다 */
SW_TEST_CASE( CharacterSpawnerTest, ReplicatedLookShowsTheSameIndividual )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavmeshNoSurface" ); // 에이전트만 있고 내비 표면은 없는 씬이다
    using Fixture = CharacterSpawnerFixture;
    const Fixture                    fixture;
    const AssetRef<CharacterCatalog> catalog =
        fixture.write( "look_guard.characters.xml", fixture.makeCharacter( "guard", "0.9", "1.2", R"(<Equipment slot="Head" loot="hats"/><Equipment slot="MainHand" item="sword"/>)" ) );
    CharacterWorldFixture          world;
    const CatalogKey<CharacterDef> guardID{ hashed_string( "guard" ) };
    const GameObject* const        pServer = CharacterSpawner::spawn( world.manager(), catalog, guardID, float3{}, 7 );
    SW_REQUIRE_NOT_NULL( pServer );
    world.update();
    const Individual guard{ *pServer };

    BitWriter writer;
    SW_REQUIRE_TRUE( LayoutSerializer::write( CharacterLookState::capture( *pServer ), writer ) );
    const vector<uint8> bytes = writer.releaseBytes();
    CharacterLookState  look;
    SW_REQUIRE_TRUE( LayoutSerializer::read( bytes.data(), static_cast<int32>( bytes.size() ), look ) == LayoutReadResult::Ok );
    SW_EXPECT_EQUAL( size_t{ 2 }, look._listWorn.size() );

    GameObject* const pCopy = look.makeRecord( catalog, guardID ).spawn( world.manager(), float3{}, SpawnLifetime::Derived, "Copy" );
    SW_REQUIRE_NOT_NULL( pCopy );
    SW_EXPECT_FALSE( look.wearOn( *pCopy ) ); // 장비 컴포넌트가 아직 시작하지 않았다
    world.update();
    SW_REQUIRE_TRUE( look.wearOn( *pCopy ) );
    SW_EXPECT_TRUE( guard.isWornBy( *pCopy ) );
    SW_EXPECT_TRUE( CharacterWorldFixture::findWorn( *pCopy, "MainHand" ) == hashed_string( "sword" ) );

    look._listWorn.clear();
    SW_REQUIRE_TRUE( look.wearOn( *pCopy ) );
    SW_EXPECT_TRUE( CharacterWorldFixture::findWorn( *pCopy, "Head" ).empty() );
}

/** @brief [CharacterSpawnerTest] 배율 1.5 인 개체는 물리 캡슐과 군중 반지름이 함께 1.5 배다 */
SW_TEST_CASE( CharacterSpawnerTest, ScaleReachesTheCapsuleAndTheCrowd )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavmeshNoSurface" ); // 에이전트만 있고 내비 표면은 없는 씬이다
    using Fixture = CharacterSpawnerFixture;
    constexpr float32 kScale = 1.5f;
    const Fixture                    fixture;
    const AssetRef<CharacterCatalog> catalog = fixture.write( "large_guard.characters.xml", fixture.makeCharacter( "guard", "1.5", "1.5", "" ) );
    CharacterWorldFixture            world;
    GameObject* const                pGuard = CharacterSpawner::spawn( world.manager(), catalog, CatalogKey<CharacterDef>{ hashed_string( "guard" ) }, float3{}, 1 );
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
    const Fixture                    fixture;
    const AssetRef<CharacterCatalog> catalog = fixture.write( "action_guard.characters.xml", fixture.makeCharacter( "guard", "1", "1", "" ) );
    CharacterWorldFixture            world;
    GameObject* const                pMarker = world.manager().createGameObject( hashed_string( "Marker" ) );
    const float3                     position{ 4.0f, 1.0f, 2.0f };
    pMarker->addComponent<SceneComponent>()->setWorldPosition( position );

    StringBuilder<constant::buffer::kMax256> text;
    text.appendFormat( "character.spawn(catalog=%#, character=guard)", catalog.path().c_str() );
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
    SW_EXPECT_FALSE( fixture.readGuard( catalog, "1", "2.5", "" ) );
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
        SW_EXPECT_FALSE( fixture.readGuard( catalog, "1", "1", row._pEquipment ) );
    }
}

/** @brief [CharacterCatalogTest] 길들일 수 있는 캐릭터의 몸에는 그 상태를 들 컴포넌트가 있어야 한다 */
SW_TEST_CASE( CharacterCatalogTest, TameNeedsATameableBody )
{
    const test::ScopedCharacterCatalog files;
    CharacterCatalog                   catalog;
    SW_EXPECT_LOG( "CharacterCatalog.BodyMissingComponent" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText(
        test::ScopedCharacterCatalog::makeText( files.makeCharacter( "deer", R"(<Tame controllerPrefab="common/prefabs/taming/tamed_controller.prefab.xml" food="taming_meat"/>)" ) ), "test" ) );
}

SW_TEST_FILE_END()
