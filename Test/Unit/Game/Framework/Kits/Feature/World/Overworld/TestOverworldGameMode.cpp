// OverworldGameModeTest — 마을 판의 대화 다시 잇기(러너가 열어 둔 대화를 복원 뒤 첫 걸음에서 다시 잡는다), 워프 도착 칸, 조우 미니게임 필수 검사(nogpu).
#include "pch.h"

#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/Rendering/Visual/2D/SpriteFlashComponent.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/TileMap/TileMapComponent.h"
#include "Engine/World/TileMap/TileMapData.h"
#include "Engine/World/TileMap/TileSetAsset.h"

#include "Game/Framework/Kits/Feature/World/Overworld/Component/OverworldGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/World/TileMap/TileMapComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestOverworldGameMode )

using namespace sw;

namespace
{
    struct OverworldGameModeTestInternal
    {
        static constexpr float32 kFrame = 1.0f / 60.0f;

        /** @brief 칸 한 변 1 미터, 벽 브러시 하나인 타일셋입니다(`TileMapCollisionTest` 와 같은 글). */
        static constexpr const utf8* kTileSetXML = "<TileSet atlas=\"dev/engine/textures/test/quadrants.dds\" columns=\"4\" rows=\"4\" tileSize=\"1\">"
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
            start._type = DialogueAssetNodeType::Start;
            DialogueAssetNode line{};
            line._id   = 2;
            line._type = DialogueAssetNodeType::Dialogue;
            line._text = "Hello";
            DialogueAssetNode end{};
            end._id         = 3;
            end._type       = DialogueAssetNodeType::End;
            graph._listNode = { start, line, end };
            graph._listLink.push_back( DialogueAssetLink{ 1, DialogueGraphAsset::encodePin( 1, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetIn ) } );
            graph._listLink.push_back( DialogueAssetLink{ 2, DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 3, DialogueGraphAsset::kPinOffsetIn ) } );
            return graph;
        }

        /** @brief Start → 선택 → 첫 줄은 바로 끝, 둘째 줄은 대사(노드 4) 하나 뒤에 끝인 대화입니다. */
        static DialogueGraphAsset makeQuestion()
        {
            DialogueGraphAsset graph{};
            DialogueAssetNode  start{};
            start._id   = 1;
            start._type = DialogueAssetNodeType::Start;
            DialogueAssetNode ask{};
            ask._id         = 2;
            ask._type       = DialogueAssetNodeType::Choice;
            ask._text       = "Where?";
            ask._listChoice = { "Leave", "Stay" };
            DialogueAssetNode end{};
            end._id   = 3;
            end._type = DialogueAssetNodeType::End;
            DialogueAssetNode line{};
            line._id        = 4;
            line._type      = DialogueAssetNodeType::Dialogue;
            line._text      = "Then stay";
            graph._listNode = { start, ask, end, line };
            graph._listLink.push_back( DialogueAssetLink{ 1, DialogueGraphAsset::encodePin( 1, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetIn ) } );
            graph._listLink.push_back( DialogueAssetLink{ 2, DialogueGraphAsset::encodeChoicePin( 2, 0 ), DialogueGraphAsset::encodePin( 3, DialogueGraphAsset::kPinOffsetIn ) } );
            graph._listLink.push_back( DialogueAssetLink{ 3, DialogueGraphAsset::encodeChoicePin( 2, 1 ), DialogueGraphAsset::encodePin( 4, DialogueGraphAsset::kPinOffsetIn ) } );
            graph._listLink.push_back( DialogueAssetLink{ 4, DialogueGraphAsset::encodePin( 4, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 3, DialogueGraphAsset::kPinOffsetIn ) } );
            return graph;
        }

        /**
         * @brief 4 x 4 땅, 주인공, (2, 0) 칸의 주민, 판 디렉터를 세운 씬입니다. 디렉터를 먼저 세워 러너보다 먼저 시작한다(복원 순서의 나쁜 쪽).
         * @details 요구 검사는 케이스 본문에서 하므로 준비가 끝났는지는 `populate` 의 값으로 알린다.
         */
        struct Town
        {
            GameObjectManager           _manager;
            OverworldGameModeComponent* _pGameMode{ nullptr };
            DialogueRunnerComponent*    _pRunner{ nullptr };
            PawnComponent*              _pHeroPawn{ nullptr };

            [[nodiscard]] bool populate()
            {
                GameObject* pDirector = _manager.createGameObject( hashed_string( "Director" ) );
                _pGameMode            = pDirector != nullptr ? pDirector->addComponent<OverworldGameModeComponent>() : nullptr;

                shared_ptr<TileSetAsset> pTileSet = make_shared<TileSetAsset>();
                TileMapData           map;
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
                TileMapComponentTestAccess::setTileMapData( *pTiles, map, std::move( pTileSet ) );

                GameObject*    pHero = _manager.createGameObject( hashed_string( "Hero" ) );
                PawnComponent* pPawn = pHero != nullptr ? pHero->addComponent<PawnComponent>() : nullptr;
                if ( pPawn == nullptr )
                    return false;
                pPawn->setButtonNames( { hashed_string( "Interact" ) } );
                _pHeroPawn = pPawn;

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

        /** @brief 선택지를 묻는 주민의 마을과, 그 주민 앞 칸 (2, 1) 에 서서 원격 조종자의 의도로 움직이는 주인공입니다. */
        struct QuestionTown
        {
            Town                       _town;
            RemoteControllerComponent* _pRemote{ nullptr };
            Subscription               _choiceView{}; ///< 선택 화면 대신 거는 구독
            uint32                     _inputTick{ 0 };

            [[nodiscard]] bool populate( bool bChoiceView )
            {
                if ( _town.populate() == false )
                    return false;
                _town._pRunner->setGraph( makeQuestion() );
                if ( bChoiceView )
                    _choiceView = _town._pRunner->registerDialogueChoices( SW_DELEGATE_METHOD( OnDialogueChoicesDelegate, &QuestionTown::onChoices, this ) );
                _pRemote = RemoteControllerComponent::spawnForConnection( _town._manager, hashed_string( "Remote" ), 0, *_town._pHeroPawn );
                if ( _pRemote == nullptr )
                    return false;
                _town._manager.beginPlay();
                return _town._pGameMode->isStarted() && _town._pGameMode->arriveAt( kMapPath, int2{ 2, 1 } );
            }

            void onChoices( const vector<string>& /*listChoice*/ ) {}

            /** @brief 이동 축 @p move 와 상호작용 누름을 담은 의도로 한 프레임을 돕니다. */
            void step( const float2& move, bool bInteract )
            {
                ControlIntent intent;
                intent._move = move;
                if ( bInteract )
                    intent.addTrigger( 0, 0.0f, 0.0f, ControlViewTick::makePresent() );
                _pRemote->receiveIntent( _inputTick++, intent );
                _town._manager.update( GameSeconds{ kFrame } );
            }

            /** @brief 위의 주민을 보고 말을 겁니다. */
            void talk()
            {
                step( float2{ 0.0f, 1.0f }, false ); // 주민이 선 칸이라 막히고 위를 본다
                step( float2{}, true );
            }
        };
    };
} // namespace

/** @brief [OverworldGameModeTest] 러너가 줄을 보이는 중에 뜬 판을 다시 열면 첫 걸음에서 그 주민과의 대화로 다시 잇는다. 러너가 대화 밖이면 대화 밖이다 */
SW_TEST_CASE( OverworldGameModeTest, RestoredTownRelinksTheTalkTheRunnerCarried )
{
    using Internal = OverworldGameModeTestInternal;
    Internal::Town saved;
    SW_REQUIRE_TRUE( saved.populate() );
    saved._manager.beginPlay();
    SW_REQUIRE_TRUE( saved._pGameMode->isStarted() );
    SW_REQUIRE_TRUE( saved._pRunner->startDialogue() );
    SW_REQUIRE_TRUE( saved._pRunner->getState() == DialogueRunnerState::ShowingDialogue );
    vector<uint8>       gameModeBytes = StateBytesTestUtil::computeStateBytes( *saved._pGameMode );
    const vector<uint8> runnerBytes   = StateBytesTestUtil::computeStateBytes( *saved._pRunner );

    // 새 씬에 둘 다 시작 전에 받는다(세이브 불러오기). 디렉터가 러너보다 먼저 시작해 복원 때는 러너가 아직 대화 밖이다.
    Internal::Town restored;
    SW_REQUIRE_TRUE( restored.populate() );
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

/** @brief [OverworldGameModeTest] 선택 화면이 걸린 주민이 물으면 고를 때까지 걷지도 넘기지도 못하고, 고른 줄의 대사로 이어져 끝난 뒤 다시 걷는다 */
SW_TEST_CASE( OverworldGameModeTest, ChoiceHoldsTheHeroUntilALineIsPicked )
{
    using Internal = OverworldGameModeTestInternal;
    Internal::QuestionTown fixture;
    SW_REQUIRE_TRUE( fixture.populate( true ) );
    const OverworldGameModeComponent& gameMode = *fixture._town._pGameMode;
    DialogueRunnerComponent&          runner   = *fixture._town._pRunner;
    const int32* const                pShown   = PropertyTestUtil::findValue<int32>( *fixture._town._pGameMode, "_shownLineCount" );
    const int32* const                pEnded   = PropertyTestUtil::findValue<int32>( *fixture._town._pGameMode, "_finishedTalkCount" );
    SW_REQUIRE_TRUE( pShown != nullptr && pEnded != nullptr );

    fixture.talk();
    SW_REQUIRE_TRUE( runner.getState() == DialogueRunnerState::WaitingForChoice );
    SW_EXPECT_TRUE( gameMode.isTalking() );
    SW_EXPECT_EQUAL( 1, *pShown );
    for ( int32 frame = 0; frame < 30; ++frame ) // 상호작용 잠금과 한 걸음(각 12 프레임)보다 길다
    {
        fixture.step( float2{ 1.0f, 0.0f }, false );
    }
    fixture.step( float2{}, true );
    SW_EXPECT_EQUAL( 2, gameMode.getHeroTileX() );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::WaitingForChoice );
    SW_EXPECT_EQUAL( 1, *pShown ); // 고르는 중의 누름은 줄로 세지 않는다

    SW_REQUIRE_TRUE( runner.selectChoice( 1 ) );
    fixture.step( float2{}, false );
    SW_EXPECT_EQUAL( 4u, runner.getCurrentNodeID() );
    SW_EXPECT_TRUE( gameMode.isTalking() );
    fixture.step( float2{}, true );
    fixture.step( float2{}, false );
    SW_EXPECT_FALSE( gameMode.isTalking() );
    SW_EXPECT_EQUAL( 1, *pEnded );

    for ( int32 frame = 0; frame < 30 && gameMode.getHeroTileX() == 2; ++frame )
    {
        fixture.step( float2{ 1.0f, 0.0f }, false );
    }
    SW_EXPECT_EQUAL( 3, gameMode.getHeroTileX() );
    fixture._town._manager.endPlay();
}

/** @brief [OverworldGameModeTest] 고른 줄이 바로 대화를 끝내면 다음 걸음이 대화를 닫고 한 번만 센다 */
SW_TEST_CASE( OverworldGameModeTest, ChoiceThatEndsTheDialogueClosesTheTalkOnce )
{
    using Internal = OverworldGameModeTestInternal;
    Internal::QuestionTown fixture;
    SW_REQUIRE_TRUE( fixture.populate( true ) );
    const int32* const pEnded = PropertyTestUtil::findValue<int32>( *fixture._town._pGameMode, "_finishedTalkCount" );
    SW_REQUIRE_TRUE( pEnded != nullptr );
    fixture.talk();
    SW_REQUIRE_TRUE( fixture._town._pRunner->selectChoice( 0 ) );
    fixture.step( float2{}, false );
    fixture.step( float2{}, false );
    SW_EXPECT_FALSE( fixture._town._pGameMode->isTalking() );
    SW_EXPECT_EQUAL( 1, *pEnded );
    fixture._town._manager.endPlay();
}

/** @brief [OverworldGameModeTest] 선택 화면이 없는 주민이 물으면 오류로 알리고 대화를 닫는다(열어 두면 주인공이 멈춘다) */
SW_TEST_CASE( OverworldGameModeTest, ChoiceWithoutAViewClosesTheTalk )
{
    using Internal = OverworldGameModeTestInternal;
    SW_EXPECT_LOG( "OverworldGameMode.VillagerAsksChoiceBut" );
    Internal::QuestionTown fixture;
    SW_REQUIRE_TRUE( fixture.populate( false ) );
    fixture.talk();
    SW_EXPECT_TRUE( fixture._town._pRunner->getState() == DialogueRunnerState::Idle );
    SW_EXPECT_FALSE( fixture._town._pGameMode->isTalking() );
    fixture._town._manager.endPlay();
}

/** @brief [OverworldGameModeTest] 다른 맵에서 워프해 온 주인공은 그 맵의 판에서만 도착 칸에 선다. 다른 맵 · 막힌 칸이면 스폰 칸에 남는다 */
SW_TEST_CASE( OverworldGameModeTest, WarpArrivalPlacesTheHeroOnlyOnItsMapsWalkableTile )
{
    using Internal = OverworldGameModeTestInternal;
    SW_EXPECT_LOG( "OverworldGameMode.ArrivalMapMismatch" );
    SW_EXPECT_LOG( "OverworldGameMode.WarpTargetNotWalkable" );
    Internal::Town town;
    SW_REQUIRE_TRUE( town.populate() );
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

/** @brief [OverworldGameModeTest] 타격 번쩍임만 단 표적(허수아비)도 상호작용 상대라 선 칸에 걸어 들어가지 못한다 */
SW_TEST_CASE( OverworldGameModeTest, FlashTargetBlocksItsTile )
{
    using Internal = OverworldGameModeTestInternal;
    SW_EXPECT_LOG( "OverworldGameMode.WarpTargetNotWalkable" );
    Internal::Town town;
    SW_REQUIRE_TRUE( town.populate() );
    GameObject* pTarget = town._manager.createGameObject( hashed_string( "Scarecrow" ) );
    SW_REQUIRE_NOT_NULL( pTarget );
    SceneComponent* pSpot = pTarget->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pSpot );
    SW_REQUIRE_NOT_NULL( pTarget->addComponent<SpriteFlashComponent>() );
    pSpot->teleportTo( float3{ 1.5f, -0.5f, 0.0f } ); // 칸 (1, 0)
    town._manager.beginPlay();
    SW_REQUIRE_TRUE( town._pGameMode->isStarted() );
    SW_EXPECT_FALSE( town._pGameMode->arriveAt( Internal::kMapPath, int2{ 1, 0 } ) );
    town._manager.endPlay();
}

/** @brief [OverworldGameModeTest] 조우율이 0 보다 큰데 전투 미니게임이 비었으면 판을 열지 않는다(조우가 들어갈 곳이 없다) */
SW_TEST_CASE( OverworldGameModeTest, EncounterRateWithoutMinigameRefusesToStart )
{
    using Internal = OverworldGameModeTestInternal;
    SW_EXPECT_LOG( "OverworldGameMode.EncounterNoMinigame" );
    Internal::Town town;
    SW_REQUIRE_TRUE( town.populate() );
    OverworldTileMoverRules* pRules = PropertyTestUtil::findValue<OverworldTileMoverRules>( *town._pGameMode, "_moverSettings" );
    SW_REQUIRE_TRUE( pRules != nullptr );
    pRules->_encounterRate = 0.5f;
    town._manager.beginPlay();
    SW_EXPECT_FALSE( town._pGameMode->isStarted() );
    town._manager.endPlay();

    Internal::Town battleTown;
    SW_REQUIRE_TRUE( battleTown.populate() );
    OverworldTileMoverRules* pBattleRules = PropertyTestUtil::findValue<OverworldTileMoverRules>( *battleTown._pGameMode, "_moverSettings" );
    hashed_string*           pMinigame    = PropertyTestUtil::findValue<hashed_string>( *battleTown._pGameMode, "_encounterMinigame" );
    SW_REQUIRE_TRUE( pBattleRules != nullptr && pMinigame != nullptr );
    pBattleRules->_encounterRate = 0.5f;
    *pMinigame                   = hashed_string( "classicjrpg" );
    battleTown._manager.beginPlay();
    SW_EXPECT_TRUE( battleTown._pGameMode->isStarted() );
    battleTown._manager.endPlay();
}

SW_TEST_FILE_END()
