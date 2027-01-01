// FishingGameModeTest — 낚시 대회 디렉터: 명령은 판이 열린 동안만 받고, 가만히 있으면 지고, 상대보다 무겁게 잡으면 이기며, 도중 상태는 다른 디렉터로 왕복한다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Sports/Fishing/Component/FishingGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Sports/Fishing/FishingCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchPack.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestFishingGameMode )

using namespace sw;

namespace
{
    // 첫 카탈로그의 상대는 잡고, 둘째의 상대는 입질을 늘 놓친다.
    constexpr const utf8* kFastRivalXML = R"(<Fishing>
  <Rules timeLimit="20" season="Spring" hour="8" rain="false" chargeTime="1" biteWindow="0.5" recastDelay="0.5"/>
  <Rod castDistance="10" reelSpeed="5" runSpeed="1" tiredPull="1" hookTension="0.5" easeRate="1" slackTension="0.1" slackTime="0.5"/>
  <Zone id="near" fromDistance="0" depth="0" minBiteDelay="0.2" maxBiteDelay="0.4" minSize="0" maxSize="1"/>
  <Rival id="mira" castPower="0.2" castError="0" reactionTime="0.1" reactionError="0" easeTension="0.9" reelTension="0.3"/>
</Fishing>)";
    constexpr const utf8* kSlowRivalXML  = R"(<Fishing>
  <Rules timeLimit="20" season="Spring" hour="8" rain="false" chargeTime="1" biteWindow="0.5" recastDelay="0.5"/>
  <Rod castDistance="10" reelSpeed="5" runSpeed="1" tiredPull="1" hookTension="0.5" easeRate="1" slackTension="0.1" slackTime="0.5"/>
  <Zone id="near" fromDistance="0" depth="0" minBiteDelay="0.2" maxBiteDelay="0.4" minSize="0" maxSize="1"/>
  <Rival id="mira" castPower="0.2" castError="0" reactionTime="5" reactionError="0" easeTension="0.9" reelTension="0.3"/>
</Fishing>)";
    constexpr const utf8* kFishXML         = R"(<ItemCatalog><Item id="glasscarp"><Fish/><FishFight minGram="100" maxGram="200" strength="0.1" stamina="5"/></Item></ItemCatalog>)";
    constexpr const utf8* kFishPath        = "definitions/fishing_match/shore.items.xml";
    constexpr float32     kStep            = constant::time::kDefaultFixedStepSeconds;
    constexpr int32       kMatchSteps    = 1220; ///< 대회 20 초를 조금 넘는 걸음

    /** @brief 대회 데이터를 건 게임 범위와 물고기 파일을 선언한 임시 팩입니다. 테스트 본문이 `ScopedGameScope` 로 겁니다. */
    struct FishingGameModeFixture
    {
        test::ScopedScratchPack _pack{};
        FishingCatalog          _catalog{};
        RecordingSoundPlayer    _soundPlayer{};
        SubsystemCollection     _scope{};

        [[nodiscard]] bool setUp( const utf8* pCatalogXML )
        {
            (void)_pack.getDomain().makeDiskFolder( "definitions/fishing_match" ); // 폴더만 만든다
            return FileUtil::writeFile( _pack.getDomain().makeDiskPath( kFishPath ), kFishXML ).has_value() && _pack.declareData( { kFishPath } ) && _catalog.loadFromDetachedText( pCatalogXML, "FishingGameModeTest" ) &&
                   _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const FishingCatalog>( &_catalog );
        }

        static FishingGameModeComponent* addDirector( GameObjectManager& manager )
        {
            FishingGameModeComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<FishingGameModeComponent>();
            const bool                bSet      = pDirector != nullptr && PropertyTestUtil::applyText( *pDirector, "_itemDataPath", test::ScopedScratchDomain::makeID( kFishPath ).str() ) &&
                              PropertyTestUtil::applyText( *pDirector, "_resultHold", "1000" );
            return bSet ? pDirector : nullptr; // 결과 유지 시간이 길어 미니게임 흐름이 없는 테스트가 끝내기를 부르지 않는다
        }

        /** @brief 한 마리를 낚을 때까지 사람의 버튼을 누릅니다. 던지는 세기는 0.3 이고 물고기가 약해 감기만 해도 낚인다. */
        static void catchOne( GameObjectManager& manager, FishingGameModeComponent& director )
        {
            constexpr float32 kCastPower = 0.3f;
            for ( int32 stepIndex = 0; stepIndex < kMatchSteps; ++stepIndex )
            {
                const FishingParticipant& participant = director.getMatch().getParticipants()[static_cast<size_t>( FishingGameModeComponent::kLocalPlayer )];
                if ( participant._catchCount > 0 )
                    break;
                const bool bCharging = participant._phase == FishingPhase::Idle || ( participant._phase == FishingPhase::Charging && participant._charge < kCastPower );
                const bool bHeld     = bCharging || participant._phase == FishingPhase::Fighting || participant._bite.isOpen();
                (void)director.submitPlayerInput( bHeld ); // 판이 도는 동안만 돈다
                manager.update( GameSeconds{ kStep } );
            }
            (void)director.submitPlayerInput( false );
        }

        static void runOut( GameObjectManager& manager )
        {
            for ( int32 stepIndex = 0; stepIndex < kMatchSteps; ++stepIndex )
            {
                manager.update( GameSeconds{ kStep } );
            }
        }
    };
} // namespace

/** @brief [FishingGameModeTest] 판이 열리기 전의 명령은 거절하고, 아무것도 누르지 않은 판은 상대가 이겨 진다 */
SW_TEST_CASE( FishingGameModeTest, IdlePlayerLoses )
{
    FishingGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kFastRivalXML ) );
    game::ScopedGameScope     scopedScope( fixture._scope );
    GameObjectManager         manager;
    FishingGameModeComponent* pDirector = FishingGameModeFixture::addDirector( manager );
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_EXPECT_FALSE( pDirector->submitPlayerInput( true ) );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    FishingGameModeFixture::runOut( manager );
    SW_EXPECT_EQUAL( MatchResult::Lose, pDirector->getMatchResult() );
    SW_EXPECT_FALSE( pDirector->submitPlayerInput( true ) );
    manager.endPlay();
}

/** @brief [FishingGameModeTest] 한 마리라도 더 무겁게 잡은 사람이 시간이 다했을 때 이긴다. 도중의 상태는 다른 디렉터로 왕복한다 */
SW_TEST_CASE( FishingGameModeTest, HeavierCatchWins )
{
    FishingGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kSlowRivalXML ) );
    game::ScopedGameScope     scopedScope( fixture._scope );
    GameObjectManager         manager;
    FishingGameModeComponent* pDirector = FishingGameModeFixture::addDirector( manager );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    FishingGameModeFixture::catchOne( manager, *pDirector );
    SW_EXPECT_TRUE( pDirector->getMatch().getScore( FishingGameModeComponent::kLocalPlayer ) >= 100 );

    GameObjectManager         restoredManager;
    FishingGameModeComponent* pRestored = FishingGameModeFixture::addDirector( restoredManager );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, StateBytesTestUtil::computeStateBytes( *pDirector ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    restoredManager.endPlay();

    FishingGameModeFixture::runOut( manager );
    SW_EXPECT_EQUAL( MatchResult::Win, pDirector->getMatchResult() );
    manager.endPlay();
}

/** @brief [FishingGameModeTest] 자동 플레이면 사람 자리도 첫 상대처럼 낚고, 사람의 입력은 받지 않는다 */
SW_TEST_CASE( FishingGameModeTest, AutoPlayFishesForThePlayer )
{
    FishingGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kFastRivalXML ) );
    game::ScopedGameScope     scopedScope( fixture._scope );
    GameObjectManager         manager;
    FishingGameModeComponent* pDirector = FishingGameModeFixture::addDirector( manager );
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pDirector, "_bAutoPlay", "true" ) );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_EXPECT_FALSE( pDirector->submitPlayerInput( true ) );
    FishingGameModeFixture::runOut( manager );
    SW_EXPECT_TRUE( pDirector->isMatchEnded() );
    SW_EXPECT_TRUE( pDirector->getMatch().getScore( FishingGameModeComponent::kLocalPlayer ) > 0 );
    manager.endPlay();
}

SW_TEST_FILE_END()
