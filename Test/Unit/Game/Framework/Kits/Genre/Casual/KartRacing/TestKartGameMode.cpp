// KartGameModeTest — 카트 경기 디렉터: 열기 전 명령 거절, 사람 차의 운전 명령, 상태 왕복, 자동 플레이로 끝까지 달린 경기의 순위 · 상금 · 끝내기, 체크포인트를 건너뛴 차의 승패, 녹아웃 투어의 탈락(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Component/KartGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestKartGameMode )

using namespace sw;

namespace
{
    /** @struct KartGameModeComponentTestAccess @brief `KartGameModeComponent` 의 비공개 값을 테스트에 엽니다. */
    struct KartGameModeComponentTestAccess
    {
        static constexpr const utf8* kPlayerEventCountField = "_arrPlayerEventCount";
        static constexpr const utf8* kRaceField = "_race";
        static constexpr const utf8* kBoundItemCatalogField = "_pItemCatalog";

        static optional<int32> findPlayerEventCount( const KartGameModeComponent& self, const hashed_string& typeName )
        {
            const optional<KartRaceEventType> type = EnumNameCache::tryParseEnum<KartRaceEventType>( typeName.c_str() );
            return type.has_value() && *type != KartRaceEventType::Count ? optional<int32>{ test::ReflectedFieldRead::readReference<EnumArray<KartRaceEventType, int32>>( self, kPlayerEventCountField )[*type] } : nullopt;
        }
        static int32 getPlayerLap( const KartGameModeComponent& self )
        {
            const KartRace::Racer* const pPlayer = self.getRace().findRacer( KartGameModeComponent::kPlayerRacer );
            return pPlayer != nullptr ? pPlayer->_lap : 0;
        }
        static float32 getPlayerSpeed( const KartGameModeComponent& self )
        {
            const KartRace::Racer* const pPlayer = self.getRace().findRacer( KartGameModeComponent::kPlayerRacer );
            return pPlayer != nullptr ? pPlayer->_motor.getForwardSpeed() : 0.0f;
        }
        [[nodiscard]] static FUNCTION( DevCommand = "kart.giveitem", Tooltip = "Put an item in the hands of a kart (0 is the player)" )
        bool giveRacerItem( KartGameModeComponent& self, int32 racer, const hashed_string& itemID )
        {
            const bool bKnownItem = test::ReflectedFieldRead::readReference<BoundAssetRef<ItemCatalog>>( self, kBoundItemCatalogField ).get() != nullptr && test::ReflectedFieldRead::readReference<BoundAssetRef<ItemCatalog>>( self, kBoundItemCatalogField )->findFragment<KartItemFragment>( itemID ) != nullptr;
            if ( bKnownItem == false || self.getRace().findRacer( racer ) == nullptr )
                return false;
            test::ReflectedFieldRead::edit<KartRace>( self, kRaceField ).giveItem( racer, itemID );
            return true;
        }
        [[nodiscard]] static FUNCTION( DevCommand = "kart.place", Tooltip = "Stop a kart and put it on the track: racer, place on the centre line (0..1), offset to the right (m), 1 to face forward or -1 backward" )
        bool placeRacerOnTrack( KartGameModeComponent& self, int32 racer, float32 trackRatio, float32 offset, int32 facing )
        {
            const bool bFacingValid = MathUtil::abs( facing ) == 1;
            if ( bFacingValid == false || self.getRace().findRacer( racer ) == nullptr )
                return false;
            const KartTrack::Frame frame = self.getTrack().sample( trackRatio * self.getTrack().getLength() );
            test::ReflectedFieldRead::edit<KartRace>( self, kRaceField ).placeRacer( racer, frame.makePoint( offset ), OrientationUtil::computeYaw( frame._tangent * static_cast<float32>( facing ) ) );
            return true;
        }
    };

    constexpr float32 kKartFrame     = 1.0f / 60.0f;
    constexpr int32   kMaxRaceFrames = 60 * 120; ///< 한 바퀴 경기가 끝나고도 남는 시뮬레이션 시간(프레임) — 벽시계와 무관하다

    constexpr const utf8* kKartTrackXML   = R"(<KartTrackCatalog><Track id="ring" name="Ring" width="12" laps="1" samples="16">
        <Point x="40" z="0"/><Point x="0" z="40"/><Point x="-40" z="0"/><Point x="0" z="-40"/></Track>
    <Track id="two_laps" name="Two Laps" width="12" laps="2" samples="16">
        <Point x="40" z="0"/><Point x="0" z="40"/><Point x="-40" z="0"/><Point x="0" z="-40"/><Checkpoint at="0.33"/><Checkpoint at="0.66"/></Track>
    <Track id="knockout" name="Knockout" width="12" laps="1" samples="16" checkpointKnockout="true">
        <Point x="40" z="0"/><Point x="0" z="40"/><Point x="-40" z="0"/><Point x="0" z="-40"/><Checkpoint at="0.25"/><Checkpoint at="0.5"/><Checkpoint at="0.75"/></Track></KartTrackCatalog>)";
    constexpr const utf8* kKartVehicleXML = R"(<KinematicVehicleSettings _maxSpeed="30" _maxDriveForce="3600"/>)";

    /** @brief 디렉터 원소입니다 — 차 파일, 카운트다운 초, 아이템을 켤지(경기 규칙은 `circuit.scene.xml` 과 같고 카운트다운은 기본 없다). */
    constexpr const utf8* kKartDirectorXML = R"(<KartGameModeComponent _trackID="ring" _vehicleSettings="%#" _resultHold="0.5" _goSound="KartRacingGo" _wrongWaySound="KartRacingWrongWay" _finishFirstSound="KartRacingWon" _finishBehindSound="KartRacingLost">
  <_arrEventSound>
    <entry key="RaceStarted"></entry>
    <entry key="CheckpointMissed">KartRacingLapLost</entry>
    <entry key="LapCompleted">KartRacingLap</entry>
    <entry key="LapRevoked">KartRacingLapLost</entry>
    <entry key="FinalLap">KartRacingFinalLap</entry>
    <entry key="NewBestLap">KartRacingBestLap</entry>
    <entry key="Finished"></entry>
    <entry key="WrongWay"></entry>
    <entry key="PlaceChanged">KartRacingPlaceChanged</entry>
    <entry key="ItemBoxTaken">KartRacingItemBox</entry>
    <entry key="ItemUsed">KartRacingItemUsed</entry>
    <entry key="Hit">KartRacingHit</entry>
    <entry key="ShieldBlocked">KartRacingBlocked</entry>
    <entry key="BoostPad">KartRacingBoost</entry>
    <entry key="DriftCharged">KartRacingDrift</entry>
    <entry key="MiniTurbo">KartRacingBoost</entry>
    <entry key="Landed">KartRacingLanded</entry>
    <entry key="RaceEnded"></entry>
  </_arrEventSound>
<_raceSettings _step="0.016666668" _countdown="%#" _finishTimeout="5" _gridFirstDistance="6" _gridRowSpacing="6" _wrongWayDelay="1" _wrongWaySpeed="2" _kartRadius="1" _itemBoxRadius="1.5" _itemBoxRespawn="2" _ownerGrace="0.5" _dropBehindDistance="2.5" _projectionRange="40"
_rubberBandDistance="120" _rubberBandMaxBonus="0.15" _rubberBandLeadPenalty="0.05" _redShellLockDistance="120" _redShellLockAngle="75" _seed="7" _bRubberBand="true" _bItems="%#">
<_ai _lookAheadBase="6" _lookAheadPerSpeed="0.35" _steerGain="2.5" _racingLine="0.6" _cornerAngle="0.8" _cornerLookAhead="25" _driftStartAngle="0.9" _driftEndAngle="0.35"
_brakeAngle="2.2" _brakeThrottle="0.4" _itemUseDelay="0.8" _itemMaxHold="8" _shellRange="45" _bananaRange="15" /></_raceSettings></KartGameModeComponent>)";

    /** @brief 고리 트랙 카탈로그를 건 게임 범위와 디렉터 하나입니다. */
    struct KartGameModeTest
    {
        const test::ScopedScratchDomain   _domain;
        KartTrackCatalog                  _tracks{};
        MemoryLocalStoreBackend           _database{};
        unique_ptr<LocalStoreSubsystem>   _pStore{};
        RecordingSoundPlayer              _soundPlayer{};
        SubsystemCollection               _scope{};
        unique_ptr<game::ScopedGameScope> _pScopeBinding{};
        GameObjectManager                 _manager{};
        KartGameModeComponent*            _pGameMode{ nullptr };

        KartGameModeTest()
        {
            SW_REQUIRE_TRUE( _tracks.loadFromDetachedText( kKartTrackXML, "KartGameModeTest" ) );
            _pStore = make_unique<LocalStoreSubsystem>( make_unique<test::ImmediateLocalStore>( &_database, LocalSealContext{} ) ); // 고스트 기록이 앉는 게임의 로컬 저장소
            SW_REQUIRE_TRUE( _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const KartTrackCatalog>( &_tracks ) && _scope.registerBorrowed( _pStore.get() ) );
            SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( "kart.vehicle.xml" ), kKartVehicleXML ).has_value() );
            _pScopeBinding = make_unique<game::ScopedGameScope>( _scope );
            _pGameMode     = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<KartGameModeComponent>();
            SW_REQUIRE_NOT_NULL( _pGameMode );
            readDirector( false );
        }

        /** @brief 경기 설정은 씬 데이터다(필수 칸) — 씬이 적는 것과 같은 모양으로 읽힌다. */
        void readDirector( bool bItems ) const { readDirectorInto( *_pGameMode, bItems ); }

        /** @param pCountdownSeconds 출발 카운트다운 초(텍스트). 고스트는 카운트다운 안에 읽혀야 서므로(`onBestGhostRead`) 고스트 검사는 0 보다 크게 둔다. */
        static void readDirectorInto( KartGameModeComponent& director, bool bItems, const utf8* pCountdownSeconds = "0" )
        {
            StringBuilder<constant::buffer::kMax2048> xml;
            xml.appendFormat( kKartDirectorXML, test::ScopedScratchDomain::makeID( "kart.vehicle.xml" ).str(), pCountdownSeconds, bItems ? "true" : "false" );
            SW_REQUIRE_TRUE( XMLSerializer::deserialize( &director, *KartGameModeComponent::StaticType(), xml.view() ).isRead() );
        }

        /** @brief 게임 인스턴스의 프레임 순서(저장소 완료가 먼저, 게임 프레임이 그 뒤)로 한 프레임입니다. */
        void advanceManager( GameObjectManager& manager )
        {
            _pStore->update();
            manager.update( GameSeconds{ kKartFrame } );
        }

        void advance( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                advanceManager( _manager );
            }
        }

        /** @brief 모든 차가 출발선을 넘을 때까지 흘립니다 — 그 뒤에 옮긴 차라야 건너뛴 체크포인트가 바퀴에 걸린다. */
        void advanceUntilEveryKartIsOnTheFirstLap()
        {
            const KartRace& race = _pGameMode->getRace();
            for ( int32 racer = 0; racer < race.getRacerCount(); ++racer )
            {
                for ( int32 frame = 0; frame < 600 && race.findRacer( racer )->_lap == 0; ++frame )
                {
                    advance( 1 );
                }
                SW_REQUIRE_EQUAL( 1, race.findRacer( racer )->_lap );
            }
        }

        void advanceToTheEnd()
        {
            for ( int32 frame = 0; frame < kMaxRaceFrames && _pGameMode->getRace().getPhase() != MatchPhase::Ended; ++frame )
            {
                advance( 1 );
            }
            SW_REQUIRE_EQUAL( MatchPhase::Ended, _pGameMode->getRace().getPhase() );
        }
    };
} // namespace

/** @brief [KartGameModeTest] 경기가 열리기 전의 운전 명령은 거절한다 — 클라이언트가 먼저 와도 경기를 바꾸지 않는다 */
SW_TEST_CASE( KartGameModeTest, CommandsBeforeTheRaceOpensAreRefused )
{
    GameObjectManager      manager;
    KartGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<KartGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->isAcceptingInput() );
    SW_EXPECT_FALSE( pGameMode->submitDriverInput( 0, KartRacerInput{} ) );
    SW_EXPECT_NULL( pGameMode->getRace().findRacer( KartGameModeComponent::kPlayerRacer ) );
    SW_EXPECT_EQUAL( 0, pGameMode->getRace().getFinishedCount() );
}

/** @brief [KartGameModeTest] 카탈로그에 없는 트랙이면 오류를 남기고 경기를 열지 않는다 */
SW_TEST_CASE_F( KartGameModeTest, UnknownTrackDoesNotOpen )
{
    SW_EXPECT_LOG( "KartRacing.TrackUnusable" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_trackID", "nowhere" ) );
    _manager.beginPlay();
    SW_EXPECT_FALSE( _pGameMode->isStarted() );
    _manager.endPlay();
}

/** @brief [KartGameModeTest] 아이템을 켠 채 아이템 파일을 적지 않으면 오류를 남기고 경기를 열지 않는다 — 빈 칸이 아이템 없는 경기를 뜻하지 않는다 */
SW_TEST_CASE_F( KartGameModeTest, ItemsOnWithoutAFileDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );
    readDirector( true );
    _manager.beginPlay();
    SW_EXPECT_FALSE( _pGameMode->isStarted() );
    _manager.endPlay();
}

/** @brief [KartGameModeTest] 사람 차는 명령으로 달리고, 쓴 상태를 되살리면 같은 자리 · 같은 순위로 이어진다 */
SW_TEST_CASE_F( KartGameModeTest, DriverCommandsMoveTheKartAndTheStateRoundTrips )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_REQUIRE_TRUE( _pGameMode->isAcceptingInput() );
    const float3   start = _pGameMode->getRacerPosition( KartGameModeComponent::kPlayerRacer )._value;
    KartRacerInput input;
    input._vehicle._throttle = 1.0f;
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        SW_EXPECT_TRUE( _pGameMode->submitDriverInput( 0, input ) );
        SW_EXPECT_FALSE( _pGameMode->submitDriverInput( 1, input ) ); // 사람이 하나인 판
        advance( 1 );
    }
    const float3 driven = _pGameMode->getRacerPosition( KartGameModeComponent::kPlayerRacer )._value;
    SW_EXPECT_TRUE( float3::getDistance( start, driven ) > 2.0f );
    SW_EXPECT_TRUE( KartGameModeComponentTestAccess::getPlayerSpeed( *_pGameMode ) > 2.0f );

    vector<uint8> bytes = StateBytesTestUtil::computeStateBytes( *_pGameMode );
    const int32   place = _pGameMode->getRace().findRacer( KartGameModeComponent::kPlayerRacer )->_place;
    advance( 30 );
    SW_EXPECT_TRUE( float3::getDistance( driven, _pGameMode->getRacerPosition( KartGameModeComponent::kPlayerRacer )._value ) > 0.1f );
    sw::ComponentStateCodec::restoreComponent( *_pGameMode, std::move( bytes ) );
    SW_EXPECT_NEAR( 0.0f, float3::getDistance( driven, _pGameMode->getRacerPosition( KartGameModeComponent::kPlayerRacer )._value ), 1.0e-4f );
    SW_EXPECT_EQUAL( place, _pGameMode->getRace().findRacer( KartGameModeComponent::kPlayerRacer )->_place );
    _manager.endPlay();
}

/** @brief [KartGameModeTest] 차를 놓는 명령은 중심선 비율로 세우고 없는 차 · 틀린 방향은 거절하며, 거꾸로 출발선을 넘은 사람 차의 알림을 센다 */
SW_TEST_CASE_F( KartGameModeTest, PlacedKartRevokesTheLapBackward )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_FALSE( KartGameModeComponentTestAccess::placeRacerOnTrack( *_pGameMode, 0, 0.25f, 0.0f, 0 ) );
    SW_EXPECT_FALSE( KartGameModeComponentTestAccess::placeRacerOnTrack( *_pGameMode, 9, 0.25f, 0.0f, 1 ) );
    SW_EXPECT_FALSE( KartGameModeComponentTestAccess::giveRacerItem( *_pGameMode, 0, hashed_string( "green" ) ) ); // 아이템을 끈 경기다
    SW_REQUIRE_TRUE( KartGameModeComponentTestAccess::placeRacerOnTrack( *_pGameMode, 0, 0.25f, 0.0f, 1 ) );
    SW_EXPECT_NEAR( 0.0f, float3::getDistance( float3{ 0.0f, 0.0f, 40.0f }, _pGameMode->getRacerPosition( 0 )._value ), 0.5f );

    KartRacerInput input;
    input._vehicle._throttle = 1.0f;
    const auto drive         = [&]( int32 lap )
    {
        for ( int32 frame = 0; frame < 180 && KartGameModeComponentTestAccess::getPlayerLap( *_pGameMode ) != lap; ++frame )
        {
            SW_EXPECT_TRUE( _pGameMode->submitDriverInput( 0, input ) );
            advance( 1 );
        }
    };
    SW_REQUIRE_TRUE( KartGameModeComponentTestAccess::placeRacerOnTrack( *_pGameMode, 0, 0.98f, 0.0f, 1 ) );
    drive( 1 );
    SW_EXPECT_EQUAL( 1, KartGameModeComponentTestAccess::getPlayerLap( *_pGameMode ) );
    SW_EXPECT_EQUAL( 0, KartGameModeComponentTestAccess::findPlayerEventCount( *_pGameMode, hashed_string( "LapRevoked" ) ).value_or( -1 ) );
    SW_REQUIRE_TRUE( KartGameModeComponentTestAccess::placeRacerOnTrack( *_pGameMode, 0, 0.02f, 0.0f, -1 ) );
    drive( 0 );
    SW_EXPECT_EQUAL( 0, KartGameModeComponentTestAccess::getPlayerLap( *_pGameMode ) );
    SW_EXPECT_EQUAL( 1, KartGameModeComponentTestAccess::findPlayerEventCount( *_pGameMode, hashed_string( "LapRevoked" ) ).value_or( -1 ) );
    SW_EXPECT_FALSE( KartGameModeComponentTestAccess::findPlayerEventCount( *_pGameMode, hashed_string( "Nothing" ) ).has_value() );
    _manager.endPlay();
}

/** @brief [KartGameModeTest] 화면 분할 판은 사람 둘이 각자 차를 몬다(AI 가 아니다) */
SW_TEST_CASE_F( KartGameModeTest, SplitScreenDrivesTwoPlayerKarts )
{
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_playerCount", "2" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    const float3   start = _pGameMode->getRacerPosition( 1 )._value;
    KartRacerInput input;
    input._vehicle._throttle = 1.0f;
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        SW_EXPECT_TRUE( _pGameMode->submitDriverInput( 1, input ) );
        SW_EXPECT_FALSE( _pGameMode->submitDriverInput( 2, input ) );
        advance( 1 );
    }
    SW_EXPECT_TRUE( float3::getDistance( start, _pGameMode->getRacerPosition( 1 )._value ) > 2.0f );
    _manager.endPlay();
}

/** @brief [KartGameModeTest] 자동 플레이 경기는 모두 순위를 받고 끝나며, 결과를 보인 뒤 미니게임을 한 번 끝낸다(흐름이 없으면 오류) — 상금은 순위대로다 */
SW_TEST_CASE_F( KartGameModeTest, AutoPlayedRaceEndsWithPlacesAndReward )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_firstReward", "40" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_rewardStep", "10" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    SW_EXPECT_FALSE( _pGameMode->isAcceptingInput() ); // AI 가 몬다
    for ( int32 frame = 0; frame < kMaxRaceFrames && _pGameMode->getRace().getPhase() != MatchPhase::Ended; ++frame )
    {
        advance( 1 );
    }
    SW_REQUIRE_EQUAL( MatchPhase::Ended, _pGameMode->getRace().getPhase() );
    SW_EXPECT_EQUAL( _pGameMode->getRace().getRacerCount(), _pGameMode->getRace().getFinishedCount() );
    const int32 place = _pGameMode->getPlayerFinishPlace();
    SW_REQUIRE_TRUE( 1 <= place && place <= 4 );
    vector<MinigameResultValue> listValue;
    _pGameMode->collectMinigameResult( listValue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listValue.size() );
    SW_EXPECT_EQUAL( int64{ 50 - place * 10 }, listValue[0]._amount );
    advance( 60 ); // 결과 0.5 초를 넘긴다
    _manager.endPlay();
}

/** @brief [KartGameModeTest] 경주를 지은 뒤에 켠 자동 플레이가 사람 차를 몰고, 끄면 다시 손에 돌아온다 */
SW_TEST_CASE_F( KartGameModeTest, AutoPlayTurnedOnMidRaceDrivesThePlayerKart )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advance( 10 );
    const float3 idlePosition = _pGameMode->getRacerPosition( KartGameModeComponent::kPlayerRacer )._value;

    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    SW_EXPECT_FALSE( _pGameMode->isAcceptingInput() );
    SW_EXPECT_FALSE( _pGameMode->submitDriverInput( 0, KartRacerInput{} ) );
    advance( 120 );
    SW_EXPECT_TRUE( float3::getDistance( idlePosition, _pGameMode->getRacerPosition( KartGameModeComponent::kPlayerRacer )._value ) > 2.0f );

    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "false" ) );
    advance( 1 );
    SW_EXPECT_TRUE( _pGameMode->submitDriverInput( 0, KartRacerInput{} ) );
    SW_EXPECT_EQUAL( uint8{ SW_FALSE }, _pGameMode->getRace().findRacer( KartGameModeComponent::kPlayerRacer )->_bAI );
    _manager.endPlay();
}

/** @brief [KartGameModeTest] 끝까지 달린 판의 기록은 트랙 슬롯에 남고, 다음 판은 그 기록을 고스트로 달린다(처음 달리는 트랙에는 고스트가 없다) */
SW_TEST_CASE_F( KartGameModeTest, FinishedRaceKeepsTheGhostAndTheNextRaceRacesIt )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    _pStore->update(); // 슬롯 읽기가 끝난다 — 처음 달리는 트랙이라 기록이 없다
    SW_EXPECT_NULL( _pGameMode->findGhostMotor() );
    for ( int32 frame = 0; frame < kMaxRaceFrames && _pGameMode->getRace().getPhase() != MatchPhase::Ended; ++frame )
    {
        advance( 1 );
    }
    SW_REQUIRE_EQUAL( MatchPhase::Ended, _pGameMode->getRace().getPhase() );
    advance( 60 ); // 기록 쓰기가 끝난다(결과 보이기도 지난다)
    _manager.endPlay();

    GameObjectManager      secondManager;
    KartGameModeComponent* pSecond = secondManager.createGameObject( hashed_string( "Director" ) )->addComponent<KartGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pSecond );
    readDirectorInto( *pSecond, false, "0.5" ); // 카운트다운이 없으면 슬롯 읽기가 끝나기 전에 출발해 고스트를 세우지 않는다
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pSecond, "_bAutoPlay", "true" ) );
    secondManager.beginPlay();
    SW_REQUIRE_TRUE( pSecond->isStarted() );
    _pStore->update(); // 슬롯 읽기가 끝나 고스트가 선다
    SW_REQUIRE_NOT_NULL( pSecond->findGhostMotor() );
    const float3 ghostStart = pSecond->findGhostMotor()->getPosition();
    for ( int32 frame = 0; frame < 120; ++frame ) // 카운트다운 30 프레임 뒤 90 프레임을 달린다
    {
        advanceManager( secondManager );
    }
    SW_EXPECT_TRUE( float3::getDistance( ghostStart, pSecond->findGhostMotor()->getPosition() ) > 1.0f ); // 저장된 입력으로 달렸다
    secondManager.endPlay();
}

/** @brief [KartGameModeTest] 분할 판에서 첫 체크포인트를 건너뛴 첫 사용자는 한 바퀴를 잃고 꼴찌로 지며, 네 대의 순위가 모두 정해진다 */
SW_TEST_CASE_F( KartGameModeTest, FirstPlayerWhoSkipsACheckpointFinishesLastAndLoses )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_trackID", "two_laps" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_playerCount", "2" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceUntilEveryKartIsOnTheFirstLap();
    SW_REQUIRE_TRUE( KartGameModeComponentTestAccess::placeRacerOnTrack( *_pGameMode, 0, 0.4f, 0.0f, 1 ) );
    advanceToTheEnd();
    SW_EXPECT_EQUAL( 4, _pGameMode->getRace().getFinishedCount() );
    SW_EXPECT_EQUAL( 4, _pGameMode->getPlayerFinishPlace() );
    SW_EXPECT_TRUE( _pGameMode->getMatchResult() == MatchResult::Lose );
    advance( 60 ); // 결과 0.5 초를 넘긴다
    _manager.endPlay();
}

/** @brief [KartGameModeTest] 둘째 사람까지 나머지 셋이 체크포인트를 건너뛰면 첫 사용자가 최고 랩을 남기고 1 등으로 이긴다 */
SW_TEST_CASE_F( KartGameModeTest, FirstPlayerWinsWhenTheOthersSkipACheckpoint )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_trackID", "two_laps" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_playerCount", "2" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_bAutoPlay", "true" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceUntilEveryKartIsOnTheFirstLap();
    for ( int32 racer = 1; racer < 4; ++racer )
    {
        SW_REQUIRE_TRUE( KartGameModeComponentTestAccess::placeRacerOnTrack( *_pGameMode, racer, 0.4f, 3.0f * static_cast<float32>( racer - 2 ), 1 ) );
    }
    advanceToTheEnd();
    SW_EXPECT_EQUAL( 1, _pGameMode->getPlayerFinishPlace() );
    SW_EXPECT_TRUE( _pGameMode->getRace().findRacer( KartGameModeComponent::kPlayerRacer )->_bestLapTime.has_value() );
    SW_EXPECT_TRUE( _pGameMode->getMatchResult() == MatchResult::Win );
    advance( 60 ); // 결과 0.5 초를 넘긴다
    _manager.endPlay();
}

/** @brief [KartGameModeTest] 다시 연 경기는 지난 경기의 사람 차 알림 수를 버린다 — 남으면 감시 값이 두 경기를 합해 센다 */
SW_TEST_CASE_F( KartGameModeTest, RestartForgetsThePlayerEventCounts )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    test::ReflectedFieldRead::edit<EnumArray<KartRaceEventType, int32>>( *_pGameMode, KartGameModeComponentTestAccess::kPlayerEventCountField )[KartRaceEventType::CheckpointMissed] = 3;
    _manager.endPlay();
    _manager.beginPlay();
    SW_EXPECT_EQUAL( 0, KartGameModeComponentTestAccess::findPlayerEventCount( *_pGameMode, hashed_string( "CheckpointMissed" ) ).value_or( -1 ) );
    _manager.endPlay();
}

/** @brief [KartGameModeTest] 녹아웃 투어 코스는 고르지 않아도 체크포인트마다 둘씩 떨어뜨려 둘만 남기고, 서 있던 사람 차는 첫 탈락의 꼴찌다 */
SW_TEST_CASE_F( KartGameModeTest, GrandTourDropsTwoKartsAtEveryCheckpoint )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_trackID", "knockout" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_botCount", "7" ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_knockoutCount", "2" ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceToTheEnd();
    SW_EXPECT_EQUAL( 6, _pGameMode->getRace().getEliminatedCount() );
    SW_EXPECT_EQUAL( 8, _pGameMode->getPlayerFinishPlace() );
    advance( 60 ); // 결과 0.5 초를 넘긴다
    _manager.endPlay();
}

SW_TEST_FILE_END()
