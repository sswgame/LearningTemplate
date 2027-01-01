// AppearanceReplayKeyTest — 외형 부품(강체가 든 소켓 프리팹)이 있는 리플레이 키를 되돌린 뒤의 물리가 찍은 뒤와 같다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Character/Socket/SocketAttachmentComponent.h"
#include "Engine/World/Character/Socket/SocketPartPoolSubsystem.h"
#include "Engine/World/Destruction/FractureComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/SpawnedChildRegistry.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControlSceneRewindTarget.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayRecorder.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dismemberment/SkeletalDismembermentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshAssetFormatTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Game/Framework/Runtime/Character/Control/ReplayBodyTestUtil.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Instance/GameInstanceTestAccess.h"

SW_TEST_FILE_BEGIN( TestAppearanceReplayKey )

using namespace sw;

namespace
{
    /** @struct CharacterEquipmentComponentTestAccess @brief `CharacterEquipmentComponent` 의 비공개 값을 테스트에 엽니다. */
    struct CharacterEquipmentComponentTestAccess
    {
        static constexpr const utf8* kBagField = "_bag";

        static optional<int32> findBagSlotCount( const CharacterEquipmentComponent& self, int32 bagSlot )
        {
            if ( test::ReflectedFieldRead::readReference<optional<Inventory>>( self, kBagField ).has_value() == false )
                return nullopt;
            if ( bagSlot < 0 || bagSlot >= test::ReflectedFieldRead::readReference<optional<Inventory>>( self, kBagField )->getSlotCount() )
                return nullopt;
            return test::ReflectedFieldRead::readReference<optional<Inventory>>( self, kBagField )->getSlot( bagSlot )._count;
        }
    };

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
            return builder.toString();
        }

        /** @brief 본 하나에 붙은 삼각형 하나짜리 스킨 메시를 임시 도메인의 @p pFileName 으로 쓰고 그 에셋 id 를 돌려줍니다. */
        static string writeSkinnedTriangle( const test::ScopedScratchDomain& domain, const utf8* pFileName )
        {
            vector<MeshVertex>     listVertex;
            vector<MeshSkinVertex> listSkin;
            for ( const float3& position : { float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f }, float3{ 1.0f, 0.0f, 0.0f } } )
            {
                MeshVertex vertex{};
                vertex.setPosition( position );
                vertex._arrNormal[2] = -1.0f;
                listVertex.push_back( vertex );
                MeshSkinVertex skin{};
                skin._arrWeight[0] = 1.0f;
                listSkin.push_back( skin );
            }
            const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            mesh->setVertices( std::move( listVertex ) );
            SW_EXPECT_TRUE( mesh->setSkin( std::move( listSkin ), MeshSkinBinding::makeIdentity( 1u ) ) );
            MeshAssetData data{};
            data._listVertex     = mesh->getCPUView().getVertices();
            data._listIndex      = mesh->getIndices();
            data._listSkinVertex = mesh->getSkinVertices();
            data._skinBinding    = mesh->getSkinBinding();
            vector<uint8> bytes;
            MeshAssetFormatTestAccess::makeBytes( data, bytes );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), bytes ).has_value() );
            return test::ScopedScratchDomain::makeID( pFileName ).str();
        }

        /**
         * @brief 칼(MainHand · 부품 Blade)과 방패(OffHand · 부품 Board)를 든 프리셋 Knight 를 싣습니다.
         * @param pBladeAttributes Blade 부품에 더할 속성 글
         * @param pPresetChildren 프리셋에 더할 원소 글
         * @param pPresetAttributes 프리셋에 더할 속성 글
         * @param pBodyVisual 같은 외형 카탈로그에 더할 `ItemVisual` 원소 글(몸). 카탈로그는 읽을 때마다 비워 따로 읽으면 사라진다
         */
        static void loadKnight( ItemCatalog& catalog, AppearanceDatabase& database, const string& swordID, const string& shieldID, const utf8* pBladeAttributes,
                                const utf8* pPresetChildren = "", const utf8* pPresetAttributes = "", const utf8* pBodyVisual = "" )
        {
            SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog>
                <Item id="sword" category="Armor" slot="MainHand" maxStack="1" weight="1" visual="sword_visual"/>
                <Item id="shield" category="Armor" slot="OffHand" maxStack="1" weight="1" visual="shield_visual"/>
                <Item id="potion" category="Consumable" maxStack="5" weight="0.1" useEffect="GE_Marked"/>
            </ItemCatalog>)",
                                                           "test" ) );
            SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<SlotCatalog><Slot name="MainHand"/><Slot name="OffHand"/></SlotCatalog>)", "test" ) );
            StringBuilder<constant::buffer::kMax2048> visualXML;
            visualXML.appendFormat( R"(<ItemVisualCatalog>
                <ItemVisual id="sword_visual"><Part name="Blade" type="SocketPrefab" prefab="%#" socket="Grip" %#/></ItemVisual>
                <ItemVisual id="shield_visual"><Part name="Board" type="SocketPrefab" prefab="%#" socket="Grip"/></ItemVisual>
                %#
            </ItemVisualCatalog>)",
                                    swordID.c_str(), pBladeAttributes, shieldID.c_str(), pBodyVisual );
            SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( visualXML.view(), "test" ) );
            StringBuilder<constant::buffer::kMax1024> presetXML;
            presetXML.appendFormat( R"(<CharacterAppearanceCatalog>
                <CharacterAppearance id="Knight" bodyType="Male" bodyShape="Average" %#>
                  <Equip slot="MainHand" item="sword"/>
                  <Equip slot="OffHand" item="shield"/>
                  %#
                </CharacterAppearance>
            </CharacterAppearanceCatalog>)",
                                    pPresetAttributes, pPresetChildren );
            SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( presetXML.view(), "test" ) );
            SW_REQUIRE_TRUE( AppearanceDatabaseTestAccess::finishLoad( database, catalog ) );
        }
    };

    /**
     * @brief 칼과 방패를 든 기사 여럿이 선 씬입니다. 갈아입기의 프레임당 시간은 1 us 라 조립 하나가 늘 넘고, @p bOneFrame 이면 결정적 실행이라 상한이 없습니다.
     * @details 만들다 멈추면(케이스 실패) `_listKnight` 가 `kCount` 보다 짧다 — 쓰는 케이스가 먼저 그 수를 본다.
     */
    struct AppearanceCrowdFixture
    {
        /** @brief 기사 하나의 끝난 모습입니다. */
        struct Look
        {
            float3 _bladePosition{};
            uint32 _assembleCount{ 0 };
            bool   _bBladeAttached{ false };
            bool   _bBoard{ false };
        };

        /** @brief 기사의 차림입니다. */
        enum class Outfit : uint8
        {
            SocketParts, ///< 칼과 방패가 몸 소켓에 붙는다(몸 메시 없음)
            LooseBodies, ///< 칼과 방패가 강체이고 소켓이 없어 떨어진다(몸 메시 없음)
            SkinnedBody  ///< 피팅 표가 있는 몸 메시를 입어 조립마다 메시를 짓고 건다
        };

        static constexpr size_t      kCount           = 4;
        static constexpr const utf8* kArrName[kCount] = { "Knight0", "Knight1", "Knight2", "Knight3" };

        test::ScopedDeterministicRunPolicy    _policy;
        test::ScopedScratchDomain             _domain;
        shared_ptr<Mesh>                      _bodyMesh; ///< 몸 메시를 쥐어 두어 요청이 바로 준비된다
        CharacterMeshCacheSettings            _settings;
        ItemCatalog                           _catalog;
        AppearanceDatabase                    _database;
        SubsystemCollection                   _scope;
        optional<game::ScopedGameScope>       _scopedGame;
        vector<CharacterAppearanceComponent*> _listKnight;
        GameObjectManager*                    _pManager;

        explicit AppearanceCrowdFixture( bool bOneFrame, Outfit outfit = Outfit::SocketParts )
            : _policy{ bOneFrame }
            , _domain{}
            , _bodyMesh{}
            , _settings{}
            , _catalog{}
            , _database{}
            , _scope{}
            , _scopedGame{}
            , _listKnight{}
            , _pManager{ nullptr }
        {
            using Util                    = AppearanceReplayKeyTestUtil;
            const bool        bLoose      = outfit == Outfit::LooseBodies;
            const utf8* const pPartPrefab = R"(<Prefab formatVersion="0" name="Sword"><GameObject _schemaVersion="0" _name="Sword" _bActive="true"><_listComponent>)"
                                            R"(<SceneComponent _localID="7001"/></_listComponent></GameObject></Prefab>)";
            const string      partPrefab  = bLoose ? Util::makeBodyPrefab( "Sword", "0.05,0.5,0.05" ) : string( pPartPrefab );
            SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( "sword.prefab.xml" ), partPrefab ).has_value() );
            const string partID = test::ScopedScratchDomain::makeID( "sword.prefab.xml" ).str();
            StringBuilder<constant::buffer::kMax1024> bodyVisual;
            if ( outfit == Outfit::SkinnedBody )
            {
                SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( "crowdbody.fit.xml" ), R"(<FitTables><Region name="Body" bones="root" minWeight="0.5"/></FitTables>)" ).has_value() );
                const string meshID = Util::writeSkinnedTriangle( _domain, "crowdbody.mesh" );
                _bodyMesh           = MeshCache::load( meshID, MeshCPUAccess::Keep );
                SW_REQUIRE_NOT_NULL( _bodyMesh );
                bodyVisual.appendFormat( R"(<ItemVisual id="knight_body"><Part name="Body" type="Skinned" mesh="%#" fitTables="%#"/></ItemVisual>)", meshID.c_str(),
                                         test::ScopedScratchDomain::makeID( "crowdbody.fit.xml" ).str().c_str() );
            }
            Util::loadKnight( _catalog, _database, partID, partID, "", bLoose ? "" : R"(<SocketOverride name="Grip" parent="root" offset="0 0 1"/>)",
                              outfit == Outfit::SkinnedBody ? R"(body="knight_body")" : "", bodyVisual.c_str() );
            _settings._budgetMegabytes         = 1;
            _settings._frameBudgetMicroseconds = 1;

            SceneSubsystem& sceneManager = _scope.emplaceSubsystem<SceneSubsystem>();
            SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
            SW_REQUIRE_TRUE( _scope.registerBorrowed( &_database ) );
            SW_REQUIRE_TRUE( _scope.registerBorrowed( &_settings ) );
            _scopedGame.emplace( _scope );
            Scene* const pScene = sceneManager.createEmptyActiveScene( "scenes/appearancecrowd.scene" );
            SW_REQUIRE_NOT_NULL( pScene );
            pScene->setSourcePath( "scenes/appearancecrowd.scene" );
            _pManager = pScene->getObjectManager();
            spawnKnights();
            if ( _pManager->hasBegunPlay() == false )
                _pManager->beginPlay();
            update();
        }
        ~AppearanceCrowdFixture()
        {
            if ( _pManager != nullptr )
                _pManager->endPlay();
            // 구운 메시 캐시는 게임 인스턴스 상태다 — 경계를 알려 비우지 않으면 다음 케이스가 앞 케이스의 차림을 쓴다.
            engine::EngineScopeUtil::notifyGameInstanceBoundary( GameInstanceBoundary::Ended );
        }
        AppearanceCrowdFixture( const AppearanceCrowdFixture& )            = delete;
        AppearanceCrowdFixture& operator=( const AppearanceCrowdFixture& ) = delete;

        void update() { _pManager->update( GameSeconds{ 1.0f / 60.0f } ); }
        /** @brief 기사 `kCount` 명을 더 세워 `_listKnight` 뒤에 붙입니다. 플레이 중이면 다음 갱신이 입힙니다. */
        void spawnKnights()
        {
            for ( const utf8* const pName : kArrName )
            {
                GameObject* const                   pKnight     = _pManager->createGameObject( hashed_string( pName ) );
                SkeletalMeshComponent* const        pUnit       = pKnight->addComponent<SkeletalMeshComponent>();
                CharacterAppearanceComponent* const pAppearance = pKnight->addComponent<CharacterAppearanceComponent>();
                SW_REQUIRE_TRUE( pUnit != nullptr && pAppearance != nullptr );
                pAppearance->setPreset( hashed_string( "Knight" ) );
                _listKnight.push_back( pAppearance );
            }
        }
        /** @brief 모두 방패 칸을 @p itemID 로 바꾸게 합니다(다른 차림). */
        void changeShields( const hashed_string& itemID )
        {
            for ( CharacterAppearanceComponent* const pKnight : _listKnight )
            {
                pKnight->setSlotItem( hashed_string( "OffHand" ), itemID );
            }
        }
        /** @brief 모두 방패를 놓게 합니다. */
        void dropShields() { changeShields( hashed_string{} ); }
        /** @brief 방패가 사라진(갈아입기를 끝낸) 기사 수입니다. */
        size_t countChanged() const
        {
            size_t changedCount = 0;
            for ( const CharacterAppearanceComponent* const pKnight : _listKnight )
            {
                if ( pKnight->findPartObject( hashed_string( "Board" ) ).isValid() == false )
                    ++changedCount;
            }
            return changedCount;
        }
        Look makeLook( const CharacterAppearanceComponent& knight ) const
        {
            Look                                   look;
            const GameObject* const                pBlade   = _pManager->resolveGameObject( knight.findPartObject( hashed_string( "Blade" ) ) );
            const SocketAttachmentComponent* const pBinding = pBlade != nullptr ? pBlade->getComponent<SocketAttachmentComponent>() : nullptr;
            const SceneComponent* const            pScene   = pBlade != nullptr ? pBlade->getPrimarySceneComponent() : nullptr;
            look._bladePosition                             = pScene != nullptr ? pScene->getLocalPosition() : float3{};
            look._assembleCount                             = knight.getAssembleCount();
            look._bBladeAttached                            = pBinding != nullptr && pBinding->getState() == SocketBindingState::Attached;
            look._bBoard                                    = knight.findPartObject( hashed_string( "Board" ) ).isValid();
            return look;
        }

        /** @brief 메시 짓기를 냈거나 이미 건 기사 수입니다. */
        size_t countMeshBuildStarted() const
        {
            size_t startedCount = 0;
            for ( const CharacterAppearanceComponent* const pKnight : _listKnight )
            {
                if ( pKnight->meshAssembly().isBuildStarted() || pKnight->meshAssembly().isAwaiting() == false )
                    ++startedCount;
            }
            return startedCount;
        }
        /** @brief 메시가 걸리기를 기다리는 기사가 있으면 true 입니다. */
        bool isMeshAwaited() const
        {
            for ( const CharacterAppearanceComponent* const pKnight : _listKnight )
            {
                if ( pKnight->meshAssembly().isAwaiting() )
                    return true;
            }
            return false;
        }

        /** @brief 몸 메시를 입은 기사들을 세우고 모두 걸릴 때까지 프레임을 돌려, 한 프레임에 낸 메시 짓기의 가장 큰 수를 담습니다. */
        static void buildBodyMeshes( bool bOneFrame, size_t& outLargestStart )
        {
            AppearanceCrowdFixture crowd{ bOneFrame, Outfit::SkinnedBody };
            SW_REQUIRE_TRUE( crowd._listKnight.size() == kCount );
            size_t startedCount = crowd.countMeshBuildStarted(); // 만들 때 돈 첫 프레임의 몫
            outLargestStart     = startedCount;
            SW_EXPECT_TRUE( crowd.isMeshAwaited() );
            SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&crowd, &startedCount, &outLargestStart]()
            {
                crowd.update();
                const size_t previousCount = startedCount;
                startedCount               = crowd.countMeshBuildStarted();
                outLargestStart            = MathUtil::max( outLargestStart, startedCount - previousCount );
                return crowd.isMeshAwaited() == false;
            } ) );
            SW_EXPECT_TRUE( startedCount == kCount );
        }

        /** @brief 모두 한꺼번에 방패를 놓고 끝날 때까지 프레임을 돌려, 기사마다의 모습과 걸린 프레임 수를 담습니다. */
        static void changeOutfits( bool bOneFrame, vector<Look>& outListLook, size_t& outFrameCount )
        {
            AppearanceCrowdFixture crowd{ bOneFrame };
            SW_REQUIRE_TRUE( crowd._listKnight.size() == kCount );
            SW_REQUIRE_TRUE( crowd.countChanged() == 0 );
            crowd.dropShields();
            size_t changedCount = crowd.countChanged();
            outFrameCount       = 0;
            while ( changedCount < kCount && outFrameCount < kCount )
            {
                crowd.update();
                ++outFrameCount;
                const size_t previousCount = changedCount;
                changedCount               = crowd.countChanged();
                SW_EXPECT_TRUE( changedCount > previousCount ); // 상한보다 긴 조립도 프레임마다 하나는 끝난다
            }
            SW_EXPECT_TRUE( changedCount == kCount );
            for ( const CharacterAppearanceComponent* const pKnight : crowd._listKnight )
            {
                outListLook.push_back( crowd.makeLook( *pKnight ) );
            }
        }
    };

    /**
     * @brief 기사 하나가 선 씬입니다. 데이터(`_catalog` · `_database`)를 읽은 뒤 `open` 하고, 몸에 컴포넌트를 더한 뒤 `start` 합니다.
     * @details 부품의 생김새는 슬롯의 보이는 외형(형상 변경)으로 바꿔 아이템 표를 늘리지 않는다.
     */
    struct DressedKnightFixture
    {
        static constexpr const utf8* kGripSocket = R"(<SocketOverride name="Grip" parent="root" offset="0 0 1"/>)";

        test::ScopedScratchDomain       _domain;
        ItemCatalog                     _catalog;
        AppearanceDatabase              _database;
        SubsystemCollection             _scope;
        optional<game::ScopedGameScope> _scopedGame;
        GameObjectManager*              _pManager;
        GameObject*                     _pKnight;
        CharacterAppearanceComponent*   _pAppearance;

        DressedKnightFixture()
            : _domain{}
            , _catalog{}
            , _database{}
            , _scope{}
            , _scopedGame{}
            , _pManager{ nullptr }
            , _pKnight{ nullptr }
            , _pAppearance{ nullptr }
        {
        }
        ~DressedKnightFixture()
        {
            if ( _pManager != nullptr )
                _pManager->endPlay();
            engine::EngineScopeUtil::notifyGameInstanceBoundary( GameInstanceBoundary::Ended ); // 구운 메시 캐시를 다음 기사에게 남기지 않는다
        }
        DressedKnightFixture( const DressedKnightFixture& )            = delete;
        DressedKnightFixture& operator=( const DressedKnightFixture& ) = delete;

        /** @brief 프리팹 글을 임시 도메인에 쓰고 그 에셋 id 를 돌려줍니다. */
        string writePrefab( const utf8* pFileName, const string& text ) const
        {
            SW_EXPECT_TRUE( FileUtil::writeFile( _domain.makeDiskPath( pFileName ), text ).has_value() );
            return test::ScopedScratchDomain::makeID( pFileName ).str();
        }
        void open()
        {
            SceneSubsystem& sceneManager = _scope.emplaceSubsystem<SceneSubsystem>();
            SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
            SW_REQUIRE_TRUE( _scope.registerBorrowed( &_database ) );
            _scopedGame.emplace( _scope );
            Scene* const pScene = sceneManager.createEmptyActiveScene( "scenes/appearancedressed.scene" );
            SW_REQUIRE_NOT_NULL( pScene );
            _pManager = pScene->getObjectManager();
            _pKnight  = _pManager->createGameObject( hashed_string( "Knight" ) );
        }
        void start()
        {
            SW_REQUIRE_NOT_NULL( _pKnight );
            SW_REQUIRE_NOT_NULL( _pKnight->addComponent<SkeletalMeshComponent>() );
            _pAppearance = _pKnight->addComponent<CharacterAppearanceComponent>();
            SW_REQUIRE_NOT_NULL( _pAppearance );
            _pAppearance->setPreset( hashed_string( "Knight" ) );
            if ( _pManager->hasBegunPlay() == false )
                _pManager->beginPlay();
            update();
        }
        void update()
        {
            for ( uint32 frame = 0; frame < 4; ++frame )
            {
                _pManager->update( GameSeconds{ 1.0f / 60.0f } );
            }
        }
        /** @brief 칸 @p pSlot 의 보이는 외형을 @p pVisual 로 바꾸고, @p pDetachedPart 가 있으면 그 부품을 망가뜨립니다. */
        void applyVisual( const utf8* pSlot, const utf8* pVisual, const utf8* pDetachedPart = nullptr )
        {
            selectVisual( pSlot, pVisual, pDetachedPart );
            update();
        }
        /** @brief `applyVisual` 과 같되 프레임을 돌리지 않습니다. 부품은 이 자리에서 바뀌고, 새 메시는 아직 걸리지 않는다. */
        void selectVisual( const utf8* pSlot, const utf8* pVisual, const utf8* pDetachedPart = nullptr )
        {
            AppearanceSelection selection;
            _pAppearance->captureSelection( selection );
            for ( AppearanceSlotRequest& slot : selection._listSlot )
            {
                if ( slot._slot != hashed_string( pSlot ) )
                    continue;
                slot._visibleVisual = hashed_string( pVisual );
                if ( pDetachedPart != nullptr )
                    slot._listDetachedPart.push_back( hashed_string( pDetachedPart ) );
            }
            _pAppearance->applySelection( selection );
        }
        GameObject* findPart( const utf8* pPart ) const { return _pManager->resolveGameObject( _pAppearance->findPartObject( hashed_string( pPart ) ) ); }
    };

    /** @brief 피팅 표가 있는 몸(조립마다 메시를 짓는다)을 입은 기사입니다. 왼손 칸의 외형을 스킨드 옷 `red`(부품 Red) · `blue`(부품 Blue)로 갈아입힙니다. */
    struct SkinnedOutfitFixture
    {
        CharacterMeshCacheSettings _settings; ///< 프레임당 시간 상한이 없어 고르는 자리에서 조립한다
        DressedKnightFixture       _knight;
        vector<shared_ptr<Mesh>>   _listMesh; ///< 쥐어 두어 요청이 바로 준비된다

        SkinnedOutfitFixture()
            : _settings{}
            , _knight{}
            , _listMesh{}
        {
            using Util           = AppearanceReplayKeyTestUtil;
            const string swordID = _knight.writePrefab( "sword.prefab.xml", R"(<Prefab formatVersion="0" name="Sword"><GameObject _schemaVersion="0" _name="Sword" _bActive="true"><_listComponent>)"
                                                                            R"(<SceneComponent _localID="7001"/></_listComponent></GameObject></Prefab>)" );
            const string tableID = _knight.writePrefab( "body.fit.xml", R"(<FitTables><Region name="Body" bones="root" minWeight="0.5"/></FitTables>)" );
            const string bodyID  = Util::writeSkinnedTriangle( _knight._domain, "body.mesh" );
            const string redID   = Util::writeSkinnedTriangle( _knight._domain, "red.mesh" );
            const string blueID  = Util::writeSkinnedTriangle( _knight._domain, "blue.mesh" );
            for ( const string& meshID : { bodyID, redID, blueID } )
            {
                _listMesh.push_back( MeshCache::load( meshID, MeshCPUAccess::Keep ) );
                SW_REQUIRE_NOT_NULL( _listMesh.back() );
            }
            StringBuilder<constant::buffer::kMax1024> visuals;
            visuals.appendFormat( R"(<ItemVisual id="body"><Part name="Body" type="Skinned" mesh="%#" fitTables="%#"/></ItemVisual>)"
                                  R"(<ItemVisual id="red"><Part name="Red" type="Skinned" mesh="%#"/></ItemVisual><ItemVisual id="blue"><Part name="Blue" type="Skinned" mesh="%#"/></ItemVisual>)",
                                  bodyID.c_str(), tableID.c_str(), redID.c_str(), blueID.c_str() );
            Util::loadKnight( _knight._catalog, _knight._database, swordID, swordID, "", DressedKnightFixture::kGripSocket, R"(body="body")", visuals.c_str() );
            _settings._budgetMegabytes         = 1;
            _settings._frameBudgetMicroseconds = 0;
            SW_REQUIRE_TRUE( _knight._scope.registerBorrowed( &_settings ) );
            _knight.open();
            _knight.start();
            waitMeshes();
        }

        bool isMeshAwaited() const { return _knight._pAppearance->meshAssembly().isAwaiting(); }
        /** @brief 짓던 메시가 걸리고 지운 부품이 사라질 때까지 프레임을 돌립니다. */
        void waitMeshes()
        {
            SW_EXPECT_TRUE( test::TestRunner::waitUntil( [this]()
            {
                _knight.update();
                return isMeshAwaited() == false;
            } ) );
            _knight.update();
        }
        void select( const utf8* pVisual ) { _knight.selectVisual( "OffHand", pVisual ); }
        GameObjectHandle findPart( const utf8* pPart ) const { return _knight._pAppearance->findPartObject( hashed_string( pPart ) ); }
        /** @brief 부품 오브젝트가 살아 있고 보이면 true 입니다. */
        bool isShown( const GameObjectHandle& part ) const
        {
            const GameObject* const    pObject = _knight._pManager->resolveGameObject( part );
            const MeshComponent* const pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
            return pMesh != nullptr && pMesh->isVisible();
        }
        /** @brief 합친 부품의 구간 @p pSection 을 몸 오브젝트가 그리면 true 입니다. */
        bool isSectionShown( const utf8* pSection ) const
        {
            bool bShown = false;
            _knight._pKnight->forEachComponentOfType<MeshSectionComponent>( [pSection, &bShown]( const MeshSectionComponent* pComponent )
            {
                const Mesh* const pMesh = pComponent->getRawMesh();
                const bool        bDrawn = pComponent->isVisible() && pMesh != nullptr && pMesh->findSectionIndex( pComponent->getSectionName() ).has_value();
                bShown                   = bShown || ( bDrawn && pComponent->getSectionName() == hashed_string( pSection ) );
            } );
            return bShown;
        }
    };

    /** @brief 세이브 슬롯이 메모리 저장소인 게임 인스턴스입니다. 기동하지 않고 리플레이 키 찍기 · 되돌리기만 쓴다(활성 씬은 테스트의 지역 씬 매니저). */
    class AppearanceKeyTestGame final : public GameInstance
    {
    public:
        explicit AppearanceKeyTestGame( MemoryLocalStoreBackend& database )
            : GameInstance( make_unique<LocalStoreSubsystem>( make_unique<test::ImmediateLocalStore>( &database, LocalSealContext{} ) ) )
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

    ItemCatalog        catalog;
    AppearanceDatabase database;
    AppearanceReplayKeyTestUtil::loadKnight( catalog, database, swordID, shieldID, "" );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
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
        manager.update( GameSeconds{ kStep } ); // 키는 부품이 떨어지는 중에 찍는다
    }
    const GameObjectHandle capturedSword  = pAppearance->findPartObject( hashed_string( "Blade" ) );
    const GameObjectHandle capturedShield = pAppearance->findPartObject( hashed_string( "Board" ) );
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( capturedSword ) );
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( capturedShield ) );

    MemoryLocalStoreBackend  store;
    AppearanceKeyTestGame    instance{ store };
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    SW_EXPECT_TRUE( pAppearance->findPartObject( hashed_string( "Blade" ) ).objectID() == capturedSword.objectID() ); // 찍기가 부품을 걷고 다시 세우지 않는다
    vector<float3> listRecordedSword;
    vector<float3> listRecordedShield;
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        listRecordedSword.push_back( test::ReplayBodyTestUtil::readPosition( manager.resolveGameObject( capturedSword ) ) );
        listRecordedShield.push_back( test::ReplayBodyTestUtil::readPosition( manager.resolveGameObject( capturedShield ) ) );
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
        SW_EXPECT_TRUE( test::ReplayBodyTestUtil::isSame( test::ReplayBodyTestUtil::readPosition( manager.resolveGameObject( restoredSword ) ), listRecordedSword[step] ) );
        SW_EXPECT_TRUE( test::ReplayBodyTestUtil::isSame( test::ReplayBodyTestUtil::readPosition( manager.resolveGameObject( restoredShield ) ), listRecordedShield[step] ) );
    }
    manager.endPlay();
}

/**
 * @brief [AppearanceReplayKeyTest] 결함: 물리로 떨어져 놓은 부품(`releaseDetachedPart`)은 해석에서 빠져 외형의 파생 목록에 없었고, 바디는 살아 있어
 *        리플레이 키의 물리 상태가 그 바디를 짝짓지 못했다(`PhysicsScene.SimulationStateUserDataUnmapped`).
 *        놓은 부품은 (몸, 놓은 차례)로 정체를 이어 받아 상태에 실리고, 되돌리면 복원 안에서 같은 자리에 물리로 다시 선다. 그 뒤 300 스텝이 찍은 뒤와 비트까지 같다.
 * @details 소켓 에셋이 없어 칼을 손으로 몸에 붙인 뒤 선택의 떨어진 부품(`_listDetachedPart`)으로 떨어뜨린다. 방패는 붙지 않은 채 떨어지는 해석 부품이다.
 */
SW_TEST_CASE( AppearanceReplayKeyTest, FallenPartKeyReplaysExactly )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" );   // 몸 부품이 없는 차림이다(부품 바디만 본다)
    SW_EXPECT_LOG( "CharacterAppearance.AppearancePartNoActive" ); // 소켓 에셋이 없어 조립이 부품을 붙이지 않는다
    constexpr uint32                kStepCount = 300;
    constexpr float32               kStep      = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "sword.prefab.xml" ), AppearanceReplayKeyTestUtil::makeBodyPrefab( "Sword", "0.05,0.5,0.05" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "shield.prefab.xml" ), AppearanceReplayKeyTestUtil::makeBodyPrefab( "Shield", "0.4,0.4,0.08" ) ).has_value() );
    ItemCatalog        catalog;
    AppearanceDatabase database;
    AppearanceReplayKeyTestUtil::loadKnight( catalog, database, test::ScopedScratchDomain::makeID( "sword.prefab.xml" ).str(), test::ScopedScratchDomain::makeID( "shield.prefab.xml" ).str(),
                                             R"(breakMode="Detach" impulse="0 3 1")" );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/appearancefallen.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setSourcePath( "scenes/appearancefallen.scene" );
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
    manager.update( GameSeconds{ kStep } );
    GameObject* const       pSword        = manager.resolveGameObject( pAppearance->findPartObject( hashed_string( "Blade" ) ) );
    SocketAttachmentComponent* pSwordBinding = pSword != nullptr ? pSword->getComponent<SocketAttachmentComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pSwordBinding );
    SW_REQUIRE_TRUE( pSwordBinding->attachToSocket( pKnight, hashed_string( "Grip" ), float4x4::makeTranslation( 0.6f, 1.0f, 0.0f ) ) );
    const GameObjectHandle capturedSword = pSword->getHandle();

    // 칼만 떨어뜨린다. 다시 조립이 해석에서 빠진 칼을 지우지 않고 물리로 놓는다.
    AppearanceSelection selection;
    pAppearance->captureSelection( selection );
    for ( AppearanceSlotRequest& slot : selection._listSlot )
    {
        if ( slot._slot == hashed_string( "MainHand" ) )
            slot._listDetachedPart.push_back( hashed_string( "Blade" ) );
    }
    pAppearance->applySelection( selection );
    for ( uint32 step = 0; step < 20; ++step )
    {
        manager.update( GameSeconds{ kStep } ); // 키는 칼이 떨어지는 중에 찍는다
    }
    SW_REQUIRE_TRUE( pAppearance->findPartObject( hashed_string( "Blade" ) ).isValid() == false ); // 해석 부품이 아니다
    SW_REQUIRE_TRUE( pSwordBinding->getState() == SocketBindingState::ReleasedPhysics );
    const GameObjectHandle capturedShield = pAppearance->findPartObject( hashed_string( "Board" ) );
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( capturedShield ) );

    MemoryLocalStoreBackend  store;
    AppearanceKeyTestGame    instance{ store };
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    vector<float3> listRecordedSword;
    vector<float3> listRecordedShield;
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        listRecordedSword.push_back( test::ReplayBodyTestUtil::readPosition( manager.resolveGameObject( capturedSword ) ) );
        listRecordedShield.push_back( test::ReplayBodyTestUtil::readPosition( manager.resolveGameObject( capturedShield ) ) );
    }
    for ( uint32 index = 0; index < 5; ++index )
    {
        (void)manager.createGameObject( hashed_string( "Spacer" ) ); // 되돌린 씬의 id 가 찍은 씬과 다른 차례로 매겨진다
    }

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
    const GameObject* const                   pRestored           = manager.findGameObjectByName( hashed_string( "Knight" ) );
    const CharacterAppearanceComponent* const pRestoredAppearance = pRestored != nullptr ? pRestored->getComponent<CharacterAppearanceComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pRestoredAppearance );
    vector<SpawnedChildRecord> listDerived;
    manager.getSpawnedChildren().collectAll( listDerived );
    VectorUtil::removeIf( listDerived, [pRestoredAppearance]( const SpawnedChildRecord& record )
    { return record._spawner != pRestoredAppearance->getHandle(); } );
    VectorUtil::sort( listDerived, []( const SpawnedChildRecord& lhs, const SpawnedChildRecord& rhs )
    { return lhs._key < rhs._key; } );
    SW_REQUIRE_EQUAL( listDerived.size(), size_t{ 2 } ); // 해석 부품(방패) 다음에 놓은 부품(칼)
    const GameObjectHandle restoredShield = listDerived[0]._object;
    const GameObjectHandle restoredSword  = listDerived[1]._object;
    const GameObject*      pRestoredSword = manager.resolveGameObject( restoredSword );
    SW_REQUIRE_NOT_NULL( pRestoredSword ); // 다음 프레임이 아니라 복원 안에서 섰다
    SW_EXPECT_TRUE( restoredSword.objectID() != capturedSword.objectID() );
    const SocketAttachmentComponent* pRestoredBinding = pRestoredSword->getComponent<SocketAttachmentComponent>();
    SW_REQUIRE_NOT_NULL( pRestoredBinding );
    SW_EXPECT_TRUE( pRestoredBinding->getState() == SocketBindingState::ReleasedPhysics );
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        SW_EXPECT_TRUE( test::ReplayBodyTestUtil::isSame( test::ReplayBodyTestUtil::readPosition( manager.resolveGameObject( restoredSword ) ), listRecordedSword[step] ) );
        SW_EXPECT_TRUE( test::ReplayBodyTestUtil::isSame( test::ReplayBodyTestUtil::readPosition( manager.resolveGameObject( restoredShield ) ), listRecordedShield[step] ) );
    }
    manager.endPlay();
}

/**
 * @brief [AppearanceReplayKeyTest] 결함: 프레임당 시간 상한에 걸려 갈아입기가 줄에 선 채 리플레이 키를 찍으면 선택은 새 차림인데 물리에는 옛 방패의 바디가 남아, 새 차림으로 선 복원이
 *        그 바디를 짝짓지 못하고 되돌리기를 거절했다(`PhysicsScene.SimulationStateBodyCount`). 키는 줄에 선 조립과 그것이 지운 부품의 파괴를 끝낸 뒤에 찍는다.
 */
SW_TEST_CASE( AppearanceReplayKeyTest, WaitingOutfitChangeIsFinishedBeforeKey )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" );   // 몸 부품이 없는 차림이다(부품 바디만 본다)
    SW_EXPECT_LOG( "CharacterAppearance.AppearancePartNoActive" ); // 소켓이 없어 부품이 붙지 않는다
    AppearanceCrowdFixture crowd{ false, AppearanceCrowdFixture::Outfit::LooseBodies };
    SW_REQUIRE_TRUE( crowd._listKnight.size() == AppearanceCrowdFixture::kCount );
    SW_REQUIRE_TRUE( crowd.countChanged() == 0 );
    GameObjectManager& manager = *crowd._pManager;

    MemoryLocalStoreBackend  store;
    AppearanceKeyTestGame    instance{ store };
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), manager, 1.0f / 60.0f };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    crowd.dropShields();
    SW_REQUIRE_TRUE( crowd.countChanged() < AppearanceCrowdFixture::kCount ); // 첫 기사가 이번 프레임의 시간을 다 써 나머지는 줄에 섰다
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    SW_EXPECT_TRUE( crowd.countChanged() == AppearanceCrowdFixture::kCount );
    world.stepTick();

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) ); // 옛 기사는 여기서 사라졌다 — 이름으로 다시 찾는다
    for ( const utf8* const pName : AppearanceCrowdFixture::kArrName )
    {
        const GameObject* const                   pKnight     = manager.findGameObjectByName( hashed_string( pName ) );
        const CharacterAppearanceComponent* const pAppearance = pKnight != nullptr ? pKnight->getComponent<CharacterAppearanceComponent>() : nullptr;
        SW_REQUIRE_NOT_NULL( pAppearance );
        SW_EXPECT_NOT_NULL( manager.resolveGameObject( pAppearance->findPartObject( hashed_string( "Blade" ) ) ) );
        SW_EXPECT_FALSE( pAppearance->findPartObject( hashed_string( "Board" ) ).isValid() );
    }
}

/**
 * @brief [AppearanceReplayKeyTest] 결함: 리플레이를 기록하거나 트는 틱에도 갈아입기를 벽시계로 나눠, 부품 바디가 바뀌는 틱이 기록과 재생에서 갈렸다. 그동안은 여럿이 갈아입어도 요청한 자리에서 모두 조립한다.
 */
SW_TEST_CASE( AppearanceReplayKeyTest, OutfitChangeIsNotSplitWhileReplaying )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    constexpr float32      kStep = 1.0f / 60.0f;
    AppearanceCrowdFixture crowd{ false };
    SW_REQUIRE_TRUE( crowd._listKnight.size() == AppearanceCrowdFixture::kCount );
    GameObjectManager& manager = *crowd._pManager;

    MemoryLocalStoreBackend  store;
    AppearanceKeyTestGame    instance{ store };
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), manager, kStep };
    ControlSystem&           control = ControlSystem::getOrCreate( manager );
    control.setTick( 0 );
    expected<ReplayRecorder> started = ReplayRecorder::start( 1, world, 60 );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;
    SW_REQUIRE_TRUE( control.attachReplayRecorder( recorder ) );
    SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ kStep } ) );
    crowd.update(); // 첫 키가 푼 상한을 이 프레임이 다시 정한다
    crowd.dropShields();
    SW_EXPECT_TRUE( crowd.countChanged() == AppearanceCrowdFixture::kCount );
    control.detachReplayRecorder();

    crowd.update(); // 기록이 끝나 상한이 돌아왔다
    world.stepTick();
    crowd.changeShields( hashed_string( "shield" ) );
    SW_EXPECT_TRUE( crowd.countChanged() == 0 );
}

/**
 * @brief [AppearanceSocketPartTest] 결함: 소켓 부품 갱신을 몸의 본 번호로만 건너뛰어, 주 컴포넌트 아래의 몸 메시만 움직이면(본은 그대로) 부품이 옛 자리에 남았다
 * @details 몸 유닛의 마무리는 애니메이션 평가의 게이트(`AnimationSubsystem`)처럼 `isFinishNeeded` 가 참일 때만 부른다. 몸 소켓은 프리셋의 덮어쓰기가 만든다(몸 메시 에셋 없음).
 */
SW_TEST_CASE( AppearanceSocketPartTest, PartFollowsBodyMeshMovedUnderPrimary )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    const test::ScopedScratchDomain domain;
    const utf8* const               pPartPrefab = R"(<Prefab formatVersion="0" name="Sword"><GameObject _schemaVersion="0" _name="Sword" _bActive="true"><_listComponent>)"
                                                  R"(<SceneComponent _localID="7001"/></_listComponent></GameObject></Prefab>)";
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "sword.prefab.xml" ), pPartPrefab ).has_value() );
    const string partID = test::ScopedScratchDomain::makeID( "sword.prefab.xml" ).str();

    ItemCatalog        catalog;
    AppearanceDatabase database;
    AppearanceReplayKeyTestUtil::loadKnight( catalog, database, partID, partID, "", R"(<SocketOverride name="Grip" parent="root" offset="0 0 1"/>)" );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/appearancesocket.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    GameObject* const             pKnight     = manager.createGameObject( hashed_string( "Knight" ) );
    SceneComponent* const         pRoot       = pKnight->addComponent<SceneComponent>(); // 먼저 붙인 씬 컴포넌트가 주 컴포넌트다
    SkeletalMeshComponent* const  pUnit       = pKnight->addComponent<SkeletalMeshComponent>();
    CharacterAppearanceComponent* pAppearance = pKnight->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_TRUE( pRoot != nullptr && pUnit != nullptr && pAppearance != nullptr );
    SW_REQUIRE_TRUE( pUnit->attachToComponent( pRoot, AttachRule::KeepRelative ) );
    SW_REQUIRE_TRUE( pKnight->getPrimarySceneComponent() == pRoot );
    pAppearance->setPreset( hashed_string( "Knight" ) );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    GameObject* const     pSword     = manager.resolveGameObject( pAppearance->findPartObject( hashed_string( "Blade" ) ) );
    SceneComponent* const pPartScene = pSword != nullptr ? pSword->getPrimarySceneComponent() : nullptr;
    SW_REQUIRE_NOT_NULL( pPartScene );

    const auto finishFrame = [pUnit]
    {
        pUnit->captureAnimationResult();
        if ( pUnit->isFinishNeeded() )
            pUnit->finishAnimationFrame();
    };
    finishFrame(); // 조립이 지운 포즈 번호를 맞춘다
    SW_EXPECT_NEAR( 1.0f, pPartScene->getLocalPosition()._z, 1e-5f );
    SW_EXPECT_NEAR( 0.0f, pPartScene->getLocalPosition()._y, 1e-5f );
    const uint64 revision = pUnit->getModelSpaceRevision();

    pUnit->setLocalPosition( float3{ 0.0f, -0.5f, 0.0f } ); // 모래에 빠짐(`SinkOffsetComponent`)처럼 몸 메시만 움직인다
    finishFrame();
    SW_EXPECT_EQUAL( revision, pUnit->getModelSpaceRevision() );
    SW_EXPECT_NEAR( 1.0f, pPartScene->getLocalPosition()._z, 1e-5f );
    SW_EXPECT_NEAR( -0.5f, pPartScene->getLocalPosition()._y, 1e-5f );
    manager.endPlay();
}

/**
 * @brief [AppearanceSocketPartTest] 몸 소켓에 붙은 부품이 없는 캐릭터는 포즈가 바뀌어도 게임 스레드 마무리가 없고, 소켓 자리는 마무리 없이 이번 포즈를 읽는다
 * @details 변이: 포즈가 바뀌었는지만 보면(예전 모양) 맨손인 마을 사람 200 명이 프레임마다 직렬 마무리를 돈다. 워커의 캡처가 포즈를 넘기지 않으면 소켓이 옛 자리에 남는다.
 */
SW_TEST_CASE( AppearanceSocketPartTest, CharacterWithoutSocketPartNeedsNoFinish )
{
    using Util = AppearanceReplayKeyTestUtil;
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    const test::ScopedScratchDomain domain;
    const utf8* const               pPartPrefab = R"(<Prefab formatVersion="0" name="Sword"><GameObject _schemaVersion="0" _name="Sword" _bActive="true"><_listComponent>)"
                                                  R"(<SceneComponent _localID="7001"/></_listComponent></GameObject></Prefab>)";
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "sword.prefab.xml" ), pPartPrefab ).has_value() );
    const string partID = test::ScopedScratchDomain::makeID( "sword.prefab.xml" ).str();

    ItemCatalog        catalog;
    AppearanceDatabase database;
    Util::loadKnight( catalog, database, partID, partID, "", R"(<SocketOverride name="Grip" parent="root" offset="0 0 1"/>)" );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/appearancebarehand.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    GameObject* const             pKnight     = manager.createGameObject( hashed_string( "Knight" ) );
    SkeletalMeshComponent* const  pUnit       = pKnight->addComponent<SkeletalMeshComponent>();
    CharacterAppearanceComponent* pAppearance = pKnight->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_TRUE( pUnit != nullptr && pAppearance != nullptr );
    pAppearance->setPreset( hashed_string( "Knight" ) );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    pUnit->applyExternalPose(); // 새 포즈 — 모델 공간 번호가 오른다
    pUnit->captureAnimationResult();
    SW_EXPECT_TRUE( pUnit->isFinishNeeded() ); // 칼 · 방패를 들었다
    pUnit->finishAnimationFrame();

    pAppearance->setSlotItem( hashed_string( "MainHand" ) );
    pAppearance->setSlotItem( hashed_string( "OffHand" ) );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_FALSE( pAppearance->findPartObject( hashed_string( "Blade" ) ).isValid() );
    BoneTransform root{};
    root._translation = float3{ 2.0f, 0.0f, 0.0f };
    pUnit->getLocalPose().setBoneTransform( 0, root );
    pUnit->applyExternalPose();
    pUnit->captureAnimationResult();
    SW_EXPECT_FALSE( pUnit->isFinishNeeded() );
    float4x4 grip;
    SW_REQUIRE_TRUE( pAppearance->tryGetSocketWorldTransform( hashed_string( "Grip" ), grip ) );
    SW_EXPECT_NEAR( 2.0f, grip.getTranslation()._x, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, grip.getTranslation()._z, 1e-5f );
    manager.endPlay();
}

/**
 * @brief [AppearanceSocketPartTest] 같은 차림을 다시 요청하면 조립하지 않고, 입력(슬롯 · 보임)이나 지난 산출물(부품 오브젝트 · 소켓에 붙은 자리)이 바뀌었으면 조립한다
 * @details load/appearance_churn 200 명에서 교체 프레임의 조립 200 번 가운데 50 번이 같은 차림이었고 모두 조립 전체를 다시 치렀다.
 */
SW_TEST_CASE( AppearanceSocketPartTest, SameOutfitAssemblesOnlyWhenSomethingChanged )
{
    using Util = AppearanceReplayKeyTestUtil;
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    constexpr float32               kStep = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    const utf8* const               pPartPrefab = R"(<Prefab formatVersion="0" name="Sword"><GameObject _schemaVersion="0" _name="Sword" _bActive="true"><_listComponent>)"
                                                  R"(<SceneComponent _localID="7001"/></_listComponent></GameObject></Prefab>)";
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "sword.prefab.xml" ), pPartPrefab ).has_value() );
    const string partID = test::ScopedScratchDomain::makeID( "sword.prefab.xml" ).str();

    ItemCatalog        catalog;
    AppearanceDatabase database;
    Util::loadKnight( catalog, database, partID, partID, "", R"(<SocketOverride name="Grip" parent="root" offset="0 0 1"/>)" );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/appearancesync.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    GameObject* const             pKnight     = manager.createGameObject( hashed_string( "Knight" ) );
    SkeletalMeshComponent* const  pUnit       = pKnight->addComponent<SkeletalMeshComponent>();
    CharacterAppearanceComponent* pAppearance = pKnight->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_TRUE( pUnit != nullptr && pAppearance != nullptr );
    pAppearance->setPreset( hashed_string( "Knight" ) );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ kStep } );
    const GameObjectHandle sword = pAppearance->findPartObject( hashed_string( "Blade" ) );
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( sword ) );
    // 같은 차림을 다시 요청한다 — 조립하지 않고 부품은 그대로다.
    const auto wearAgain = [pAppearance, &manager]
    {
        pAppearance->setPreset( hashed_string( "Knight" ) );
        manager.update( GameSeconds{ 1.0f / 60.0f } );
        return pAppearance->getAssembleCount();
    };
    uint32 assembleCount = pAppearance->getAssembleCount();
    SW_EXPECT_TRUE( assembleCount > 0u );
    SW_EXPECT_EQUAL( assembleCount, wearAgain() );
    SW_EXPECT_TRUE( pAppearance->findPartObject( hashed_string( "Blade" ) ).objectID() == sword.objectID() );

    // 칸을 비우면 다른 차림이다.
    pAppearance->setSlotItem( hashed_string( "OffHand" ) );
    manager.update( GameSeconds{ kStep } );
    SW_EXPECT_EQUAL( ++assembleCount, pAppearance->getAssembleCount() );
    SW_EXPECT_FALSE( pAppearance->findPartObject( hashed_string( "Board" ) ).isValid() );
    SW_EXPECT_TRUE( pAppearance->findPartObject( hashed_string( "Blade" ) ).objectID() == sword.objectID() ); // 남은 부품은 그 오브젝트를 그대로 쓴다
    SW_EXPECT_TRUE( manager.resolveGameObject( sword )->getComponent<SocketAttachmentComponent>()->getState() == SocketBindingState::Attached );
    SW_EXPECT_EQUAL( assembleCount, wearAgain() );

    // 보임이 바뀐 뒤의 요청은 한 번 조립한다.
    pAppearance->setSlotHidden( hashed_string( "MainHand" ), true );
    SW_EXPECT_EQUAL( ++assembleCount, wearAgain() );
    SW_EXPECT_EQUAL( assembleCount, wearAgain() );

    // 게임이 떼어 낸 부품은 같은 차림을 다시 입히면 다시 붙는다.
    SocketAttachmentComponent* const pBinding = manager.resolveGameObject( sword )->getComponent<SocketAttachmentComponent>();
    SW_REQUIRE_NOT_NULL( pBinding );
    SW_REQUIRE_TRUE( pBinding->release( SocketReleaseMode::Animated, float3{} ) );
    SW_EXPECT_EQUAL( ++assembleCount, wearAgain() );
    SW_EXPECT_TRUE( pBinding->getState() == SocketBindingState::Attached );

    // 누가 부품 오브젝트를 지웠으면 다시 세운다.
    manager.destroyGameObject( manager.resolveGameObject( sword ) );
    manager.update( GameSeconds{ kStep } );
    SW_EXPECT_EQUAL( ++assembleCount, wearAgain() );
    const GameObjectHandle respawnedSword = pAppearance->findPartObject( hashed_string( "Blade" ) );
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( respawnedSword ) );
    SW_EXPECT_TRUE( respawnedSword.objectID() != sword.objectID() );
    SW_EXPECT_EQUAL( assembleCount, wearAgain() );

    // 풀 반환이 부품을 걷었으면 다시 켜진 틱이 같은 차림을 다시 세운다.
    SW_EXPECT_TRUE( pAppearance->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_FALSE( pAppearance->findPartObject( hashed_string( "Blade" ) ).isValid() );
    manager.update( GameSeconds{ kStep } );
    manager.update( GameSeconds{ kStep } );
    SW_EXPECT_NOT_NULL( manager.resolveGameObject( pAppearance->findPartObject( hashed_string( "Blade" ) ) ) );
    SW_EXPECT_EQUAL( ++assembleCount, pAppearance->getAssembleCount() );
    manager.endPlay();
}

/**
 * @brief [AppearanceSocketPartTest] 여럿이 한꺼번에 갈아입으면 프레임당 시간 상한만큼씩 나눠 조립하고, 끝난 모습과 조립 수는 한 프레임에 모두 한 것과 같다
 * @details load/appearance_churn 의 200 명 동시 교체는 한 프레임에 부품 대조만 평균 3.2 ms 였다.
 */
SW_TEST_CASE( AppearanceSocketPartTest, OutfitChangeSplitAcrossFramesMatchesOneFrame )
{
    using Fixture = AppearanceCrowdFixture;
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    vector<Fixture::Look> listOneFrame;
    vector<Fixture::Look> listSplit;
    size_t                oneFrameCount = 0;
    size_t                splitCount    = 0;
    Fixture::changeOutfits( true, listOneFrame, oneFrameCount );
    Fixture::changeOutfits( false, listSplit, splitCount );
    SW_EXPECT_TRUE( oneFrameCount == 0 ); // 상한이 없으면 요청한 자리에서 모두 끝난다
    SW_EXPECT_TRUE( splitCount > 0 );
    SW_REQUIRE_TRUE( listOneFrame.size() == Fixture::kCount && listSplit.size() == Fixture::kCount );
    for ( size_t index = 0; index < Fixture::kCount; ++index )
    {
        const Fixture::Look& expected = listOneFrame[index];
        const Fixture::Look& actual   = listSplit[index];
        SW_EXPECT_TRUE( expected._bBladeAttached );
        SW_EXPECT_FALSE( expected._bBoard );
        SW_EXPECT_EQUAL( expected._assembleCount, actual._assembleCount );
        SW_EXPECT_TRUE( expected._bBladeAttached == actual._bBladeAttached );
        SW_EXPECT_TRUE( expected._bBoard == actual._bBoard );
        SW_EXPECT_TRUE( test::ReplayBodyTestUtil::isSame( expected._bladePosition, actual._bladePosition ) );
    }
}

/**
 * @brief [AppearanceSocketPartTest] 결함: 처음 입는 조립은 프레임당 시간 상한을 따르지 않아, 플레이 중에 여럿이 나타나면 모두 한 프레임에 입었다(kit_round_action 의 아홉 명이 1.4 ms).
 *        나눠 입고, 기다리는 몸은 그리지 않으며, 모두 입은 뒤 나타난다.
 */
SW_TEST_CASE( AppearanceSocketPartTest, FirstOutfitsAreSplitAndHiddenUntilWorn )
{
    using Fixture = AppearanceCrowdFixture;
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    Fixture crowd{ false };
    SW_REQUIRE_TRUE( crowd._listKnight.size() == Fixture::kCount );
    crowd.spawnKnights();
    SW_REQUIRE_TRUE( crowd._listKnight.size() == 2 * Fixture::kCount );

    const auto isHidden = []( const CharacterAppearanceComponent& knight )
    { return knight.getOwner().getComponent<SkeletalMeshComponent>()->getFadeAlpha() <= 0.0f; };
    size_t largestStep  = 0;
    size_t wornCount    = Fixture::kCount;
    size_t waitingCount = 0; // 기다리는 몸을 본 수(모든 프레임)
    for ( size_t frame = 0; frame < 6 * Fixture::kCount && wornCount < crowd._listKnight.size(); ++frame )
    {
        crowd.update();
        size_t nowWorn = 0;
        for ( const CharacterAppearanceComponent* const pKnight : crowd._listKnight )
        {
            if ( pKnight->getAssembleCount() > 0 )
            {
                ++nowWorn;
                continue;
            }
            ++waitingCount;
            SW_EXPECT_TRUE( isHidden( *pKnight ) );
        }
        largestStep = MathUtil::max( largestStep, nowWorn - wornCount );
        wornCount   = nowWorn;
    }
    SW_REQUIRE_TRUE( wornCount == crowd._listKnight.size() );
    SW_EXPECT_TRUE( waitingCount > 0 );
    SW_EXPECT_TRUE( largestStep < Fixture::kCount );
    crowd.update();
    crowd.update(); // 등장 대기는 프레임의 도착 단계가 푼다
    for ( const CharacterAppearanceComponent* const pKnight : crowd._listKnight )
    {
        const Fixture::Look look = crowd.makeLook( *pKnight );
        SW_EXPECT_TRUE( look._bBladeAttached && look._bBoard );
        SW_EXPECT_EQUAL( 1u, look._assembleCount );
        SW_EXPECT_FALSE( isHidden( *pKnight ) );
    }
}

/**
 * @brief [AppearanceSocketPartTest] 결함: 첫 차림 하나의 조립(kit_round 에서 최대 1.3 ms)은 나뉘지 않아 프레임의 시간 상한을 혼자 넘겼다. 몸과 부품을 다른 프레임에 입고, 그동안 숨는다.
 *        사이에 선택을 바꾸면 새 선택으로 한 번만 입고, 풀에 돌아가거나 상한이 없어져도 온전한 차림이 된다.
 */
SW_TEST_CASE( AppearanceSocketPartTest, FirstOutfitAssemblesBodyThenParts )
{
    using Fixture = AppearanceCrowdFixture;
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    const auto isBodyAssembled = []( const CharacterAppearanceComponent& knight )
    { return test::ReflectedFieldRead::read<AppearanceAssembleSplit>( knight, "_assembleSplit" ) == AppearanceAssembleSplit::BodyAssembled; };
    enum class Interruption : uint8
    {
        None,
        ChangeSelection,
        ReturnToPool,
        FinishNow
    };
    for ( const Interruption interruption : { Interruption::None, Interruption::ChangeSelection, Interruption::ReturnToPool, Interruption::FinishNow } )
    {
        Fixture crowd{ false };
        SW_REQUIRE_TRUE( crowd._listKnight.size() == Fixture::kCount );
        crowd.spawnKnights();
        SW_REQUIRE_TRUE( crowd._listKnight.size() == 2 * Fixture::kCount );
        CharacterAppearanceComponent& knight = *crowd._listKnight[Fixture::kCount];
        for ( size_t frame = 0; frame < 2 * Fixture::kCount && isBodyAssembled( knight ) == false; ++frame )
        {
            crowd.update();
        }
        SW_REQUIRE_TRUE( isBodyAssembled( knight ) );
        SW_EXPECT_EQUAL( 0u, knight.getAssembleCount() );
        SW_EXPECT_FALSE( knight.findPartObject( hashed_string( "Blade" ) ).isValid() );
        SW_EXPECT_TRUE( knight.getOwner().getComponent<SkeletalMeshComponent>()->getFadeAlpha() <= 0.0f );

        if ( interruption == Interruption::ChangeSelection )
        {
            knight.setSlotItem( hashed_string( "OffHand" ) );
            SW_EXPECT_FALSE( isBodyAssembled( knight ) );
        }
        else if ( interruption == Interruption::ReturnToPool )
        {
            SW_EXPECT_TRUE( knight.resetToSpawnState() == SpawnStateReset::Reset );
        }
        else if ( interruption == Interruption::FinishNow )
        {
            crowd._pManager->finishFrameSystemJobs();
            SW_EXPECT_EQUAL( 1u, knight.getAssembleCount() );
        }
        for ( size_t frame = 0; frame < 6 * Fixture::kCount; ++frame )
        {
            crowd.update();
        }
        const Fixture::Look look = crowd.makeLook( knight );
        SW_EXPECT_FALSE( isBodyAssembled( knight ) );
        SW_EXPECT_EQUAL( 1u, look._assembleCount );
        SW_EXPECT_TRUE( look._bBladeAttached );
        SW_EXPECT_TRUE( look._bBoard == ( interruption != Interruption::ChangeSelection ) );
        SW_EXPECT_TRUE( knight.getOwner().getComponent<SkeletalMeshComponent>()->getFadeAlpha() > 0.0f );
    }
}

/**
 * @brief [AppearanceSocketPartTest] 결함: 갈아입기는 새 무기의 프리팹 스폰까지 한 걸음이라(약 1.1 ms) 프레임의 시간 상한을 혼자 넘겼다. 새 부품을 먼저 세워 쉬게 하고, 그동안 지난 차림을 그대로 두고, 한 번에 바꾼다.
 * @details 준비 뒤에 선택을 되돌리면 바꾸지 않고 끝난다. 변이: 준비 걸음을 빼면 방패가 풀에 쉬는 프레임이 없고, 준비 때 해석을 걸면 방패 없이 해석의 부품 수가 바뀐다.
 */
SW_TEST_CASE( AppearanceSocketPartTest, OutfitChangePreparesNewPartBeforeSwapping )
{
    using Fixture = AppearanceCrowdFixture;
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    for ( const bool bCancels : { false, true } )
    {
        Fixture crowd{ false };
        SW_REQUIRE_TRUE( crowd._listKnight.size() == Fixture::kCount );
        CharacterAppearanceComponent& knight   = *crowd._listKnight[0];
        const hashed_string           partKey  = knight.getResolvedAppearance()._listPart[0]._asset; // 칼과 방패가 같은 프리팹이다
        SocketPartPoolSubsystem&      partPool = crowd._pManager->getSubsystem<SocketPartPoolSubsystem>();
        crowd.dropShields();
        for ( size_t frame = 0; frame < 2 * Fixture::kCount; ++frame )
        {
            crowd.update();
        }
        SW_REQUIRE_TRUE( crowd.countChanged() == Fixture::kCount );
        for ( size_t index = 0; index < Fixture::kCount; ++index )
        {
            crowd._pManager->destroyGameObject( partPool.takePart( partKey ) ); // 벗은 방패를 비워 새로 세워야 한다
        }
        SW_REQUIRE_EQUAL( 0u, partPool.countResting( partKey ) );
        const uint32           assembleCount = knight.getAssembleCount();
        const size_t           partCount     = knight.getResolvedAppearance()._listPart.size();
        const GameObjectHandle blade         = knight.findPartObject( hashed_string( "Blade" ) );

        knight.setSlotItem( hashed_string( "OffHand" ), hashed_string( "shield" ) );
        for ( size_t frame = 0; frame < Fixture::kCount && partPool.countResting( partKey ) == 0; ++frame )
        {
            crowd.update();
        }
        SW_EXPECT_EQUAL( 1u, partPool.countResting( partKey ) );
        SW_EXPECT_EQUAL( assembleCount, knight.getAssembleCount() );
        SW_EXPECT_EQUAL( partCount, knight.getResolvedAppearance()._listPart.size() );
        SW_EXPECT_FALSE( crowd.makeLook( knight )._bBoard );
        SW_EXPECT_TRUE( crowd.makeLook( knight )._bBladeAttached );

        if ( bCancels )
            knight.setSlotItem( hashed_string( "OffHand" ) );
        for ( size_t frame = 0; frame < Fixture::kCount; ++frame )
        {
            crowd.update();
        }
        SW_EXPECT_TRUE( crowd.makeLook( knight )._bBoard == ( bCancels == false ) );
        SW_EXPECT_TRUE( crowd.makeLook( knight )._bBladeAttached );
        SW_EXPECT_TRUE( knight.findPartObject( hashed_string( "Blade" ) ) == blade );
        SW_EXPECT_EQUAL( assembleCount + ( bCancels ? 0u : 1u ), knight.getAssembleCount() );
        SW_EXPECT_EQUAL( bCancels ? 1u : 0u, partPool.countResting( partKey ) );
    }
}

/** @brief [AppearanceSocketPartTest] 결함: 나눠 입는 사이에 입력이 바뀌면 늘 처음부터 다시 나눠, 프레임마다 다시 고르는 첫 차림은 영영 끝나지 않았다. 바뀐 뒤의 조립은 나누지 않는다. */
SW_TEST_CASE( AppearanceSocketPartTest, FirstOutfitRequestedEveryFrameStillFinishes )
{
    using Fixture = AppearanceCrowdFixture;
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    Fixture crowd{ false };
    crowd.spawnKnights();
    SW_REQUIRE_TRUE( crowd._listKnight.size() == 2 * Fixture::kCount );
    CharacterAppearanceComponent& knight = *crowd._listKnight[Fixture::kCount];
    for ( size_t frame = 0; frame < 2 * Fixture::kCount && knight.getAssembleCount() == 0; ++frame )
    {
        crowd.update();
        knight.setPreset( hashed_string( "Knight" ) );
    }
    SW_EXPECT_TRUE( knight.getAssembleCount() > 0 );
    SW_EXPECT_TRUE( crowd.makeLook( knight )._bBladeAttached && crowd.makeLook( knight )._bBoard );
}

/** @brief [AppearanceSocketPartTest] 결함: 첫 조립이 건 본 비율 작업을 같은 조립의 소켓 작업 등록이 풀어, 비율은 두 번째 조립부터야 걸렸다 */
SW_TEST_CASE( AppearanceSocketPartTest, FirstOutfitKeepsItsBoneProportionTask )
{
    using Util = AppearanceReplayKeyTestUtil;
    const test::ScopedScratchDomain domain;
    const utf8* const               pPartPrefab = R"(<Prefab formatVersion="0" name="Sword"><GameObject _schemaVersion="0" _name="Sword" _bActive="true"><_listComponent>)"
                                                  R"(<SceneComponent _localID="7001"/></_listComponent></GameObject></Prefab>)";
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "sword.prefab.xml" ), pPartPrefab ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "tall.bodyshape.xml" ),
                                          R"(<BodyShapeSet><Axis name="Leg.Length" min="-1" max="1" default="0"><Positive><Bone name="root" scale="1 1.1 1"/></Positive></Axis></BodyShapeSet>)" )
                         .has_value() );
    const string           partID   = test::ScopedScratchDomain::makeID( "sword.prefab.xml" ).str();
    const string           meshID   = Util::writeSkinnedTriangle( domain, "tallbody.mesh" );
    const shared_ptr<Mesh> bodyMesh = MeshCache::load( meshID, MeshCPUAccess::Keep );
    SW_REQUIRE_NOT_NULL( bodyMesh );

    ItemCatalog                               catalog;
    AppearanceDatabase                        database;
    StringBuilder<constant::buffer::kMax1024> bodyVisual;
    bodyVisual.appendFormat( R"(<ItemVisual id="tall_body"><Part name="Body" type="Skinned" mesh="%#" bodyShapes="%#"/></ItemVisual>)", meshID.c_str(),
                          test::ScopedScratchDomain::makeID( "tall.bodyshape.xml" ).str().c_str() );
    SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<CustomizationSchemaCatalog>
        <Schema id="Tall"><Slider name="Leg" min="-1" max="1" default="1"><Drive type="BoneProportion" target="Leg.Length"/></Slider></Schema>
    </CustomizationSchemaCatalog>)",
                                                           "test" ) );
    Util::loadKnight( catalog, database, partID, partID, "", R"(<SocketOverride name="Grip" parent="root" offset="0 0 1"/>)", R"(schema="Tall" body="tall_body")", bodyVisual.c_str() );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/appearanceproportion.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();
    GameObject* const  pKnight = manager.createGameObject( hashed_string( "Knight" ) );
    SW_REQUIRE_NOT_NULL( pKnight->addComponent<SkeletalMeshComponent>() );
    CharacterAppearanceComponent* const pAppearance = pKnight->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_NOT_NULL( pAppearance );
    pAppearance->setPreset( hashed_string( "Knight" ) );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_EQUAL( 1u, pAppearance->getAssembleCount() );
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<bool>( *pAppearance, "_bProportionTask" ) );
    manager.endPlay();
}

/** @brief [AppearanceSocketPartTest] 부품이 적은 렌더 깃발은 그 부품의 메시에만 걸리고, 깃발을 적지 않은 같은 프리팹의 부품으로 바꾸면 저작한 값이다 — 풀에서 꺼낸 부품도 남의 깃발을 받지 않는다 */
SW_TEST_CASE( AppearanceSocketPartTest, PartRenderFlagsDoNotLeakToTheNextPart )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    DressedKnightFixture knight;
    const string         partID = knight.writePrefab( "sword.prefab.xml", R"(<Prefab formatVersion="0" name="Sword"><GameObject _schemaVersion="0" _name="Sword" _bActive="true"><_listComponent>)"
                                                                          R"(<MeshComponent _localID="7001"/></_listComponent></GameObject></Prefab>)" );
    StringBuilder<constant::buffer::kMax256> darkVisual;
    darkVisual.appendFormat( R"(<ItemVisual id="sword_dark"><Part name="Blade" type="SocketPrefab" prefab="%#" socket="Grip"><Render castShadow="false"/></Part></ItemVisual>)", partID.c_str() );
    AppearanceReplayKeyTestUtil::loadKnight( knight._catalog, knight._database, partID, partID, "", DressedKnightFixture::kGripSocket, "", darkVisual.c_str() );
    knight.open();
    knight.start();
    const auto castsShadow = [&knight]()
    {
        const GameObject* const pBlade = knight.findPart( "Blade" );
        SW_EXPECT_NOT_NULL( pBlade );
        return pBlade != nullptr && pBlade->getComponent<MeshComponent>()->getRenderFlags()._bCastShadow;
    };
    SW_REQUIRE_TRUE( castsShadow() );
    for ( uint32 round = 0; round < 2; ++round ) // 둘째 바퀴는 두 부품 모두 풀에서 꺼낸다
    {
        knight.applyVisual( "MainHand", "sword_dark" );
        SW_EXPECT_FALSE( castsShadow() );
        knight.applyVisual( "MainHand", "sword_visual" );
        SW_EXPECT_TRUE( castsShadow() );
    }
}

/** @brief [AppearanceSocketPartTest] `Debris` 부품은 물리로 놓이며 파괴 컴포넌트가 피해를 받고, 프리팹에 파괴 컴포넌트가 없으면 오류를 남기고 통째로 떨어진다 */
SW_TEST_CASE( AppearanceSocketPartTest, DebrisPartBreaksWhenItFallsOff )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" );        // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    SW_EXPECT_LOG( "CharacterAppearance.DebrisWithoutFracture" );       // 둘째 기사의 칼이다
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" );       // 파괴 프로필 없이 붙인다 — 조각내기가 아니라 피해가 닿았는지만 본다
    for ( const bool bHasFracture : { true, false } )
    {
        DressedKnightFixture knight;
        const string         partID = knight.writePrefab( "sword.prefab.xml", AppearanceReplayKeyTestUtil::makeBodyPrefab( "Sword", "0.05,0.5,0.05" ) );
        AppearanceReplayKeyTestUtil::loadKnight( knight._catalog, knight._database, partID, partID, R"(breakMode="Debris" breakStrain="250")", DressedKnightFixture::kGripSocket );
        knight.open();
        knight.start();
        GameObject* const pBlade = knight.findPart( "Blade" );
        SW_REQUIRE_NOT_NULL( pBlade );
        const FractureComponent* const pFracture = bHasFracture ? pBlade->addComponent<FractureComponent>() : nullptr;
        SW_REQUIRE_TRUE( bHasFracture == ( pFracture != nullptr ) );

        knight.applyVisual( "MainHand", "sword_visual", "Blade" );
        SW_EXPECT_NULL( knight.findPart( "Blade" ) ); // 해석 부품이 아니다
        SW_EXPECT_TRUE( pBlade->getComponent<SocketAttachmentComponent>()->getState() == SocketBindingState::ReleasedPhysics );
        SW_EXPECT_TRUE( pFracture == nullptr || pFracture->hasPendingDamage() ); // 파쇄 에셋이 없어 받은 피해가 줄에 남는다
    }
}

/** @brief [AppearanceSocketPartTest] `Sever` 부품은 떨어지며 덮은 몸 영역을 같은 오브젝트의 절단 컴포넌트에 자르라고 넘긴다. 절단 컴포넌트가 없으면 오류다 */
SW_TEST_CASE( AppearanceSocketPartTest, SeverPartAsksTheBodyToCutItsRegion )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" );      // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    SW_EXPECT_LOG( "SkeletalDismemberment.SeverUnknownRegion" );      // 영역 표가 없는 몸이다 — 자르기 자체는 SkeletalDismembermentTest 가 본다
    SW_EXPECT_LOG( "CharacterAppearance.SeverWithoutDismemberment" ); // 둘째 기사
    for ( const bool bCanSever : { true, false } )
    {
        DressedKnightFixture knight;
        const string         partID = knight.writePrefab( "sword.prefab.xml", AppearanceReplayKeyTestUtil::makeBodyPrefab( "Sword", "0.05,0.5,0.05" ) );
        AppearanceReplayKeyTestUtil::loadKnight( knight._catalog, knight._database, partID, partID, R"(breakMode="Sever" severRegion="Arm")", DressedKnightFixture::kGripSocket );
        knight.open();
        if ( bCanSever )
        {
            SkeletalDismembermentComponent* const pCut = knight._pKnight->addComponent<SkeletalDismembermentComponent>();
            SW_REQUIRE_NOT_NULL( pCut );
            test::ReflectedFieldRead::edit<hashed_string>( *pCut, "_severedSurfaceChannel" ) = hashed_string( "Blood" );
        }
        knight.start();
        GameObject* const pBlade = knight.findPart( "Blade" );
        SW_REQUIRE_NOT_NULL( pBlade );
        knight.applyVisual( "MainHand", "sword_visual", "Blade" );
        SW_EXPECT_TRUE( pBlade->getComponent<SocketAttachmentComponent>()->getState() == SocketBindingState::ReleasedPhysics );
    }
}

/** @brief [AppearanceSocketPartTest] 굽을 신으면 캡슐이 굽만큼 커지고 벗으면 되돌아온다 */
SW_TEST_CASE( AppearanceSocketPartTest, HeelsRaiseTheCapsuleUntilTakenOff )
{
    using Util = AppearanceReplayKeyTestUtil;
    DressedKnightFixture knight;
    const string         partID = knight.writePrefab( "sword.prefab.xml", R"(<Prefab formatVersion="0" name="Sword"><GameObject _schemaVersion="0" _name="Sword" _bActive="true"><_listComponent>)"
                                                                          R"(<SceneComponent _localID="7001"/></_listComponent></GameObject></Prefab>)" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( knight._domain.makeDiskPath( "heel.bodyshape.xml" ), R"(<BodyShapeSet footLiftAxis="Heel.Height"><Axis name="Heel.Height" min="0" max="0.12" default="0"/></BodyShapeSet>)" ).has_value() );
    const string           meshID   = Util::writeSkinnedTriangle( knight._domain, "heelbody.mesh" );
    const shared_ptr<Mesh> bodyMesh = MeshCache::load( meshID, MeshCPUAccess::Keep );
    SW_REQUIRE_NOT_NULL( bodyMesh );
    StringBuilder<constant::buffer::kMax512> visuals;
    visuals.appendFormat( R"(<ItemVisual id="heel_body"><Part name="Body" type="Skinned" mesh="%#" bodyShapes="%#"/></ItemVisual><ItemVisual id="heels"><BodyChannel name="Heel.Height" value="0.1" blend="Max"/></ItemVisual>)",
                          meshID.c_str(), test::ScopedScratchDomain::makeID( "heel.bodyshape.xml" ).str().c_str() );
    Util::loadKnight( knight._catalog, knight._database, partID, partID, "", DressedKnightFixture::kGripSocket, R"(body="heel_body")", visuals.c_str() );
    knight.open();
    const CharacterControllerComponent* const pController = knight._pKnight->addComponent<CharacterControllerComponent>();
    SW_REQUIRE_NOT_NULL( pController );
    knight.start();
    const float32 baseHeight = pController->getScaledCapsuleHeight();

    knight.applyVisual( "OffHand", "heels" );
    SW_EXPECT_NEAR( baseHeight + 0.1f, pController->getScaledCapsuleHeight(), 1.0e-4f );
    knight.applyVisual( "OffHand", "shield_visual" );
    SW_EXPECT_NEAR( baseHeight, pController->getScaledCapsuleHeight(), 1.0e-4f );
}

/** @brief [AppearanceSocketPartTest] 몸이 받지 못하는 채널(`<Unsupported>`)을 꼭 쓰는(`required`) 아이템은 끼지 못하고, 같은 채널을 꼭 쓰지는 않는 아이템은 낀다 */
SW_TEST_CASE( AppearanceSocketPartTest, RequiredChannelRefusesTheBodyWithoutIt )
{
    DressedKnightFixture knight;
    SW_REQUIRE_TRUE( FileUtil::writeFile( knight._domain.makeDiskPath( "plain.bodyshape.xml" ), R"(<BodyShapeSet><Unsupported name="Tail.Curl"/></BodyShapeSet>)" ).has_value() );
    const string           meshID   = AppearanceReplayKeyTestUtil::writeSkinnedTriangle( knight._domain, "plainbody.mesh" );
    const shared_ptr<Mesh> bodyMesh = MeshCache::load( meshID, MeshCPUAccess::Keep );
    SW_REQUIRE_NOT_NULL( bodyMesh );
    SW_REQUIRE_TRUE( knight._catalog.loadFromDetachedText( R"(<ItemCatalog>
        <Item id="tail_ring" category="Armor" slot="OffHand" maxStack="1" weight="1" visual="tail_ring_visual"/>
        <Item id="tail_ribbon" category="Armor" slot="OffHand" maxStack="1" weight="1" visual="tail_ribbon_visual"/>
    </ItemCatalog>)",
                                                           "test" ) );
    SW_REQUIRE_TRUE( knight._database.loadSectionFromDetachedText( R"(<SlotCatalog><Slot name="MainHand"/><Slot name="OffHand"/></SlotCatalog>)", "test" ) );
    StringBuilder<constant::buffer::kMax1024> visuals;
    visuals.appendFormat( R"(<ItemVisualCatalog>
        <ItemVisual id="plain_body"><Part name="Body" type="Skinned" mesh="%#" bodyShapes="%#"/></ItemVisual>
        <ItemVisual id="tail_ring_visual"><BodyChannel name="Tail.Curl" value="1" required="true"/></ItemVisual>
        <ItemVisual id="tail_ribbon_visual"><BodyChannel name="Tail.Curl" value="1"/></ItemVisual>
    </ItemVisualCatalog>)",
                          meshID.c_str(), test::ScopedScratchDomain::makeID( "plain.bodyshape.xml" ).str().c_str() );
    SW_REQUIRE_TRUE( knight._database.loadSectionFromDetachedText( visuals.view(), "test" ) );
    SW_REQUIRE_TRUE( knight._database.loadSectionFromDetachedText( R"(<CharacterAppearanceCatalog><CharacterAppearance id="Knight" body="plain_body" bodyType="Male" bodyShape="Average"/></CharacterAppearanceCatalog>)", "test" ) );
    SW_REQUIRE_TRUE( AppearanceDatabaseTestAccess::finishLoad( knight._database, knight._catalog ) );
    knight.open();
    CharacterEquipmentComponent* const pBag = knight._pKnight->addComponent<CharacterEquipmentComponent>();
    SW_REQUIRE_NOT_NULL( pBag );
    knight.start();

    SW_REQUIRE_TRUE( pBag->giveItem( "tail_ring", 1 ) == InventoryCommandResult::Ok );
    SW_REQUIRE_TRUE( pBag->giveItem( "tail_ribbon", 1 ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( pBag->equipItem( 0, "OffHand" ) == InventoryCommandResult::Refused );
    SW_EXPECT_EQUAL( 1, pBag->countItem( hashed_string( "tail_ring" ) ) ); // 가방에 그대로다
    SW_EXPECT_TRUE( pBag->equipItem( 1, "OffHand" ) == InventoryCommandResult::Ok );
}

/** @brief [AppearanceSocketPartTest] 여럿의 몸 메시가 한꺼번에 준비되면 짓기 내기를 프레임마다 하나씩 나누고(상한보다 길다), 상한이 없으면 한 프레임에 모두 낸다. 어느 쪽이든 모두 걸린다. */
SW_TEST_CASE( AppearanceSocketPartTest, MeshBuildsAreSplitAcrossFrames )
{
    size_t oneFrameStart = 0;
    size_t splitStart    = 0;
    AppearanceCrowdFixture::buildBodyMeshes( true, oneFrameStart );
    AppearanceCrowdFixture::buildBodyMeshes( false, splitStart );
    SW_EXPECT_TRUE( oneFrameStart == AppearanceCrowdFixture::kCount );
    SW_EXPECT_TRUE( splitStart == 1 );
}

/**
 * @brief [AppearanceSocketPartTest] 결함: 프레임당 시간 상한에 걸린 줄에서 새 조립이 짓던 메시를 늘 버려, 줄 한 바퀴보다 자주 갈아입는 캐릭터는 메시를 영영 걸지 못했다
 *        (load/appearance_churn 이 교체를 이어 가는 동안). 매 프레임 갈아입어도 시작한 메시는 걸리고, 멈추면 줄이 빈다.
 */
SW_TEST_CASE( AppearanceSocketPartTest, OutfitChangedEveryFrameStillGetsItsMesh )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceDrivesBodyShape" ); // 체형 데이터가 없는 몸이다(채널은 차림 키를 바꾸는 데만 쓴다)
    AppearanceCrowdFixture crowd{ false, AppearanceCrowdFixture::Outfit::SkinnedBody };
    SW_REQUIRE_TRUE( crowd._listKnight.size() == AppearanceCrowdFixture::kCount );
    const auto isStable = [&crowd]()
    {
        crowd.update();
        return crowd.isMeshAwaited() == false;
    };
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( isStable ) );

    // 조립은 기다리는 메시가 없거나, 지난 프레임까지 낸 짓기를 이번 차례가 걸고 난 뒤에만 한다. 짓기를 내지도 못한 채 다시 조립하면 기다리던 메시를 버린 것이다.
    // 짓기를 버려도 `isBuildStarted` 가 내려가므로 그것만 보면 건 것과 가리지 못한다.
    float32        height       = 0.0f;
    uint32         droppedCount = 0;
    vector<uint32> listAppliedCount( AppearanceCrowdFixture::kCount, 0u );
    SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&crowd, &height, &droppedCount, &listAppliedCount]()
    {
        height += 1.0f; // 값이 늘 달라 차례가 올 때마다 다른 차림이다(씨앗은 고르는 것이 없는 프리셋이면 같은 차림이다)
        vector<uint32> listAssembleCount;
        vector<uint8>  listAwaiting;
        vector<uint8>  listStarted;
        for ( CharacterAppearanceComponent* const pKnight : crowd._listKnight )
        {
            listAssembleCount.push_back( pKnight->getAssembleCount() );
            listAwaiting.push_back( pKnight->meshAssembly().isAwaiting() ? SW_TRUE : SW_FALSE );
            listStarted.push_back( pKnight->meshAssembly().isBuildStarted() ? SW_TRUE : SW_FALSE );
            pKnight->setRuntimeBodyChannel( hashed_string( "height" ), height );
        }
        crowd.update();
        bool bAllApplied = true;
        for ( size_t index = 0; index < crowd._listKnight.size(); ++index )
        {
            const bool bAssembled = crowd._listKnight[index]->getAssembleCount() != listAssembleCount[index];
            if ( bAssembled && listAwaiting[index] == SW_TRUE )
                ++( listStarted[index] == SW_TRUE ? listAppliedCount[index] : droppedCount );
            bAllApplied = bAllApplied && listAppliedCount[index] >= 2;
        }
        return bAllApplied || droppedCount != 0;
    } ) );
    SW_EXPECT_EQUAL( 0u, droppedCount );
    SW_EXPECT_TRUE( test::TestRunner::waitUntil( isStable ) );
}

/**
 * @brief [AppearanceSocketPartTest] 결함: 옷을 갈아입으면 옛 옷을 바로 지워, 새 메시를 짓는 동안(첫 굽기 100 ~ 240 ms) 옷 밑을 잘라 낸 몸의 구멍이 보였다.
 *        새 메시가 걸릴 때까지 옛 옷을 그리고 새 옷은 숨기며, 걸리는 프레임에 함께 바꾼다. 그 사이 옛 옷으로 돌아오면 같은 오브젝트를 쓰고, 벗기만 해도 몸이 바뀔 때까지 그린다.
 */
SW_TEST_CASE( AppearanceSocketPartTest, OldClothesStayUntilTheNewMeshIsApplied )
{
    SkinnedOutfitFixture outfit;
    outfit.select( "red" );
    outfit.waitMeshes();
    const GameObjectHandle red = outfit.findPart( "Red" );
    SW_REQUIRE_TRUE( outfit.isShown( red ) );

    outfit.select( "blue" );
    SW_REQUIRE_TRUE( outfit.isMeshAwaited() );
    const GameObjectHandle blue = outfit.findPart( "Blue" );
    SW_REQUIRE_TRUE( blue.isValid() );
    SW_EXPECT_FALSE( outfit.findPart( "Red" ).isValid() ); // 지금 차림의 부품은 새 옷이다
    SW_EXPECT_TRUE( outfit.isShown( red ) );
    SW_EXPECT_FALSE( outfit.isShown( blue ) );
    outfit._knight._pAppearance->setPartsVisible( false ); // 물러나는 옷도 보임을 따른다
    SW_EXPECT_FALSE( outfit.isShown( red ) );
    outfit._knight._pAppearance->setPartsVisible( true );
    SW_EXPECT_TRUE( outfit.isShown( red ) );
    SW_EXPECT_FALSE( outfit.isShown( blue ) );

    outfit.select( "red" );
    SW_EXPECT_TRUE( outfit.findPart( "Red" ) == red );
    SW_EXPECT_TRUE( outfit.isShown( red ) );
    outfit.waitMeshes();
    SW_EXPECT_TRUE( outfit.isShown( red ) );

    outfit.select( "blue" );
    outfit.waitMeshes();
    SW_EXPECT_NULL( outfit._knight._pManager->resolveGameObject( red ) );
    const GameObjectHandle worn = outfit.findPart( "Blue" );
    SW_EXPECT_TRUE( outfit.isShown( worn ) );

    outfit.select( "shield_visual" );
    SW_EXPECT_TRUE( outfit.isShown( worn ) );
    outfit.waitMeshes();
    SW_EXPECT_NULL( outfit._knight._pManager->resolveGameObject( worn ) );
}

/** @brief [AppearanceSocketPartTest] 합친 옷도 새 합친 메시가 걸릴 때까지 옛 구간을 그리고, 걸기 전에 떼어 없는 구간을 찾지 않는다. 맨몸에 처음 합치는 옷을 입혀도 몸이 사라지지 않는다 */
SW_TEST_CASE( AppearanceSocketPartTest, OldMergedClothesStayUntilTheNewMeshIsApplied )
{
    SW_EXPECT_LOG( "CharacterMeshLOD.LevelNotReduced" ); // 삼각형 하나짜리 구간은 더 줄지 않는다
    SkinnedOutfitFixture          outfit;
    CharacterAppearanceComponent& appearance = *outfit._knight._pAppearance;
    test::ReflectedFieldRead::write( appearance, "_bMergeParts", true );
    appearance.onPropertyChanged( appearance.getTypeInfo()->requireCodeProperty( hashed_string( "_bMergeParts" ) ).getPropertyName() );
    outfit.waitMeshes();

    outfit.select( "red" );
    SW_REQUIRE_TRUE( outfit.isMeshAwaited() );
    SW_EXPECT_TRUE( outfit._knight._pKnight->getComponent<SkeletalMeshComponent>()->getFadeAlpha() > 0.0f );
    outfit.waitMeshes();
    SW_REQUIRE_TRUE( outfit.isSectionShown( "OffHand.Red" ) );

    outfit.select( "blue" );
    SW_REQUIRE_TRUE( outfit.isMeshAwaited() );
    SW_EXPECT_TRUE( outfit.isSectionShown( "OffHand.Red" ) );
    outfit.waitMeshes();
    SW_EXPECT_FALSE( outfit.isSectionShown( "OffHand.Red" ) );
    SW_EXPECT_TRUE( outfit.isSectionShown( "OffHand.Blue" ) );
}

/** @brief [AppearanceSocketPartTest] 줄에 선 갈아입기는 지난 차림을 그리며 새 선택을 답하고, 거듭 요청해도 한 번만 조립하며, 그 사이 풀에 돌아가거나 지워져도 안전하다 */
SW_TEST_CASE( AppearanceSocketPartTest, WaitingOutfitChangeFollowsItsCharacter )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(소켓과 부품만 본다)
    AppearanceCrowdFixture crowd{ false };
    SW_REQUIRE_TRUE( crowd._listKnight.size() == AppearanceCrowdFixture::kCount );
    CharacterAppearanceComponent& pooled    = *crowd._listKnight[1];
    CharacterAppearanceComponent& destroyed = *crowd._listKnight[2];
    CharacterAppearanceComponent& waiting   = *crowd._listKnight[3];
    const uint32                  before    = waiting.getAssembleCount();
    crowd.dropShields();
    SW_REQUIRE_TRUE( pooled.findPartObject( hashed_string( "Board" ) ).isValid() ); // 첫 기사가 이번 프레임의 시간을 다 썼다
    SW_REQUIRE_TRUE( destroyed.findPartObject( hashed_string( "Board" ) ).isValid() );
    SW_REQUIRE_TRUE( waiting.findPartObject( hashed_string( "Board" ) ).isValid() );

    AppearanceSelection selection;
    waiting.captureSelection( selection );
    const AppearanceSlotRequest* const pOffHand = VectorUtil::findBy<&AppearanceSlotRequest::_slot>( selection._listSlot, hashed_string( "OffHand" ) );
    SW_REQUIRE_NOT_NULL( pOffHand );
    SW_EXPECT_TRUE( pOffHand->_itemID.empty() ); // 그리는 것은 지난 차림이어도 선택은 새것이다 — 이것을 고쳐 입혀도 방패가 돌아오지 않는다
    waiting.setPreset( hashed_string( "Knight" ) );
    waiting.setPreset( hashed_string( "Knight" ) );

    SW_EXPECT_TRUE( pooled.resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_FALSE( pooled.findPartObject( hashed_string( "Blade" ) ).isValid() );
    crowd._pManager->destroyGameObject( &destroyed.getOwner() );
    crowd._listKnight.erase( crowd._listKnight.begin() + 2 );
    for ( size_t frame = 0; frame < 2 * AppearanceCrowdFixture::kCount; ++frame )
    {
        crowd.update();
    }
    for ( const CharacterAppearanceComponent* const pKnight : crowd._listKnight )
    {
        const AppearanceCrowdFixture::Look look = crowd.makeLook( *pKnight );
        SW_EXPECT_TRUE( look._bBladeAttached );
        SW_EXPECT_FALSE( look._bBoard );
        SW_EXPECT_EQUAL( before + 1u, look._assembleCount );
    }
}

/** @brief [AppearanceSocketPartTest] 미리 읽을 소켓 프리팹은 부품과 변형의 프리팹을 처음 나온 순서로 한 번씩만 담고, 다른 종류의 부품은 담지 않는다 */
SW_TEST_CASE( AppearanceSocketPartTest, SocketPrefabsAreCollectedOnce )
{
    AppearanceDatabase database;
    SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<ItemVisualCatalog>
        <ItemVisual id="gun"><Part name="Gun" type="SocketPrefab" prefab="rifle.prefab" socket="Grip"><Variant name="Long" prefab="rifle_long.prefab"/></Part></ItemVisual>
        <ItemVisual id="copy"><Part name="Gun" type="SocketPrefab" prefab="rifle.prefab" socket="Grip"/></ItemVisual>
        <ItemVisual id="cap"><Part name="Cap" type="Sprite" sprite="cap.sprite.xml" socket="Grip"/></ItemVisual>
    </ItemVisualCatalog>)",
                                                           "test" ) );
    vector<hashed_string> listPrefab;
    database.collectSocketPrefabs( listPrefab );
    SW_REQUIRE_TRUE( listPrefab.size() == 2 );
    SW_EXPECT_TRUE( listPrefab[0] == hashed_string( "rifle.prefab" ) );
    SW_EXPECT_TRUE( listPrefab[1] == hashed_string( "rifle_long.prefab" ) );
}

/** @brief [AppearanceReplayKeyTest] 결함: 쓰는 아이템은 소비만 되고 `useEffect` 를 거는 곳이 없었다. 쓰면 캐릭터에 이펙트가 걸리고, 걸 수 없으면 아이템이 남는다. */
SW_TEST_CASE( AppearanceReplayKeyTest, UsingAnItemAppliesItsEffectOrKeepsIt )
{
    SW_EXPECT_LOG( "CharacterEquipment.UseEffectUnavailable" );
    ItemCatalog        catalog;
    AppearanceDatabase database;
    AppearanceReplayKeyTestUtil::loadKnight( catalog, database, "sword.prefab.xml", "shield.prefab.xml", "" );
    AbilityCatalog abilities;
    SW_REQUIRE_TRUE( abilities.loadFromDetachedText( R"(<AbilityCatalog><AbilityEffect id="GE_Marked" durationPolicy="Infinite"/></AbilityCatalog>)", "test" ) );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/appearanceuse.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager&           manager = *pScene->getObjectManager();
    GameObject* const            pKnight = manager.createGameObject( hashed_string( "Knight" ) );
    CharacterEquipmentComponent* pBag    = pKnight->addComponent<CharacterEquipmentComponent>();
    SW_REQUIRE_NOT_NULL( pBag );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_EXPECT_TRUE( pBag->giveItem( "ghost_item_nobody_defines", 1 ) == InventoryCommandResult::Refused ); // 이름 표에 없는 글은 어느 아이템도 아니다
    SW_REQUIRE_TRUE( pBag->giveItem( "potion", 2 ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( pBag->equipItem( 0, "SlotNobodyDefines" ) == InventoryCommandResult::InvalidSlot ); // 모르는 칸 이름은 "받는 칸을 고른다" 로 읽히지 않는다
    SW_EXPECT_TRUE( pBag->useItem( 0 ) == InventoryCommandResult::Refused ); // 어빌리티 시스템이 없다
    SW_EXPECT_EQUAL( CharacterEquipmentComponentTestAccess::findBagSlotCount( *pBag, 0 ).value_or( 0 ), 2 );

    AbilitySystemComponent* pAbility = pKnight->addComponent<AbilitySystemComponent>();
    SW_REQUIRE_NOT_NULL( pAbility );
    pAbility->setCatalog( &abilities );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( pBag->useItem( 0 ) == InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( CharacterEquipmentComponentTestAccess::findBagSlotCount( *pBag, 0 ).value_or( 0 ), 1 );
    SW_EXPECT_EQUAL( pAbility->effects().getCount(), 1u );
    manager.endPlay();
}

/** @brief [AppearanceReplayKeyTest] 결함: 줍기 명령은 이름만 맞으면 맵 어디의 픽업이든 주웠다. 손 닿는 거리 밖이면 거절하고 픽업은 그대로다. */
SW_TEST_CASE( AppearanceReplayKeyTest, PickUpCommandRefusesItemsOutOfReach )
{
    ItemCatalog        catalog;
    AppearanceDatabase database;
    AppearanceReplayKeyTestUtil::loadKnight( catalog, database, "sword.prefab.xml", "shield.prefab.xml", "" );
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/pickupreach.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();
    GameObject* const  pKnight = manager.createGameObject( hashed_string( "Knight" ) );
    SW_REQUIRE_NOT_NULL( pKnight->addComponent<SceneComponent>() );
    CharacterEquipmentComponent* const pBag  = pKnight->addComponent<CharacterEquipmentComponent>();
    GameObject* const                  pPile = manager.createGameObject( hashed_string( "Pile" ) );
    SceneComponent* const              pSpot = pPile->addComponent<SceneComponent>();
    PickupComponent* const             pItem = pPile->addComponent<PickupComponent>();
    SW_REQUIRE_TRUE( pBag != nullptr && pSpot != nullptr && pItem != nullptr );
    test::ReflectedFieldRead::write<float32>( *pBag, "_pickupReach", 3.0f );
    InventorySlot potion;
    potion._itemID = hashed_string( "potion" );
    potion._count  = 2;
    PickupComponentTestAccess::setItem( *pItem, potion );
    pSpot->setWorldPosition( float3{ 3.5f, 0.0f, 0.0f } );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_EXPECT_TRUE( pBag->pickUpItem( "Pile" ) == InventoryCommandResult::OutOfReach );
    SW_EXPECT_EQUAL( 0, pBag->countItem( hashed_string( "potion" ) ) );
    SW_EXPECT_EQUAL( 2, pItem->getItem()._count );
    pSpot->setWorldPosition( float3{ 2.5f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( pBag->pickUpItem( "Pile" ) == InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 2, pBag->countItem( hashed_string( "potion" ) ) );
    // 길들이기의 먹이처럼 가방에서 값을 치르는 쪽은 주인의 형식을 모르고 계약으로 쓴다(조종자 가방이 없는 서버 폰도 치른다).
    IItemCollector* const pCollector = IItemCollector::findForTarget( *pKnight );
    SW_REQUIRE_NOT_NULL( pCollector );
    SW_EXPECT_FALSE( pCollector->consumeItem( hashed_string( "potion" ), 3 ) );
    SW_EXPECT_TRUE( pCollector->consumeItem( hashed_string( "potion" ), 1 ) );
    SW_EXPECT_EQUAL( 1, pCollector->countItem( hashed_string( "potion" ) ) );
    manager.endPlay();
}

SW_TEST_FILE_END()
