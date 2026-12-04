// OverworldGameModeTest — 마을 판의 대화 다시 잇기: 대화 진행은 주민의 러너가 싣고, 판은 복원 뒤 첫 걸음에서 러너가 열어 둔 대화를 다시 잡는다(nogpu).
#include "pch.h"

#include "Engine/Dialogue/DialogueGraphAsset.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/TileMap/TileMapComponent.h"
#include "Engine/TileMap/TileMapXMLData.h"
#include "Engine/TileMap/TileSetAsset.h"

#include "Game/Framework/Kits/Feature/World/Overworld/Component/OverworldGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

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

        /** @brief 판 칸 하나의 주소입니다(씬 데이터가 채우는 칸이라 공개 쓰기 함수가 없다). 없으면 nullptr 입니다. */
        template <typename T>
        static T* findField( OverworldGameModeComponent& gameMode, const utf8* pName )
        {
            const PropertyInfo* pInfo = OverworldGameModeComponent::StaticType()->findPropertyInHierarchy( hashed_string( pName ) );
            return pInfo != nullptr ? pInfo->getValuePointer<T>( static_cast<void*>( &gameMode ) ) : nullptr;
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
                if ( _pGameMode == nullptr || pTileSet->loadFromDetachedText( kTileSetXML, "<test>" ) == false || map.resetTiles( 4, 4 ) == false )
                    return false;
                map._tileSetPath = "<test>";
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

                GameObjectHandle*        pGroundField = findField<GameObjectHandle>( *_pGameMode, "_ground" );
                GameObjectHandle*        pHeroField   = findField<GameObjectHandle>( *_pGameMode, "_hero" );
                hashed_string*           pButton      = findField<hashed_string>( *_pGameMode, "_interactButton" );
                OverworldTileMoverRules* pRules       = findField<OverworldTileMoverRules>( *_pGameMode, "_moverSettings" );
                if ( pGroundField == nullptr || pHeroField == nullptr || pButton == nullptr || pRules == nullptr )
                    return false;
                *pGroundField          = pGround->getHandle();
                *pHeroField            = pHero->getHandle();
                *pButton               = hashed_string( "Interact" );
                pRules->_moveDeadZone  = 0.3f;
                pRules->_encounterRate = 0.0f;
                pRules->_stepSeconds   = Duration::fromMilliseconds( 200 );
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
    Archive gameModeArchive;
    saved._pGameMode->writeState( gameModeArchive );
    vector<uint8> gameModeBytes;
    gameModeArchive.writeData( gameModeBytes );
    Archive runnerArchive;
    saved._pRunner->writeState( runnerArchive );
    vector<uint8> runnerBytes;
    runnerArchive.writeData( runnerBytes );

    // 새 씬에 둘 다 시작 전에 받는다(세이브 불러오기). 디렉터가 러너보다 먼저 시작해 복원 때는 러너가 아직 대화 밖이다.
    Internal::Town restored;
    SW_REQUIRE_TRUE( restored.build() );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, vector<uint8>( gameModeBytes ) );
    ComponentStateCodec::restoreComponent( *restored._pRunner, vector<uint8>( runnerBytes ) );
    restored._manager.beginPlay();
    SW_REQUIRE_TRUE( restored._pGameMode->isStarted() );
    SW_EXPECT_TRUE( restored._pRunner->getState() == DialogueRunnerState::ShowingDialogue );
    restored._manager.update( Internal::kFrame );
    SW_EXPECT_TRUE( restored._pGameMode->isTalking() );

    // 제자리 복원(되감기): 러너가 대화를 닫은 판이면 앞 대화 상대를 버린다.
    restored._pRunner->stopDialogue();
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( gameModeBytes ) );
    restored._manager.update( Internal::kFrame );
    SW_EXPECT_FALSE( restored._pGameMode->isTalking() );

    saved._manager.endPlay();
    restored._manager.endPlay();
}
