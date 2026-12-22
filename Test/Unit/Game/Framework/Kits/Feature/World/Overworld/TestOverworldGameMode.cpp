// OverworldGameModeTest — 마을 판의 대화 다시 잇기(러너가 열어 둔 대화를 복원 뒤 첫 걸음에서 다시 잡는다), 워프 도착 칸, 조우 미니게임 필수 검사(nogpu).
#include "pch.h"

#include "Engine/Dialogue/DialogueGraphAsset.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/TileMap/TileMapComponent.h"
#include "Engine/TileMap/TileMapXMLData.h"
#include "Engine/TileMap/TileSetAsset.h"

#include "Game/Framework/Kits/Feature/World/Overworld/Component/OverworldGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Serialization/Serializer/StateIOTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"

SW_TEST_FILE_BEGIN( TestOverworldGameMode )

using namespace sw;

namespace
{
    struct TestOverworldGameModeInternal
    {
        static constexpr float32 kFrame = 1.0f / 60.0f;

        /** @brief 칸 한 변 1 미터, 벽 브러시 하나인 타일셋입니다(`TileMapCollisionTest` 와 같은 글). */
        static constexpr const utf8* kTileSetXML = "<TileSet atlas=\"engine/textures/test/quadrants.dds\" columns=\"4\" rows=\"4\" tileSize=\"1\">"
                                                   "  <Tile name=\"wall\" cell=\"0\" solid=\"true\"/>"
                                                   "</TileSet>";
        /** @brief 땅 맵의 에셋 id 입니다(워프 도착이 맞춰 보는 값 — 파일은 읽지 않는다). */
        static constexpr const utf8* kMapPath = "test/overworld/town.tilemap.xml";

        /** @brief Start → 줄 하나 → 끝인 대화입니다. */
        static DialogueGraphAsset makeGreeting()
        {
            DialogueGraphAsset graph{};
            DialogueAssetNode  start{};
            start._id   = 1;
            start._type = DialogueAssetNodeKind::Start;
            DialogueAssetNode line{};
            line._id   = 2;
            line._type = DialogueAssetNodeKind::Dialogue;
            line._text = "Hello";
            DialogueAssetNode end{};
            end._id         = 3;
            end._type       = DialogueAssetNodeKind::End;
            graph._listNode = { start, line, end };
            graph._listLink.push_back( DialogueAssetLink{ 1, DialogueGraphAsset::encodePin( 1, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetIn ) } );
            graph._listLink.push_back( DialogueAssetLink{ 2, DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 3, DialogueGraphAsset::kPinOffsetIn ) } );
            return graph;
        }

        /**
         * @brief 4 x 4 땅, 주인공, (2, 0) 칸의 주민, 판 디렉터를 세운 씬입니다. 디렉터를 먼저 세워 러너보다 먼저 시작한다(복원 순서의 나쁜 쪽).
         * @details 요구 검사는 케이스 본문에서 하므로 준비가 끝났는지는 `build` 의 값으로 알린다.
         */
        struct Town
        {
            GameObjectManager           _manager;
            OverworldGameModeComponent* _pGameMode{ nullptr };
            DialogueRunnerComponent*    _pRunner{ nullptr };

            [[nodiscard]] bool build()
            {
                GameObject* pDirector = _manager.createGameObject( hashed_string( "Director" ) );
                _pGameMode            = pDirector != nullptr ? pDirector->addComponent<OverworldGameModeComponent>() : nullptr;

                shared_ptr<TileSetAsset> pTileSet = make_shared<TileSetAsset>();
                TileMapXMLData           map;
                const bool               bMapReady = _pGameMode != nullptr && pTileSet->loadFromDetachedText( kTileSetXML, "<test>" ) && map.resetTiles( 4, 4 );
                if ( bMapReady == false )
                    return false;
                map._tileSetPath = "<test>";
                map._sourcePath  = kMapPath;
                (void)map.setTileBrush( 3, 3, "wall" ); // 칸은 맵 안이다
                GameObject* pGround = _manager.createGameObject( hashed_string( "Ground" ) );
                if ( pGround == nullptr || pGround->addComponent<SceneComponent>() == nullptr )
                    return false;
                TileMapComponent* pTiles = pGround->addComponent<TileMapComponent>();
                if ( pTiles == nullptr )
                    return false;
                pTiles->setMaterialPath( "guid:fc92c1367e380a5e52809d5824e9bdbf" );
                pTiles->setTileMapData( map, std::move( pTileSet ) );

                GameObject*    pHero = _manager.createGameObject( hashed_string( "Hero" ) );
                PawnComponent* pPawn = pHero != nullptr ? pHero->addComponent<PawnComponent>() : nullptr;
                if ( pPawn == nullptr )
                    return false;
                pPawn->setButtonNames( { hashed_string( "Interact" ) } );

                GameObject*     pVillager = _manager.createGameObject( hashed_string( "Villager" ) );
                SceneComponent* pSpot     = pVillager != nullptr ? pVillager->addComponent<SceneComponent>() : nullptr;
                _pRunner                  = pVillager != nullptr ? pVillager->addComponent<DialogueRunnerComponent>() : nullptr;
                if ( pSpot == nullptr || _pRunner == nullptr )
                    return false;
                pSpot->teleportTo( float3{ 2.5f, -0.5f, 0.0f } ); // 칸 (2, 0) — 행은 -Y 로 자란다
                _pRunner->setGraph( makeGreeting() );

                // 판 칸은 씬 데이터가 채워 공개 쓰기 함수가 없다.
                GameObjectHandle*        pGroundField = PropertyTestUtil::findValue<GameObjectHandle>( *_pGameMode, "_ground" );
                GameObjectHandle*        pHeroField   = PropertyTestUtil::findValue<GameObjectHandle>( *_pGameMode, "_hero" );
                hashed_string*           pButton      = PropertyTestUtil::findValue<hashed_string>( *_pGameMode, "_interactButton" );
                OverworldTileMoverRules* pRules       = PropertyTestUtil::findValue<OverworldTileMoverRules>( *_pGameMode, "_moverSettings" );
                const bool               bAllFound = pGroundField != nullptr && pHeroField != nullptr && pButton != nullptr && pRules != nullptr;
                if ( bAllFound == false )
                    return false;
                *pGroundField          = pGround->getHandle();
                *pHeroField            = pHero->getHandle();
                *pButton               = hashed_string( "Interact" );
                pRules->_moveDeadZone  = 0.3f;
                pRules->_encounterRate = 0.0f;
                pRules->_step   = Duration::fromMilliseconds( 200 );
                return true;
            }
        };
    };
} // namespace

/** @brief [OverworldGameModeTest] 러너가 줄을 보이는 중에 뜬 판을 다시 열면 첫 걸음에서 그 주민과의 대화로 다시 잇는다. 러너가 대화 밖이면 대화 밖이다 */
SW_TEST_CASE( OverworldGameModeTest, RestoredTownRelinksTheTalkTheRunnerCarried )
{
    using Internal = TestOverworldGameModeInternal;
    Internal::Town saved;
    SW_REQUIRE_TRUE( saved.build() );
    saved._manager.beginPlay();
    SW_REQUIRE_TRUE( saved._pGameMode->isStarted() );
    SW_REQUIRE_TRUE( saved._pRunner->startDialogue() );
    SW_REQUIRE_TRUE( saved._pRunner->getState() == DialogueRunnerState::ShowingDialogue );
    vector<uint8>       gameModeBytes = StateIOTestUtil::computeStateBytes( *saved._pGameMode );
    const vector<uint8> runnerBytes   = StateIOTestUtil::computeStateBytes( *saved._pRunner );

    // 새 씬에 둘 다 시작 전에 받는다(세이브 불러오기). 디렉터가 러너보다 먼저 시작해 복원 때는 러너가 아직 대화 밖이다.
    Internal::Town restored;
    SW_REQUIRE_TRUE( restored.build() );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, vector<uint8>( gameModeBytes ) );
    ComponentStateCodec::restoreComponent( *restored._pRunner, vector<uint8>( runnerBytes ) );
    restored._manager.beginPlay();
    SW_REQUIRE_TRUE( restored._pGameMode->isStarted() );
    SW_EXPECT_TRUE( restored._pRunner->getState() == DialogueRunnerState::ShowingDialogue );
    restored._manager.update( GameSeconds{ Internal::kFrame } );
    SW_EXPECT_TRUE( restored._pGameMode->isTalking() );

    // 제자리 복원(되감기): 러너가 대화를 닫은 판이면 앞 대화 상대를 버린다.
    restored._pRunner->stopDialogue();
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( gameModeBytes ) );
    restored._manager.update( GameSeconds{ Internal::kFrame } );
    SW_EXPECT_FALSE( restored._pGameMode->isTalking() );

    saved._manager.endPlay();
    restored._manager.endPlay();
}

/** @brief [OverworldGameModeTest] 다른 맵에서 워프해 온 주인공은 그 맵의 판에서만 도착 칸에 선다. 다른 맵 · 막힌 칸이면 스폰 칸에 남는다 */
SW_TEST_CASE( OverworldGameModeTest, WarpArrivalPlacesTheHeroOnlyOnItsMapsWalkableTile )
{
    using Internal = TestOverworldGameModeInternal;
    SW_EXPECT_LOG( "OverworldGameMode.ArrivalMapMismatch" );
    SW_EXPECT_LOG( "OverworldGameMode.WarpTargetNotWalkable" );
    Internal::Town town;
    SW_REQUIRE_TRUE( town.build() );
    SW_EXPECT_FALSE( town._pGameMode->arriveAt( Internal::kMapPath, int2{ 1, 2 } ) ); // 판이 열리기 전이다
    town._manager.beginPlay();
    SW_REQUIRE_TRUE( town._pGameMode->isStarted() );
    const int2 spawn{ town._pGameMode->getHeroTileX(), town._pGameMode->getHeroTileY() };

    SW_EXPECT_FALSE( town._pGameMode->arriveAt( "test/overworld/cave.tilemap.xml", int2{ 1, 2 } ) );
    SW_EXPECT_FALSE( town._pGameMode->arriveAt( Internal::kMapPath, int2{ 3, 3 } ) ); // 벽 칸
    SW_EXPECT_FALSE( town._pGameMode->arriveAt( Internal::kMapPath, int2{ 2, 0 } ) ); // 주민이 선 칸
    SW_EXPECT_EQUAL( spawn._x, town._pGameMode->getHeroTileX() );
    SW_EXPECT_EQUAL( spawn._y, town._pGameMode->getHeroTileY() );

    SW_REQUIRE_TRUE( town._pGameMode->arriveAt( Internal::kMapPath, int2{ 1, 2 } ) );
    SW_EXPECT_EQUAL( 1, town._pGameMode->getHeroTileX() );
    SW_EXPECT_EQUAL( 2, town._pGameMode->getHeroTileY() );
    SW_EXPECT_FALSE( town._pGameMode->isHeroWalking() );
    town._manager.endPlay();
}

/** @brief [OverworldGameModeTest] 조우율이 0 보다 큰데 전투 미니게임이 비었으면 판을 열지 않는다(조우가 들어갈 곳이 없다) */
SW_TEST_CASE( OverworldGameModeTest, EncounterRateWithoutMinigameRefusesToStart )
{
    using Internal = TestOverworldGameModeInternal;
    SW_EXPECT_LOG( "OverworldGameMode.EncounterNoMinigame" );
    Internal::Town town;
    SW_REQUIRE_TRUE( town.build() );
    OverworldTileMoverRules* pRules = PropertyTestUtil::findValue<OverworldTileMoverRules>( *town._pGameMode, "_moverSettings" );
    SW_REQUIRE_TRUE( pRules != nullptr );
    pRules->_encounterRate = 0.5f;
    town._manager.beginPlay();
    SW_EXPECT_FALSE( town._pGameMode->isStarted() );
    town._manager.endPlay();

    Internal::Town battleTown;
    SW_REQUIRE_TRUE( battleTown.build() );
    OverworldTileMoverRules* pBattleRules = PropertyTestUtil::findValue<OverworldTileMoverRules>( *battleTown._pGameMode, "_moverSettings" );
    hashed_string*           pMinigame    = PropertyTestUtil::findValue<hashed_string>( *battleTown._pGameMode, "_encounterMinigame" );
    SW_REQUIRE_TRUE( pBattleRules != nullptr && pMinigame != nullptr );
    pBattleRules->_encounterRate = 0.5f;
    *pMinigame                   = hashed_string( "classicjrpg" );
    battleTown._manager.beginPlay();
    SW_EXPECT_TRUE( battleTown._pGameMode->isStarted() );
    battleTown._manager.endPlay();
}

/** @brief [OverworldGameModeTest] 이동 의도는 서버 월드에서만 판의 주인공을 걷게 한다. 접속한 클라이언트의 월드는 칸을 바꾸지 않는다(워프 · 조우가 걷기에서 난다) */
SW_TEST_CASE( OverworldGameModeTest, OnlyTheAuthorityWorldWalksTheHero )
{
    using Internal = TestOverworldGameModeInternal;
    for ( const NetPeerRole role : { NetPeerRole::Client, NetPeerRole::Server } )
    {
        Internal::Town          town;
        SceneNetLinkTestBinding link( town._manager, role );
        SW_REQUIRE_TRUE( town.build() );
        IntentTrackControllerComponent* pTrack = town._manager.createGameObject( hashed_string( "Track" ) )->addComponent<IntentTrackControllerComponent>();
        town._manager.beginPlay();
        SW_REQUIRE_TRUE( town._pGameMode->isStarted() );
        GameObject* const pHero = town._manager.findGameObjectByName( hashed_string( "Hero" ) );
        SW_REQUIRE_TRUE( pHero != nullptr && pTrack != nullptr );

        ControlIntent right;
        right._move = float2{ 1.0f, 0.0f };
        pTrack->play( *pHero->getComponent<PawnComponent>(), vector<ControlIntent>( 4, right ), false );
        town._manager.update( GameSeconds{ Internal::kFrame } );
        town._manager.update( GameSeconds{ Internal::kFrame } );
        SW_EXPECT_EQUAL( role == NetPeerRole::Server, town._pGameMode->isHeroWalking() );
        town._manager.endPlay();
    }
}

SW_TEST_FILE_END()
