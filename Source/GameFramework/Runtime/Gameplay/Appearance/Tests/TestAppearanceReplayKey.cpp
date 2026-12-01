// AppearanceReplayKeyTest — 외형 부품(강체가 든 소켓 프리팹)이 있는 리플레이 키를 되돌린 뒤의 물리가 찍은 뒤와 같다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Content/Tests/ScopedScratchDomain.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/ControlSceneRewindWorld.h"
#include "GameFramework/Runtime/Foundation/Flow/GameInstance.h"
#include "GameFramework/Runtime/Foundation/Save/Local/MemoryLocalStore.h"
#include "GameFramework/Runtime/Foundation/Save/LocalStoreSubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "GameFramework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "GameFramework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemCatalog.h"

using namespace sw;

namespace
{
    struct AppearanceReplayKeyTestUtil
    {
        /** @brief 상자 셰이프 강체 하나만 든 프리팹 글입니다(소켓 무기 · 방패 자리). */
        static string makeBodyPrefab( const utf8* pName, const utf8* pHalfExtents )
        {
            StringBuilder<constant::buffer::kMax1024> builder;
            builder.appendFormat( "<Prefab formatVersion=\"0\" name=\"%#\"><GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"true\"><_listComponent>"
                                  "<RigidBodyComponent _localID=\"7001\" _mass=\"2\"><_listShape><PhysicsShapeDesc3D _type=\"Box\" _halfExtents=\"%#\"/></_listShape></RigidBodyComponent>"
                                  "</_listComponent></GameObject></Prefab>",
                                  pName, pName, pHalfExtents );
            return string( builder.view() );
        }

        /** @brief @p pObject 의 첫 강체의 월드 자리입니다. 강체가 없으면 (-1e9, -1e9, -1e9) 입니다. */
        static float3 readBodyPosition( const GameObject* pObject )
        {
            const RigidBodyComponent* pBody = pObject != nullptr ? pObject->getComponent<RigidBodyComponent>() : nullptr;
            return pBody != nullptr ? pBody->getWorldPosition() : float3{ -1.0e9f, -1.0e9f, -1.0e9f };
        }

        static bool isSame( const float3& left, const float3& right ) { return left._x == right._x && left._y == right._y && left._z == right._z; }
    };

    /** @brief 세이브 슬롯이 메모리 저장소인 게임 인스턴스입니다. 기동하지 않고 리플레이 키 찍기 · 되돌리기만 쓴다(활성 씬은 테스트의 지역 씬 매니저). */
    class AppearanceKeyTestGame final : public GameInstance
    {
    public:
        explicit AppearanceKeyTestGame( MemoryLocalStoreBackend& database )
            : GameInstance( make_unique<LocalStoreSubsystem>( make_unique<MemoryLocalStore>( &database, LocalSealContext{} ) ) )
        {
        }
    };
} // namespace

/**
 * @brief [AppearanceReplayKeyTest] 결함: 외형 부품(강체가 든 소켓 무기 · 방패)은 키를 찍을 때 걷고 다시 세워 새 바디로 바뀌었고, 되돌리면 다음 프레임에야 다시 서서
 *        리플레이 키의 물리 상태가 그 바디를 짝짓지 못했다(`PhysicsScene.SimulationStateUserDataUnmapped`).
 *        키를 되돌리면 부품이 복원 안에서 새 id 로 서서 (몸, 해석의 부품 차례)로 짝지어지고, 그 뒤 300 스텝의 부품 자리가 키를 찍은 뒤의 300 스텝과 비트까지 같다.
 * @details 몸에 소켓 에셋이 없어 부품은 소켓에 붙지 않고 떨어진다. 바닥과 서로 부딪히는 두 바디라 접촉 캐시까지 되돌아와야 같다.
 */
SW_TEST_CASE( AppearanceReplayKeyTest, ArmedCharacterKeyReplaysExactly )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" );   // 몸 부품이 없는 차림이다(부품 바디만 본다)
    SW_EXPECT_LOG( "CharacterAppearance.AppearancePartNoActive" ); // 소켓 에셋이 없어 부품이 붙지 않는다
    constexpr uint32                kStepCount = 300;
    constexpr float32               kStep      = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "sword.prefab.xml" ), AppearanceReplayKeyTestUtil::makeBodyPrefab( "Sword", "0.05,0.5,0.05" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "shield.prefab.xml" ), AppearanceReplayKeyTestUtil::makeBodyPrefab( "Shield", "0.4,0.4,0.08" ) ).has_value() );
    const string swordID  = test::ScopedScratchDomain::makeID( "sword.prefab.xml" ).str();
    const string shieldID = test::ScopedScratchDomain::makeID( "shield.prefab.xml" ).str();

    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog>
        <Item id="sword" category="Armor" slot="MainHand" maxStack="1" weight="1" visual="sword_visual"/>
        <Item id="shield" category="Armor" slot="OffHand" maxStack="1" weight="1" visual="shield_visual"/>
    </ItemCatalog>)",
                                                   "test" ) );
    AppearanceDatabase database;
    SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<SlotCatalog><Slot name="MainHand"/><Slot name="OffHand"/></SlotCatalog>)", "test" ) );
    StringBuilder<constant::buffer::kMax1024> visualXML;
    visualXML.appendFormat( R"(<ItemVisualCatalog>
        <ItemVisual id="sword_visual"><Part name="Blade" kind="SocketPrefab" prefab="%#" socket="Grip"/></ItemVisual>
        <ItemVisual id="shield_visual"><Part name="Board" kind="SocketPrefab" prefab="%#" socket="Grip"/></ItemVisual>
    </ItemVisualCatalog>)",
                            swordID.c_str(), shieldID.c_str() );
    SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( visualXML.view(), "test" ) );
    SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<CharacterAppearanceCatalog>
        <CharacterAppearance id="Knight" bodyType="Male" bodyShape="Average">
          <Equip slot="MainHand" item="sword"/>
          <Equip slot="OffHand" item="shield"/>
        </CharacterAppearance>
    </CharacterAppearanceCatalog>)",
                                                           "test" ) );
    SW_REQUIRE_TRUE( database.finishLoad( &catalog ) );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.bind( &database ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/appearancekey.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setSourcePath( "scenes/appearancekey.scene" );
    GameObjectManager& manager = *pScene->getObjectManager();

    RigidBodyComponent* pFloor = manager.createGameObject( hashed_string( "Floor" ) )->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pFloor );
    PhysicsShapeDesc3D floorShape;
    floorShape._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
    pFloor->setShape( floorShape );
    pFloor->setBodyType( PhysicsBodyType::Static );
    pFloor->setLocalPosition( float3{ 0.0f, -1.5f, 0.0f } );
    GameObject* const             pKnight     = manager.createGameObject( hashed_string( "Knight" ) );
    SkeletalMeshComponent* const  pUnit       = pKnight->addComponent<SkeletalMeshComponent>();
    CharacterAppearanceComponent* pAppearance = pKnight->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_TRUE( pUnit != nullptr && pAppearance != nullptr );
    pAppearance->setPreset( hashed_string( "Knight" ) );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    for ( uint32 step = 0; step < 20; ++step )
    {
        manager.update( kStep ); // 키는 부품이 떨어지는 중에 찍는다
    }
    const GameObjectHandle capturedSword  = pAppearance->findPartObject( hashed_string( "Blade" ) );
    const GameObjectHandle capturedShield = pAppearance->findPartObject( hashed_string( "Board" ) );
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( capturedSword ) );
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( capturedShield ) );

    MemoryLocalStoreBackend store;
    AppearanceKeyTestGame   instance{ store };
    ControlSceneRewindWorld world{ instance, manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    SW_EXPECT_TRUE( pAppearance->findPartObject( hashed_string( "Blade" ) ).objectID() == capturedSword.objectID() ); // 찍기가 부품을 걷고 다시 세우지 않는다
    vector<float3> listRecordedSword;
    vector<float3> listRecordedShield;
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        listRecordedSword.push_back( AppearanceReplayKeyTestUtil::readBodyPosition( manager.resolveGameObject( capturedSword ) ) );
        listRecordedShield.push_back( AppearanceReplayKeyTestUtil::readBodyPosition( manager.resolveGameObject( capturedShield ) ) );
    }
    for ( uint32 index = 0; index < 5; ++index )
    {
        (void)manager.createGameObject( hashed_string( "Spacer" ) ); // 되돌린 씬의 id 가 찍은 씬과 다른 차례로 매겨진다
    }

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
    const GameObject* const                   pRestored           = manager.findGameObjectByName( hashed_string( "Knight" ) );
    const CharacterAppearanceComponent* const pRestoredAppearance = pRestored != nullptr ? pRestored->getComponent<CharacterAppearanceComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pRestoredAppearance );
    const GameObjectHandle restoredSword  = pRestoredAppearance->findPartObject( hashed_string( "Blade" ) );
    const GameObjectHandle restoredShield = pRestoredAppearance->findPartObject( hashed_string( "Board" ) );
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( restoredSword ) ); // 다음 프레임이 아니라 복원 안에서 섰다
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( restoredShield ) );
    SW_EXPECT_TRUE( restoredSword.objectID() != capturedSword.objectID() ); // 새 id 로 섰다. 짝은 (몸, 차례)가 맺는다
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        SW_EXPECT_TRUE( AppearanceReplayKeyTestUtil::isSame( AppearanceReplayKeyTestUtil::readBodyPosition( manager.resolveGameObject( restoredSword ) ), listRecordedSword[step] ) );
        SW_EXPECT_TRUE( AppearanceReplayKeyTestUtil::isSame( AppearanceReplayKeyTestUtil::readBodyPosition( manager.resolveGameObject( restoredShield ) ), listRecordedShield[step] ) );
    }
    manager.endPlay();
}
