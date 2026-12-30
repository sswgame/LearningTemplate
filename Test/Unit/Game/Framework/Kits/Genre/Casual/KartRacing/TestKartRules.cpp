#include "pch.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartAIDriver.h"
#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartItemCatalog.h"
#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartRace.h"
#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartTrack.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/World/Spline/SplineRoadComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Kits/Genre/Casual/KartRacing/KartItemCatalogTestAccess.h"
#include "Unit/Game/Framework/Runtime/Character/Movement/KinematicVehicleMotorTestAccess.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestKartRules )
using namespace sw;

namespace
{
    /** @struct KartTrackTestAccess @brief `KartTrack` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct KartTrackTestAccess
    {
        static constexpr const utf8* kWrapDistance     = "wrapDistance";
        static constexpr const utf8* kComputeSignedGap = "computeSignedGap";
        static constexpr const utf8* kFindBoostPadAt   = "findBoostPadAt";

        static float32         wrapDistance( const KartTrack& self, float32 distance ) { return test::ReflectedMethod<float32( float32 )>::call( self, kWrapDistance, distance ); }
        static float32         computeSignedGap( const KartTrack& self, float32 fromDistance, float32 toDistance ) { return test::ReflectedMethod<float32( float32, float32 )>::call( self, kComputeSignedGap, fromDistance, toDistance ); }
        static optional<int32> findBoostPadAt( const KartTrack& self, const float3& position ) { return test::ReflectedMethod<optional<int32>( const float3& )>::call( self, kFindBoostPadAt, position ); }
    };

    /** @struct KartRaceTestAccess @brief `KartRace` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct KartRaceTestAccess
    {
        static constexpr const utf8* kToSeconds = "toSeconds";

        static constexpr const utf8* kUseItem                = "useItem";
        static constexpr const utf8* kApplyHit               = "applyHit";
        static constexpr const utf8* kComputeRubberBandScale = "computeRubberBandScale";
        static constexpr const utf8* kGetRaceTime            = "getRaceTime";
        static constexpr const utf8* kFindRacerAtPlace       = "findRacerAtPlace";
        static constexpr const utf8* kStep                   = "step";

        static float32         toSeconds( const KartRace& self, uint64 stepCount ) { return test::ReflectedMethod<float32( KartStepCount )>::call( self, kToSeconds, KartStepCount{ stepCount } ); }
        static bool            useItem( KartRace& self, int32 racer ) { return test::ReflectedMethod<bool( int32 )>::call( self, kUseItem, racer ); }
        static bool            applyHit( KartRace& self, int32 victim, int32 attacker, const hashed_string& itemID, const KartItemFragment& def ) { return test::ReflectedMethod<bool( int32, int32, const hashed_string&, const KartItemFragment& )>::call( self, kApplyHit, victim, attacker, itemID, def ); }
        static float32         computeRubberBandScale( const KartRace& self, int32 racer ) { return test::ReflectedMethod<float32( int32 )>::call( self, kComputeRubberBandScale, racer ); }
        static float32         getRaceTime( const KartRace& self ) { return test::ReflectedMethod<float32()>::call( self, kGetRaceTime ); }
        static optional<int32> findRacerAtPlace( const KartRace& self, int32 place ) { return test::ReflectedMethod<optional<int32>( int32 )>::call( self, kFindRacerAtPlace, place ); }
        static void            step( KartRace& self ) { test::ReflectedMethod<void()>::call( self, kStep ); }
    };

    /** @struct KartGhostPlayerTestAccess @brief `KartGhostPlayer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct KartGhostPlayerTestAccess
    {
        static constexpr const utf8* kIsFinished = "isFinished";
        static constexpr const utf8* kStep       = "step";

        static bool isFinished( const KartGhostPlayer& self ) { return test::ReflectedMethod<bool()>::call( self, kIsFinished ); }
        static bool step( KartGhostPlayer& self ) { return test::ReflectedMethod<bool()>::call( self, kStep ); }
    };

    /** @struct KartGhostTestAccess @brief `KartGhost` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct KartGhostTestAccess
    {
        static constexpr const utf8* kEncodeInput = "encodeInput";
        static constexpr const utf8* kWriteFrame  = "writeFrame";
        static constexpr const utf8* kReadFrame   = "readFrame";

        static KartGhost::Frame encodeInput( const KinematicVehicleInput& input, bool bUseItem = false ) { return test::ReflectedMethod<KartGhost::Frame( const KinematicVehicleInput&, bool )>::callStatic<KartGhost>( kEncodeInput, input, bUseItem ); }
        static bool             writeFrame( BitWriter& writer, const KartGhost::Frame& frame ) { return test::ReflectedMethod<bool( BitWriter&, const KartGhost::Frame& )>::callStatic<KartGhost>( kWriteFrame, writer, frame ); }
        static bool             readFrame( BitReader& reader, KartGhost::Frame& outFrame ) { return test::ReflectedMethod<bool( BitReader&, KartGhost::Frame& )>::callStatic<KartGhost>( kReadFrame, reader, outFrame ); }
    };
} // namespace

// 카트 키트의 규칙: 트랙(거리 · 투영 · 문 · 패드 · 오프로드), 순위별 아이템 표, AI 판단, 고스트(양자화 · 직렬화 · 재생 경로), 경기(바퀴 · 체크포인트 · 역주행 · 결승 · 아이템 · 러버밴딩), 상태 바이트의 범위 검사.
// 차는 실제 `KinematicVehicleMotor` 로 달린다 — 문 앞 1.5 m 에 세우고 페달을 밟아 지나게 한다. 키트 Game_KartRacing(nogpu).

namespace
{
    /** @brief 고스트가 다음에 돌릴 프레임 번호입니다(`_frameIndex` 는 `PROPERTY( NoSave )` 칸). */
    int32 getFrameIndex( const sw::KartGhostPlayer& player )
    { return sw::test::ReflectedFieldRead::read<int32>( player, "_frameIndex" ); }
    /** @brief 경기가 빌린 트랙입니다(`_pTrack` 은 `PROPERTY( NoSave )` 칸). 열지 못했으면 nullptr 입니다. */
    const sw::KartTrack* getTrack( const sw::KartRace& race )
    { return sw::test::ReflectedFieldRead::readReference<const sw::KartTrack*>( race, "_pTrack" ); }
    /** @brief AI 운전수가 받은 설정입니다(`_settings` 는 `PROPERTY( NoSave )` 칸). */
    const sw::KartAIRules& getAISettings( const sw::KartAIDriver& driver )
    { return sw::test::ReflectedFieldRead::readReference<sw::KartAIRules>( driver, "_settings" ); }

    // 아이템은 공통 아이템 카탈로그의 `KartItem` 조각이고, 카트 카탈로그는 순위별 뽑기 표만 둔다.
    constexpr const utf8* kKartItemCatalogXML = R"(<ItemCatalog>
  <Item id="banana"><KartItem type="Banana" projectile="banana_peel" spin="1" hitSpeedScale="0.5"/></Item>
  <Item id="green"><KartItem type="GreenShell" projectile="green_shell" spin="1"/></Item>
  <Item id="red"><KartItem type="RedShell" projectile="red_shell"/></Item>
  <Item id="blue"><KartItem type="LeaderShell" projectile="blue_shell" ignoresShield="true"/></Item>
  <Item id="boost"><KartItem type="Booster" boost="2"/></Item>
  <Item id="shield"><KartItem type="Shield" shield="5"/></Item>
</ItemCatalog>)";

    constexpr const utf8* kKartItemsXML = R"(<KartItemCatalog>
  <RankTable from="1" to="1"><Entry item="banana"/></RankTable>
  <RankTable from="2" to="4"><Entry item="green" weight="1"/><Entry item="red" weight="3"/></RankTable>
</KartItemCatalog>)";

    // 아이템이 가리키는 탄(운동은 탄, 반응은 아이템). 카트는 평면에서 돌아 중력이 없고 사거리 대신 수명으로 끝난다. 유도는 도/초다(10 rad/s ≈ 573°/s, 3 rad/s ≈ 172°/s).
    constexpr const utf8* kKartProjectileXML = R"(<ProjectileCatalog>
  <Projectile id="banana_peel" speed="0" lifetime="0" range="0" radius="1.2" gravityScale="0"/>
  <Projectile id="green_shell" speed="45" lifetime="1" range="0" radius="1.2" gravityScale="0"/>
  <Projectile id="red_shell" speed="45" lifetime="3" range="0" radius="1.2" homingRate="572.9578" gravityScale="0"/>
  <Projectile id="blue_shell" speed="45" lifetime="3" range="0" radius="1.2" homingRate="171.8873" blastRadius="4" gravityScale="0"/>
</ProjectileCatalog>)";

    constexpr float32 kKartTolerance = sw::MathUtil::kCoarseEpsilon;

    // KartRace 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const char* kFieldRaceStep    = "_raceStep";
    constexpr const char* kFieldBestLapTime = "_bestLapTime";

    /** @brief 트랙과 고스트 도우미입니다. */
    struct KartTestUtil
    {
        /** @brief 반지름 100 쯤의 고리입니다. 거리 0 은 (100, 0, 0) 이고 +Z 로 나가며 왼쪽으로 돈다. */
        static sw::KartTrackDef makeRingDef( int32 lapCount, const sw::vector<float32>& listCheckpoint )
        {
            sw::KartTrackDef def;
            def._id                = "ring";
            def._name              = "Ring";
            def._width             = 12.0f;
            def._lapCount          = lapCount;
            def._samplesPerSegment = 16;
            def._listCheckpoint    = listCheckpoint;
            def._listControlPoint.push_back( sw::float3{ 100.0f, 0.0f, 0.0f } );
            def._listControlPoint.push_back( sw::float3{ 0.0f, 0.0f, 100.0f } );
            def._listControlPoint.push_back( sw::float3{ -100.0f, 0.0f, 0.0f } );
            def._listControlPoint.push_back( sw::float3{ 0.0f, 0.0f, -100.0f } );
            return def;
        }

        /** @brief 경기 씬과 같은 AI 운전 수치입니다(코드에는 기본값이 없다). */
        static sw::KartAIRules makeAISettings()
        {
            sw::KartAIRules settings;
            settings._lookAheadBase     = 6.0f;
            settings._lookAheadPerSpeed = 0.35f;
            settings._steerGain         = 2.5f;
            settings._racingLine        = 0.6f;
            settings._cornerAngle       = 0.8f;
            settings._cornerLookAhead   = 25.0f;
            settings._driftStartAngle   = 0.9f;
            settings._driftEndAngle     = 0.35f;
            settings._brakeAngle        = 2.2f;
            settings._brakeThrottle     = 0.4f;
            settings._itemUseDelay      = sw::Duration::fromSeconds( 0.8 );
            settings._itemMaxHold       = sw::Duration::fromSeconds( 8 );
            settings._shellRange        = 45.0f;
            settings._bananaRange       = 15.0f;
            return settings;
        }

        /** @brief 경기 씬과 같은 경기 설정입니다(코드에는 기본값이 없다). */
        static sw::KartRaceRules makeRaceSettings()
        {
            sw::KartRaceRules settings;
            settings._ai                    = makeAISettings();
            settings._step                  = sw::constant::time::kDefaultFixedStepSeconds;
            settings._countdown             = sw::Duration::fromSeconds( 3 );
            settings._finishTimeout         = sw::Duration::fromSeconds( 30 );
            settings._gridFirstDistance     = 6.0f;
            settings._gridRowSpacing        = 6.0f;
            settings._wrongWayDelay         = sw::Duration::fromSeconds( 1 );
            settings._wrongWaySpeed         = 2.0f;
            settings._kartRadius            = 1.0f;
            settings._itemBoxRadius         = 1.5f;
            settings._itemBoxRespawn        = sw::Duration::fromSeconds( 2 );
            settings._ownerGrace            = sw::Duration::fromSeconds( 0.5 );
            settings._dropBehindDistance    = 2.5f;
            settings._projectionRange       = 40.0f;
            settings._rubberBandDistance    = 120.0f;
            settings._rubberBandMaxBonus    = 0.15f;
            settings._rubberBandLeadPenalty = 0.05f;
            settings._redShellLockDistance  = 120.0f;
            settings._redShellLockAngle     = sw::Radians::fromDegrees( 75.0f );
            settings._seed                  = sw::DeterministicRandom32::kDefaultSeed;
            settings._bRubberBand           = true;
            settings._bItems                = true;
            return settings;
        }

        /** @brief 진행 방향 오른쪽으로 @p offset 만큼 비킨 자리입니다. */
        static sw::float3 makeOffsetPoint( const sw::KartTrack& track, float32 distance, float32 offset )
        {
            const sw::KartTrack::Frame frame = track.sample( distance );
            return sw::float3{ frame._position._x + frame._right._x * offset, frame._position._y, frame._position._z + frame._right._z * offset };
        }

        static float32 computeTrackYaw( const sw::KartTrack& track, float32 distance )
        {
            const sw::KartTrack::Frame frame = track.sample( distance );
            return sw::MathUtil::atan2( frame._tangent._x, frame._tangent._z );
        }

        /** @brief 고스트 머리를 손으로 쓴 바이트입니다. */
        static sw::vector<uint8> writeGhostHead( const sw::FormatDesc& format, float32 step, float32 finishTime, uint64 frameCount )
        {
            sw::BitWriter writer;
            format.write( writer );
            writer.writeFloat( 0.0f );
            writer.writeFloat( 0.0f );
            writer.writeFloat( 0.0f );
            writer.writeFloat( 0.0f );
            writer.writeFloat( step );
            writer.writeFloat( finishTime );
            writer.writeVarUint( frameCount );
            writer.writeVarUint( uint64{ 0 } ); // 부스트 수
            return writer.releaseBytes();
        }
    };

    /** @brief 고리 트랙 하나와 경기 하나입니다. 카운트다운 없이 바로 달립니다. */
    struct KartRaceTest
    {
        sw::KartTrack                 _track{};
        sw::ItemCatalog               _items{};
        sw::KartItemCatalog           _rankTables{};
        sw::ProjectileCatalog         _projectiles{};
        sw::KartRaceRules             _settings{ KartTestUtil::makeRaceSettings() };
        sw::KartRace                  _race{};
        sw::vector<sw::KartRaceEvent> _listEvent{};

        KartRaceTest()
        {
            SW_REQUIRE_TRUE( _items.loadFromDetachedText( kKartItemCatalogXML, "KartTest" ) );
            SW_REQUIRE_TRUE( _rankTables.loadFromDetachedText( kKartItemsXML, "KartTest" ) );
            SW_REQUIRE_TRUE( _projectiles.loadFromDetachedText( kKartProjectileXML, "KartTest" ) );
            _settings._countdown   = sw::Duration::zero();
            _settings._bRubberBand = false;
        }

        /** @brief @p race 를 이 판의 트랙 · 카탈로그로 엽니다(@p pTrack 이 비면 이 판의 트랙). */
        void initializeRace( sw::KartRace& race, const sw::KartRaceRules& settings, const sw::KartTrack* pTrack = nullptr )
        {
            SW_REQUIRE_TRUE( race.initialize( settings, pTrack != nullptr ? *pTrack : _track, &_items, &_rankTables, &_projectiles ) );
        }

        void open( const sw::KartTrackDef& def, int32 racerCount, bool bAILast = false )
        {
            SW_REQUIRE_TRUE( _track.initialize( def ) );
            initializeRace( _race, _settings );
            for ( int32 index = 0; index < racerCount; ++index )
            {
                SW_EXPECT_TRUE( _race.addRacer( sw::KinematicVehicleSettings{}, bAILast && index == racerCount - 1 ) == index );
            }
            _race.start();
        }

        int32 countEvents( sw::KartRaceEvent::Type type )
        {
            _race.pollEvents( _listEvent );
            int32 count = 0;
            for ( const sw::KartRaceEvent& event : _listEvent )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }

        const sw::KartRace::Racer& racer( int32 index ) const { return *_race.findRacer( index ); }

        /** @brief 경기 최고 랩 타임입니다. 아무도 바퀴를 마치지 않았으면 비어 있습니다. */
        sw::optional<float32> raceBestLapTime() const { return sw::test::ReflectedFieldRead::readReference<sw::optional<float32>>( _race, kFieldBestLapTime ); }

        /** @brief 거리 @p distance 의 문을 지나게 합니다. 문 앞(뒤로 지나면 문 뒤)에 세우고 페달을 밟아 0.5 m 넘어갈 때까지 달립니다. */
        bool drive( int32 index, float32 distance, bool bForward )
        {
            const float32 start = distance + ( bForward ? -1.5f : 1.5f );
            const float32 yaw   = KartTestUtil::computeTrackYaw( _track, start ) + ( bForward ? 0.0f : sw::MathUtil::kPi );
            _race.placeRacer( index, _track.sample( start )._position, yaw );
            sw::KartRacerInput input;
            input._vehicle._throttle = 1.0f;
            for ( int32 stepIndex = 0; stepIndex < 240; ++stepIndex )
            {
                _race.setInput( index, input );
                KartRaceTestAccess::step( _race );
                const float32 gap = KartTrackTestAccess::computeSignedGap( _track, distance, racer( index )._distance );
                if ( bForward ? gap > 0.5f : gap < -0.5f )
                    return true;
            }
            return false;
        }

        bool driveGate( int32 index, int32 gate, bool bForward ) { return drive( index, _track.getGate( gate )._distance, bForward ); }

        /** @brief 차 @p owner 의 앞 @p ahead m 자리입니다. */
        sw::float3 pointAhead( int32 owner, float32 ahead ) const
        {
            const sw::float3  forward = racer( owner )._motor.computeForward();
            const sw::float3& here    = racer( owner )._motor.getPosition();
            return sw::float3{ here._x + forward._x * ahead, here._y, here._z + forward._z * ahead };
        }

        void stepTimes( int32 stepCount )
        {
            for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
            {
                KartRaceTestAccess::step( _race );
            }
        }
    };
} // namespace

/**
 * @brief [KartTrackTest] 거리: 고리 길이, 음수 · 넘친 거리 감기, 부호 있는 간격(반 바퀴 안), 어느 쪽으로 도는지
 */
SW_TEST_CASE( KartTrackTest, DistanceMath )
{
    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );
    const float32 length = track.getLength();
    SW_EXPECT_TRUE( 500.0f < length && length < 800.0f );

    SW_EXPECT_NEAR( 10.0f, KartTrackTestAccess::wrapDistance( track, 10.0f ), kKartTolerance );
    SW_EXPECT_NEAR( length - 10.0f, KartTrackTestAccess::wrapDistance( track, -10.0f ), 0.01f );
    SW_EXPECT_NEAR( 10.0f, KartTrackTestAccess::wrapDistance( track, length + 10.0f ), 0.01f );
    SW_EXPECT_NEAR( 0.0f, KartTrackTestAccess::wrapDistance( track, length ), kKartTolerance );

    SW_EXPECT_NEAR( 20.0f, KartTrackTestAccess::computeSignedGap( track, 10.0f, 30.0f ), 0.01f );
    SW_EXPECT_NEAR( -20.0f, KartTrackTestAccess::computeSignedGap( track, 30.0f, 10.0f ), 0.01f );
    SW_EXPECT_NEAR( 20.0f, KartTrackTestAccess::computeSignedGap( track, length - 10.0f, 10.0f ), 0.01f ); // 결승선을 넘는다

    const float32 turn = track.computeHeadingChange( 0.0f, 25.0f );
    SW_EXPECT_TRUE( turn < -0.1f && turn > -0.5f ); // 왼쪽으로 돈다
    SW_EXPECT_NEAR( 0.0f, track.computeHeadingChange( 40.0f, 0.0f ), kKartTolerance );
}

/**
 * @brief [KartTrackTest] 투영: 옆 비킴의 부호, 힌트 범위 안에서만 찾기, 범위가 크면 전체 찾기, 빈 트랙의 안전한 값
 */
SW_TEST_CASE( KartTrackTest, Projection )
{
    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );

    const sw::KartTrack::Projection right = track.project( KartTestUtil::makeOffsetPoint( track, 150.0f, 3.0f ) );
    SW_EXPECT_NEAR( 150.0f, right._distance, 1.0f );
    SW_EXPECT_NEAR( 3.0f, right._offset, 0.1f );
    const sw::KartTrack::Projection left = track.project( KartTestUtil::makeOffsetPoint( track, 150.0f, -3.0f ) );
    SW_EXPECT_NEAR( -3.0f, left._offset, 0.1f );
    SW_EXPECT_TRUE( track.isOnRoad( KartTestUtil::makeOffsetPoint( track, 150.0f, 5.5f ) ) );
    SW_EXPECT_FALSE( track.isOnRoad( KartTestUtil::makeOffsetPoint( track, 150.0f, 6.5f ) ) );

    const sw::float3 opposite = track.sample( 300.0f )._position;
    SW_EXPECT_NEAR( 300.0f, track.project( opposite, 290.0f, 30.0f )._distance, 1.0f );
    const float32 hinted = track.project( opposite, 0.0f, 20.0f )._distance; // 맞는 자리가 범위 밖이면 범위 안의 답이다
    SW_EXPECT_TRUE( sw::MathUtil::abs( KartTrackTestAccess::computeSignedGap( track, 0.0f, hinted ) ) < 40.0f );
    SW_EXPECT_NEAR( 300.0f, track.project( opposite, 0.0f, track.getLength() )._distance, 1.0f ); // 범위가 크면 전체를 본다
    SW_EXPECT_NEAR( 300.0f, track.project( opposite, 0.0f, -1.0f )._distance, 1.0f );

    sw::KartTrack empty;
    SW_EXPECT_FALSE( empty.isValid() );
    SW_EXPECT_NEAR( 0.0f, empty.project( opposite )._distance, kKartTolerance );
    SW_EXPECT_NEAR( 0.0f, KartTrackTestAccess::wrapDistance( empty, 50.0f ), kKartTolerance );
    SW_EXPECT_NEAR( 1.0f, empty.sampleSurface( 0.0f, 0.0f )._speedScale, kKartTolerance );
}

/**
 * @brief [KartTrackTest] 문: 앞으로 1, 뒤로 -1, 문 가장자리 밖이나 지나지 않은 이동과 없는 문은 0. 체크포인트는 거리 순으로 정리되고 (0, 1) 밖은 빠진다
 */
SW_TEST_CASE( KartTrackTest, GatesAndCheckpoints )
{
    SW_EXPECT_LOG( "KartTrack.TrackCheckpointOutsideSkipped" );
    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( KartTestUtil::makeRingDef( 3, { 0.75f, 0.0f, 0.25f, 1.0f, 0.5f } ) ) );
    SW_REQUIRE_EQUAL( 3, track.getCheckpointCount() );
    SW_EXPECT_NEAR( track.getLength() * 0.25f, track.getGate( 1 )._distance, 0.01f );
    SW_EXPECT_NEAR( track.getLength() * 0.75f, track.getGate( 3 )._distance, 0.01f );

    const sw::float3 before = track.sample( -1.0f )._position;
    const sw::float3 after  = track.sample( 1.0f )._position;
    SW_EXPECT_EQUAL( 1, track.computeGateCrossing( 0, before, after ) );
    SW_EXPECT_EQUAL( -1, track.computeGateCrossing( 0, after, before ) );
    SW_EXPECT_EQUAL( 0, track.computeGateCrossing( 0, after, after ) );
    SW_EXPECT_EQUAL( 0, track.computeGateCrossing( 0, track.sample( 1.0f )._position, track.sample( 3.0f )._position ) );
    SW_EXPECT_EQUAL( 0, track.computeGateCrossing( 1, before, after ) ); // 다른 문
    SW_EXPECT_EQUAL( 0, track.computeGateCrossing( -1, before, after ) );
    SW_EXPECT_EQUAL( 0, track.computeGateCrossing( 99, before, after ) );

    // 폭 12 + 여유 6 씩 — 가장자리 안은 지나고 밖은 안 지난다
    SW_EXPECT_EQUAL( 1, track.computeGateCrossing( 0, KartTestUtil::makeOffsetPoint( track, -1.0f, 11.0f ), KartTestUtil::makeOffsetPoint( track, 1.0f, 11.0f ) ) );
    SW_EXPECT_EQUAL( 0, track.computeGateCrossing( 0, KartTestUtil::makeOffsetPoint( track, -1.0f, 13.0f ), KartTestUtil::makeOffsetPoint( track, 1.0f, 13.0f ) ) );
}

/**
 * @brief [KartTrackTest] 부스트 패드는 새로 올라설 때 한 번 걸리고, 내렸다 다시 오르면 또 걸린다. 넓이 밖은 패드가 아니다
 */
SW_TEST_CASE( KartTrackTest, BoostPadOncePerEntry )
{
    sw::KartBoostPadDef pad;
    pad._at              = 0.25f;
    pad._length          = 4.0f;
    pad._width           = 4.0f;
    pad._duration        = sw::Duration::fromSeconds( 1 );
    sw::KartTrackDef def = KartTestUtil::makeRingDef( 3, {} );
    def._listBoostPad.push_back( pad );
    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( def ) );
    const float32 padDistance = track.getLength() * 0.25f;

    SW_EXPECT_TRUE( KartTrackTestAccess::findBoostPadAt( track, track.sample( padDistance )._position ) == 0 );
    SW_EXPECT_FALSE( KartTrackTestAccess::findBoostPadAt( track, track.sample( padDistance + 10.0f )._position ).has_value() );
    SW_EXPECT_FALSE( KartTrackTestAccess::findBoostPadAt( track, KartTestUtil::makeOffsetPoint( track, padDistance, 3.0f ) ).has_value() );

    sw::KinematicVehicleMotor motor;
    motor.setGround( &track );
    int32 lastPad = -1;
    motor.reset( track.sample( padDistance )._position, 0.0f );
    SW_EXPECT_TRUE( track.applyBoostPad( motor, lastPad ) );
    SW_EXPECT_TRUE( motor.isBoosting() );
    SW_EXPECT_FALSE( track.applyBoostPad( motor, lastPad ) ); // 같은 패드 위
    motor.reset( track.sample( padDistance + 50.0f )._position, 0.0f );
    SW_EXPECT_FALSE( track.applyBoostPad( motor, lastPad ) );
    SW_EXPECT_EQUAL( -1, lastPad );
    motor.reset( track.sample( padDistance )._position, 0.0f );
    SW_EXPECT_TRUE( track.applyBoostPad( motor, lastPad ) );
}

/**
 * @brief [KartTrackTest] 활공 판은 차를 띄우고 낮은 중력으로 내려오게 한다. 착지하면 끝난다
 */
SW_TEST_CASE( KartTrackTest, GlidePadLaunchesAndLands )
{
    sw::KartBoostPadDef pad;
    pad._at              = 0.25f;
    pad._launchSpeed     = 5.0f;
    pad._glideGravity    = 10.0f;
    sw::KartTrackDef def = KartTestUtil::makeRingDef( 3, {} );
    def._listBoostPad.push_back( pad );
    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( def ) );

    sw::KinematicVehicleMotor motor;
    motor.setGround( &track );
    motor.reset( track.sample( track.getLength() * 0.25f )._position, 0.0f );
    int32 lastPad = -1;
    SW_REQUIRE_TRUE( track.applyBoostPad( motor, lastPad ) );
    SW_EXPECT_TRUE( motor.isAirborne() );

    // 올라갔다 내려오는 데 2 * 5 / 10 = 1 초. 차의 낙하 중력(25)이면 0.4 초라 0.8 초 뒤에도 떠 있으면 낮은 중력이다.
    const sw::StepSeconds step{ 1.0f / 60.0f };
    for ( int32 frame = 0; frame < 48; ++frame )
    {
        motor.update( sw::KinematicVehicleInput{}, step );
    }
    SW_EXPECT_TRUE( motor.isAirborne() );
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        motor.update( sw::KinematicVehicleInput{}, step );
    }
    SW_EXPECT_FALSE( motor.isAirborne() );
}

/**
 * @brief [KartTrackTest] 속도 배율: 길 밖, 결승선을 넘어 감긴 구간, 옆 비킴 범위. 결함: 한 바퀴를 모두 덮는 구간(0..1)이 감으면 길이 0 이 되어 시작점에서만 걸렸다
 */
SW_TEST_CASE( KartTrackTest, SpeedScaleZones )
{
    sw::KartSurfaceZoneDef wrapped;
    wrapped._from        = 0.9f;
    wrapped._to          = 0.1f;
    wrapped._speedScale  = 0.25f;
    sw::KartTrackDef def = KartTestUtil::makeRingDef( 3, {} );
    def._listSurfaceZone.push_back( wrapped );
    def._offroadScale = 0.5f;
    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( def ) );
    const float32 length  = track.getLength();
    const auto    scaleAt = [&track]( float32 distance, float32 offset )
    {
        const sw::float3 point = KartTestUtil::makeOffsetPoint( track, distance, offset );
        return track.sampleSurface( point._x, point._z )._speedScale;
    };
    SW_EXPECT_NEAR( 0.25f, scaleAt( length * 0.95f, 0.0f ), kKartTolerance );
    SW_EXPECT_NEAR( 0.25f, scaleAt( length * 0.05f, 0.0f ), kKartTolerance );
    SW_EXPECT_NEAR( 1.0f, scaleAt( length * 0.5f, 0.0f ), kKartTolerance );
    SW_EXPECT_NEAR( 0.5f, scaleAt( length * 0.5f, 8.0f ), kKartTolerance );   // 길 밖
    SW_EXPECT_NEAR( 0.25f, scaleAt( length * 0.95f, 8.0f ), kKartTolerance ); // 둘 중 작은 쪽

    sw::KartSurfaceZoneDef side;
    side._from               = 0.0f;
    side._to                 = 1.0f;
    side._minOffset          = 1.0f;
    side._maxOffset          = 5.0f;
    side._speedScale         = 0.75f;
    sw::KartTrackDef fullDef = KartTestUtil::makeRingDef( 3, {} );
    fullDef._listSurfaceZone.push_back( side );
    sw::KartTrack full;
    SW_REQUIRE_TRUE( full.initialize( fullDef ) );
    const sw::float3 inZone  = KartTestUtil::makeOffsetPoint( full, full.getLength() * 0.5f, 3.0f );
    const sw::float3 outZone = KartTestUtil::makeOffsetPoint( full, full.getLength() * 0.5f, -3.0f );
    SW_EXPECT_NEAR( 0.75f, full.sampleSurface( inZone._x, inZone._z )._speedScale, kKartTolerance );
    SW_EXPECT_NEAR( 1.0f, full.sampleSurface( outZone._x, outZone._z )._speedScale, kKartTolerance );
}

/**
 * @brief [KartTrackTest] 구간 종류는 자리로 찾고, 수중 구간은 낙하 중력을 줄여 같은 점프가 더 오래 뜬다
 */
SW_TEST_CASE( KartTrackTest, ZoneTypesAndWaterFall )
{
    sw::KartSurfaceZoneDef water;
    water._from          = 0.4f;
    water._to            = 0.6f;
    water._type          = sw::KartZoneType::Water;
    water._gravityScale  = 0.35f;
    sw::KartTrackDef def = KartTestUtil::makeRingDef( 3, {} );
    def._listSurfaceZone.push_back( water );
    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( def ) );
    const sw::float3 wet = KartTestUtil::makeOffsetPoint( track, track.getLength() * 0.5f, 0.0f );
    const sw::float3 dry = KartTestUtil::makeOffsetPoint( track, 0.0f, 0.0f );
    SW_EXPECT_NOT_NULL( track.findZoneAt( wet, sw::KartZoneType::Water ) );
    SW_EXPECT_NULL( track.findZoneAt( wet, sw::KartZoneType::AntiGravity ) );
    SW_EXPECT_NULL( track.findZoneAt( dry, sw::KartZoneType::Water ) );
    SW_EXPECT_NEAR( 0.35f, track.sampleSurface( wet._x, wet._z )._gravityScale, kKartTolerance );
    SW_EXPECT_NEAR( 1.0f, track.sampleSurface( dry._x, dry._z )._gravityScale, kKartTolerance );

    const auto countAirSteps = [&track]( const sw::float3& start )
    {
        sw::KinematicVehicleMotor motor;
        motor.setGround( &track );
        motor.reset( start, 0.0f );
        sw::KinematicVehicleInput jump;
        jump._bJumpPressed = SW_TRUE;
        motor.update( jump, sw::StepSeconds{ 1.0f / 60.0f } );
        int32 steps = 0;
        for ( ; steps < 600 && motor.isAirborne(); ++steps )
        {
            motor.update( sw::KinematicVehicleInput{}, sw::StepSeconds{ 1.0f / 60.0f } );
        }
        return steps;
    };
    const int32 drySteps = countAirSteps( dry );
    SW_EXPECT_TRUE( drySteps > 0 );
    SW_EXPECT_TRUE( countAirSteps( wet ) > drySteps * 2 );
}

/**
 * @brief [KartRaceTest] 반중력 구간에서 맞닿은 두 차는 함께 가속한다(구간 밖이나 떨어져 있으면 아니다)
 */
SW_TEST_CASE_F( KartRaceTest, AntiGravityContactBoostsBoth )
{
    sw::KartSurfaceZoneDef anti;
    anti._from           = 0.4f;
    anti._to             = 0.6f;
    anti._type           = sw::KartZoneType::AntiGravity;
    anti._spinBoost      = sw::Duration::fromSeconds( 1 );
    sw::KartTrackDef def = KartTestUtil::makeRingDef( 3, {} );
    def._listSurfaceZone.push_back( anti );
    open( def, 2 );
    const sw::float3 outside = KartTestUtil::makeOffsetPoint( _track, _track.getLength() * 0.2f, 0.0f );
    _race.placeRacer( 0, outside, 0.0f );
    _race.placeRacer( 1, outside, 0.0f );
    stepTimes( 2 ); // 첫 걸음은 카운트다운을 끝낸다
    SW_EXPECT_FALSE( racer( 0 )._motor.isBoosting() );
    const sw::float3 inside = KartTestUtil::makeOffsetPoint( _track, _track.getLength() * 0.5f, 0.0f );
    _race.placeRacer( 0, inside, 0.0f );
    _race.placeRacer( 1, inside, 0.0f );
    stepTimes( 1 );
    SW_EXPECT_TRUE( racer( 0 )._motor.isBoosting() );
    SW_EXPECT_TRUE( racer( 1 )._motor.isBoosting() );
}

/**
 * @brief [KartRaceTest] 배틀은 맞을 때마다 풍선을 잃고, 다 잃은 차는 뒤 순위로 빠지며, 혼자 남으면 끝난다
 */
SW_TEST_CASE_F( KartRaceTest, BalloonBattleRanksByBalloonsAndEndsWithOneLeft )
{
    _settings._balloonCount = 2;
    _settings._battleTime   = sw::Duration::fromSeconds( 60 );
    _settings._countdown    = sw::Duration::fromSeconds( 0.01 );
    open( KartTestUtil::makeRingDef( 3, {} ), 3 );
    SW_EXPECT_FALSE( _race.setKnockoutPerCut( 1 ) ); // 출발 전이어도 배틀은 탈락 경주가 되지 않는다
    stepTimes( 2 );
    sw::KartItemFragment shell;
    shell._spinTime = sw::Duration::fromSeconds( 1 );
    SW_EXPECT_EQUAL( 2, racer( 1 )._balloonCount );
    SW_EXPECT_TRUE( KartRaceTestAccess::applyHit( _race, 1, 0, sw::hashed_string( "shell" ), shell ) );
    SW_EXPECT_EQUAL( 1, racer( 1 )._balloonCount );
    SW_EXPECT_TRUE( KartRaceTestAccess::applyHit( _race, 1, 0, sw::hashed_string( "shell" ), shell ) );
    SW_EXPECT_EQUAL( 3, racer( 1 )._finishPlace );
    SW_EXPECT_TRUE( racer( 1 )._bEliminated == SW_TRUE );
    SW_EXPECT_EQUAL( 1, _race.getFinishedCount() );
    SW_EXPECT_FALSE( KartRaceTestAccess::applyHit( _race, 1, 0, sw::hashed_string( "shell" ), shell ) ); // 빠진 차는 맞지 않는다
    SW_EXPECT_TRUE( KartRaceTestAccess::applyHit( _race, 2, 0, sw::hashed_string( "shell" ), shell ) );
    SW_EXPECT_TRUE( KartRaceTestAccess::applyHit( _race, 2, 0, sw::hashed_string( "shell" ), shell ) );
    stepTimes( 1 );
    SW_EXPECT_EQUAL( sw::MatchPhase::Ended, _race.getPhase() );
    SW_EXPECT_EQUAL( 1, racer( 0 )._finishPlace );
    SW_EXPECT_EQUAL( 2, racer( 2 )._finishPlace );
}

/** @brief [KartRaceTest] 배틀은 시간이 다하면 풍선이 남은 차가 여럿이어도 끝나고 모두 순위를 받는다. 풍선을 잃은 차가 뒤다 */
SW_TEST_CASE_F( KartRaceTest, BalloonBattleTimeOutRanksEveryKart )
{
    _settings._balloonCount = 3;
    _settings._battleTime   = sw::Duration::fromSeconds( 0.5 );
    open( KartTestUtil::makeRingDef( 3, {} ), 3 );
    stepTimes( 1 );
    SW_REQUIRE_EQUAL( sw::MatchPhase::InProgress, _race.getPhase() );
    sw::KartItemFragment shell;
    shell._spinTime = sw::Duration::fromSeconds( 1 );
    SW_EXPECT_TRUE( KartRaceTestAccess::applyHit( _race, 0, 1, sw::hashed_string( "shell" ), shell ) );
    stepTimes( 60 );
    SW_EXPECT_EQUAL( sw::MatchPhase::Ended, _race.getPhase() );
    SW_EXPECT_EQUAL( 3, _race.getFinishedCount() );
    SW_EXPECT_EQUAL( 3, racer( 0 )._finishPlace );
    SW_EXPECT_EQUAL( 3, racer( 1 )._finishPlace + racer( 2 )._finishPlace );
}

/**
 * @brief [KartTrackTest] 관성 이동: 같은 페달로 1 초 — 내리막 트랙이 평지보다 빠르고, 눈 구간(높은 구름 저항)이 빙판 구간보다 느리며, 빙판은 옆으로 더 미끄러진다
 */
SW_TEST_CASE( KartTrackTest, SlopeAndSurfaceZonesChangeTheKart )
{
    const auto runKart = []( const sw::KartTrackDef& def, float32 seconds, float32 steer, float32& outLateral )
    {
        sw::KartTrack track;
        SW_EXPECT_TRUE( track.initialize( def ) );
        sw::KinematicVehicleMotor motor;
        motor.setGround( &track );
        motor.reset( track.sample( 0.0f )._position, KartTestUtil::computeTrackYaw( track, 0.0f ) );
        sw::KinematicVehicleInput input;
        input._throttle = 1.0f;
        input._steer    = steer;
        for ( int32 stepIndex = 0; stepIndex < sw::MathUtil::roundToInt<int32>( seconds * 60.0f ); ++stepIndex )
        {
            motor.update( input, sw::StepSeconds{ 1.0f / 60.0f } );
        }
        outLateral = sw::MathUtil::abs( sw::KinematicVehicleMotorTestAccess::getLateralSpeed( motor ) );
        return motor.getForwardSpeed();
    };
    float32 lateral = 0.0f;

    const sw::KartTrackDef flatDef  = KartTestUtil::makeRingDef( 3, {} );
    sw::KartTrackDef       hillDef  = flatDef;
    hillDef._listControlPoint[1]._y = -40.0f; // 거리 0 에서 +Z 로 나가면 내리막
    const float32 flat              = runKart( flatDef, 1.0f, 0.0f, lateral );
    const float32 downhill          = runKart( hillDef, 1.0f, 0.0f, lateral );
    SW_EXPECT_TRUE( downhill > flat + 0.5f );

    sw::KartSurfaceZoneDef zone;
    zone._from                = 0.0f;
    zone._to                  = 1.0f;
    sw::KartTrackDef iceDef   = flatDef;
    zone._rollingResistance   = 0.005f;
    zone._gripScale           = 0.15f;
    iceDef._listSurfaceZone   = { zone };
    sw::KartTrackDef snowDef  = flatDef;
    zone._rollingResistance   = 0.3f;
    zone._gripScale           = 0.6f;
    snowDef._listSurfaceZone  = { zone };
    float32       iceLateral  = 0.0f;
    float32       snowLateral = 0.0f;
    const float32 ice         = runKart( iceDef, 1.0f, 0.0f, lateral );
    const float32 snow        = runKart( snowDef, 1.0f, 0.0f, lateral );
    SW_EXPECT_TRUE( ice > snow + 1.0f ); // 0.3·9.81 ≈ 2.9 m/s² 를 1 초 덜 민다
    (void)runKart( iceDef, 1.5f, 1.0f, iceLateral );
    (void)runKart( flatDef, 1.5f, 1.0f, snowLateral );
    SW_EXPECT_TRUE( iceLateral > snowLateral ); // 같은 조향에 빙판은 옆 미끄러짐이 남는다
}

/**
 * @brief [KartTrackTest] 쓸 수 없는 정의는 거절하고 빈 상태가 된다. 결함: 조절점이 모두 한 자리면 길이 0 인 트랙이 유효했다(문이 뜻을 잃어 경기가 끝나지 않는다)
 */
SW_TEST_CASE( KartTrackTest, RefusesUnusableDefinitions )
{
    SW_EXPECT_LOG( "KartTrack.TrackNeedsLeastControl" );
    SW_EXPECT_LOG( "KartTrack.TrackHasNoLength" );
    sw::KartTrack track;

    sw::KartTrackDef fewPoints = KartTestUtil::makeRingDef( 3, {} );
    fewPoints._listControlPoint.resize( 2 );
    SW_EXPECT_FALSE( track.initialize( fewPoints ) );
    SW_EXPECT_FALSE( track.isValid() );

    sw::KartTrackDef noWidth = KartTestUtil::makeRingDef( 3, {} );
    noWidth._width           = 0.0f;
    SW_EXPECT_FALSE( track.initialize( noWidth ) );

    sw::KartTrackDef onePoint = KartTestUtil::makeRingDef( 3, {} );
    for ( sw::float3& point : onePoint._listControlPoint )
    {
        point = sw::float3{ 5.0f, 0.0f, 5.0f };
    }
    SW_EXPECT_FALSE( track.initialize( onePoint ) );
    SW_EXPECT_FALSE( track.isValid() );
    SW_EXPECT_NEAR( 0.0f, track.getLength(), kKartTolerance );

    sw::KartRaceRules noItems = KartTestUtil::makeRaceSettings();
    noItems._bItems           = false;
    sw::KartRace race;
    SW_EXPECT_TRUE( race.initialize( noItems, track, nullptr, nullptr, nullptr ) );
    SW_EXPECT_FALSE( race.addRacer( sw::KinematicVehicleSettings{}, false ).has_value() );
}

/**
 * @brief [KartTrackTest] 중심선은 `SplinePath` 하나다. 같은 조절점이면 손으로 푼 닫힌 Catmull-Rom 꺾은선(조절점 사이 16 표본, 수평 누적 거리)과 길이 · 표본 · 투영 · 문이 같고,
 *        씬 스플라인으로 연 트랙도 같다. 열린 스플라인은 거절한다
 */
SW_TEST_CASE( KartTrackTest, TrackReadsTheSharedSpline )
{
    SW_EXPECT_LOG( "KartTrack.SplineNotClosed" );
    const sw::KartTrackDef def = KartTestUtil::makeRingDef( 3, { 0.5f } );
    sw::KartTrack          track;
    SW_REQUIRE_TRUE( track.initialize( def ) );

    const sw::vector<sw::float3>& listPoint    = def._listControlPoint;
    const size_t                  pointCount   = listPoint.size();
    constexpr int32               kSampleCount = 16;
    sw::vector<sw::float3>        listExpected;
    for ( size_t pointIndex = 0; pointIndex < pointCount; ++pointIndex )
    {
        for ( int32 sampleIndex = 0; sampleIndex < kSampleCount; ++sampleIndex )
        {
            const float32 t = static_cast<float32>( sampleIndex ) / static_cast<float32>( kSampleCount );
            listExpected.push_back( sw::float3::catmullRom( listPoint[( pointIndex + pointCount - 1 ) % pointCount], listPoint[pointIndex], listPoint[( pointIndex + 1 ) % pointCount],
                                                            listPoint[( pointIndex + 2 ) % pointCount], t ) );
        }
    }
    sw::vector<float32> listExpectedDistance;
    float32             expectedLength = 0.0f;
    for ( size_t index = 0; index < listExpected.size(); ++index )
    {
        listExpectedDistance.push_back( expectedLength );
        const sw::float3& from = listExpected[index];
        const sw::float3& to   = listExpected[( index + 1 ) % listExpected.size()];
        expectedLength += sw::MathUtil::sqrt( ( to._x - from._x ) * ( to._x - from._x ) + ( to._z - from._z ) * ( to._z - from._z ) );
    }
    SW_EXPECT_NEAR( expectedLength, track.getLength(), 0.01f );
    for ( size_t index = 0; index < listExpected.size(); index += 7 )
    {
        SW_EXPECT_NEAR( 0.0f, sw::float3::getDistance( listExpected[index], track.sample( listExpectedDistance[index] )._position ), 1.0e-3f );
        SW_EXPECT_NEAR( listExpectedDistance[index], track.project( listExpected[index] )._distance, 0.01f );
    }
    SW_EXPECT_NEAR( expectedLength * 0.5f, track.getGate( 1 )._distance, 0.01f );

    sw::SplinePath scenePath;
    SW_REQUIRE_TRUE( scenePath.initialize( listPoint, sw::SplineType::CatmullRom, true, kSampleCount ) );
    sw::KartTrackDef sceneDef = def;
    sceneDef._listControlPoint.clear(); // 씬 스플라인 트랙은 점을 적지 않는다
    sw::KartTrack sceneTrack;
    SW_REQUIRE_TRUE( sceneTrack.initialize( sceneDef, scenePath ) );
    SW_EXPECT_NEAR( track.getLength(), sceneTrack.getLength(), 1.0e-4f );
    SW_EXPECT_NEAR( track.getGate( 1 )._distance, sceneTrack.getGate( 1 )._distance, 1.0e-4f );

    sw::SplinePath openPath;
    SW_REQUIRE_TRUE( openPath.initialize( listPoint, sw::SplineType::CatmullRom, false, kSampleCount ) );
    SW_EXPECT_FALSE( sceneTrack.initialize( sceneDef, openPath ) );
    SW_EXPECT_FALSE( sceneTrack.isValid() );
}

/**
 * @brief [KartTrackTest] 씬 길 싣기: 폭은 길 단면 폭이고, 구간을 적은 표면 구간은 거리 범위를 길 구간에서 읽으며 적지 않은 구간은 그대로다. 없는 구간 · 길 없이 구간을 적으면 거절한다
 */
SW_TEST_CASE( KartTrackTest, RoadSuppliesWidthAndZoneSpans )
{
    SW_EXPECT_LOG( "KartRacing.RoadSectionMissing" );
    sw::SplineRoadShape road;
    road._profile._width = 9.0f;
    sw::SplineRoadSection sand;
    sand._id   = "sand";
    sand._from = 0.7f;
    sand._to   = 0.74f;
    road._listSection.push_back( sand );

    sw::KartTrackDef       def = KartTestUtil::makeRingDef( 3, {} );
    sw::KartSurfaceZoneDef fromRoad;
    fromRoad._section    = "sand";
    fromRoad._speedScale = 0.6f;
    sw::KartSurfaceZoneDef ownSpan;
    ownSpan._from        = 0.1f;
    ownSpan._to          = 0.2f;
    def._listSurfaceZone = { fromRoad, ownSpan };

    sw::KartTrackDef applied = def;
    SW_REQUIRE_TRUE( applied.applyRoad( &road ) );
    SW_EXPECT_NEAR( 9.0f, applied._width, kKartTolerance );
    SW_EXPECT_NEAR( 0.7f, applied._listSurfaceZone[0]._from, kKartTolerance );
    SW_EXPECT_NEAR( 0.74f, applied._listSurfaceZone[0]._to, kKartTolerance );
    SW_EXPECT_NEAR( 0.1f, applied._listSurfaceZone[1]._from, kKartTolerance );
    SW_EXPECT_NEAR( 0.2f, applied._listSurfaceZone[1]._to, kKartTolerance );
    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( applied ) );
    SW_EXPECT_NEAR( 9.0f, track.getWidth(), kKartTolerance );
    const sw::KartTrack::Frame frame = track.sample( track.getLength() * 0.72f );
    SW_EXPECT_NEAR( 0.6f, track.sampleSurface( frame._position._x, frame._position._z )._speedScale, kKartTolerance );

    sw::KartTrackDef noRoad = def;
    SW_EXPECT_FALSE( noRoad.applyRoad( nullptr ) );
    road._listSection.clear();
    sw::KartTrackDef missing = def;
    SW_EXPECT_FALSE( missing.applyRoad( &road ) );
    sw::KartTrackDef plain = KartTestUtil::makeRingDef( 3, {} );
    SW_EXPECT_TRUE( plain.applyRoad( nullptr ) ); // 구간을 적지 않은 트랙은 길 없이도 된다
    SW_EXPECT_NEAR( 12.0f, plain._width, kKartTolerance );
}

/**
 * @brief [KartTrackTest] 카탈로그: 트랙 하나의 칸을 읽는다. 점이 모자란 트랙 · 모르는 자식 · 모르는 원소 · 겹친 id 는 오류이고 파일째 로드 실패다
 */
SW_TEST_CASE( KartTrackTest, CatalogReportsBrokenTracks )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SW_EXPECT_LOG( "KartTrack.TrackNeedsMorePoint" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    constexpr const utf8* kBrokenXML = R"(<KartTrackCatalog>
  <Track id="ring" name="Ring" width="12" laps="2"><Point x="100" z="0"/><Point x="0" z="100"/><Point x="-100" z="0"/></Track>
  <Track id="ring" name="First" width="20" laps="9"><Point x="100" z="0"/><Point x="0" z="100"/><Point x="-100" z="0"/></Track>
  <Track id="short" name="Short"><Point x="0" z="0"/></Track>
  <Track id="odd" name="Odd"><Point x="1" z="0"/><Point x="0" z="1"/><Point x="-1" z="0"/><Bridge/></Track>
  <Mystery/>
</KartTrackCatalog>)";
    sw::KartTrackCatalog  broken;
    SW_EXPECT_FALSE( broken.loadFromDetachedText( kBrokenXML, "KartTest" ) );
    SW_EXPECT_TRUE( broken.isEmpty() );

    constexpr const utf8* kTrackXML = R"(<KartTrackCatalog>
  <Track id="ring" name="Ring" width="12" laps="2" samples="4">
    <Point x="100" z="0"/><Point x="0" z="100"/><Point x="-100" z="0"/><Point x="0" z="-100"/>
    <Checkpoint at="0.5"/><Checkpoint at="0.25"/>
    <ItemBox at="0.5" offset="-3"/>
    <BoostPad at="0.2" duration="1"/>
    <Surface from="0.6" to="0.65" scale="0.4"/>
  </Track>
</KartTrackCatalog>)";
    sw::KartTrackCatalog  catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kTrackXML, "KartTest" ) );
    const sw::KartTrackDef* pDef = catalog.find( "ring" );
    SW_REQUIRE_TRUE( pDef != nullptr );
    SW_EXPECT_EQUAL( 2, pDef->_lapCount );

    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( *pDef ) );
    SW_EXPECT_EQUAL( 2, track.getCheckpointCount() );
    SW_EXPECT_EQUAL( size_t( 1 ), track.getItemBoxPositions().size() );
    SW_EXPECT_EQUAL( size_t( 1 ), track.getDef()._listBoostPad.size() );
    SW_EXPECT_NEAR( track.getLength() * 0.25f, track.getGate( 1 )._distance, 0.01f );
}

/**
 * @brief [KartItemsTest] 순위 표 고르기: 순위 구간, 어느 구간에도 들지 않으면 가장 가까운 표, 기준 인원에 맞춰 늘리기(꼴찌는 늘 꼴찌 표), 표가 없으면 없음
 */
SW_TEST_CASE( KartItemsTest, RankTableSelection )
{
    sw::KartItemCatalog catalog;
    SW_EXPECT_TRUE( sw::KartItemCatalogTestAccess::findRankTable( catalog, 1, 4 ) == nullptr );
    sw::DeterministicRandom32 random;
    random.setSeed( 3 );
    SW_EXPECT_TRUE( catalog.rollItem( 1, 4, random ).empty() );

    sw::LootEntry front;
    front._itemID = "banana";
    sw::LootEntry back;
    back._itemID = "red";
    SW_REQUIRE_TRUE( sw::KartItemCatalogTestAccess::addRankTable( catalog, 1, 4, { front } ).has_value() );
    SW_REQUIRE_TRUE( sw::KartItemCatalogTestAccess::addRankTable( catalog, 8, 5, { back } ).has_value() ); // 뒤집어 적어도 된다
    SW_EXPECT_FALSE( sw::KartItemCatalogTestAccess::addRankTable( catalog, 4, 1, { back } ).has_value() ); // 같은 구간은 앞 표를 지킨다
    SW_EXPECT_EQUAL( 1, sw::KartItemCatalogTestAccess::findRankTable( catalog, 1, 8 )->_fromPlace );
    SW_EXPECT_EQUAL( 5, sw::KartItemCatalogTestAccess::findRankTable( catalog, 5, 8 )->_fromPlace );
    SW_EXPECT_EQUAL( 8, sw::KartItemCatalogTestAccess::findRankTable( catalog, 5, 8 )->_toPlace );
    SW_EXPECT_EQUAL( 5, sw::KartItemCatalogTestAccess::findRankTable( catalog, 99, 0 )->_fromPlace ); // 가장 가까운 표
    SW_EXPECT_EQUAL( 1, sw::KartItemCatalogTestAccess::findRankTable( catalog, -3, 0 )->_fromPlace );

    // 기준 인원은 루트 속성 `places` 로만 정한다.
    sw::KartItemCatalog scaled;
    SW_REQUIRE_TRUE( scaled.loadFromDetachedText( R"(<KartItemCatalog places="8">
  <RankTable from="1" to="4"><Entry item="banana"/></RankTable>
  <RankTable from="5" to="8"><Entry item="red"/></RankTable>
</KartItemCatalog>)",
                                                  "KartTest" ) );
    SW_EXPECT_EQUAL( 1, sw::KartItemCatalogTestAccess::findRankTable( scaled, 1, 4 )->_fromPlace );
    SW_EXPECT_EQUAL( 5, sw::KartItemCatalogTestAccess::findRankTable( scaled, 4, 4 )->_fromPlace ); // 넷 중 꼴찌 = 여덟 중 꼴찌
    SW_EXPECT_EQUAL( 1, sw::KartItemCatalogTestAccess::findRankTable( scaled, 2, 4 )->_fromPlace ); // 1 + round( 1/3 × 7 ) = 3
    SW_EXPECT_EQUAL( 1, sw::KartItemCatalogTestAccess::findRankTable( scaled, 1, 1 )->_fromPlace ); // 혼자면 늘리지 않는다
}

/**
 * @brief [KartItemsTest] XML 표로 굴리기: 순위에 맞는 아이템이 나오고 확률은 가중치 몫이다. 시드가 같으면 같다
 */
SW_TEST_CASE( KartItemsTest, RollsByPlace )
{
    sw::KartItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kKartItemsXML, "KartTest" ) );
    sw::DeterministicRandom32 random;
    random.setSeed( 3 );
    for ( int32 roll = 0; roll < 8; ++roll )
    {
        SW_EXPECT_EQUAL( sw::hashed_string( "banana" ), catalog.rollItem( 1, 4, random ) );
    }
    SW_EXPECT_EQUAL( size_t( 3 ), catalog.getItemIDs().size() ); // banana · green · red, 겹침 없이
    SW_EXPECT_NEAR( 1.0f, catalog.computeItemChance( 1, 4, "banana" ), kKartTolerance );
    SW_EXPECT_NEAR( 0.25f, catalog.computeItemChance( 3, 4, "green" ), kKartTolerance );
    SW_EXPECT_NEAR( 0.75f, catalog.computeItemChance( 3, 4, "red" ), kKartTolerance );
    SW_EXPECT_NEAR( 0.0f, catalog.computeItemChance( 3, 4, "banana" ), kKartTolerance );

    sw::DeterministicRandom32 left;
    sw::DeterministicRandom32 right;
    left.setSeed( 9 );
    right.setSeed( 9 );
    for ( int32 roll = 0; roll < 16; ++roll )
    {
        SW_EXPECT_TRUE( catalog.rollItem( 3, 4, left ) == catalog.rollItem( 3, 4, right ) );
    }
}

/**
 * @brief [KartItemsTest] 깨진 표가 하나라도 있으면 파일째 거절하고 모두 알린다: 항목 없음, 뒤집힌 범위, 모르는 원소(옛 `<Item>` 줄 포함), 표 없음. 모르는 아이템은 다른 파일이라 경기를 열 때 본다(`KartRaceTest.ItemsFlyByTheirProjectile`)
 */
SW_TEST_CASE( KartItemsTest, ReportsBrokenTables )
{
    SW_EXPECT_LOG( "KartItems.RankTableNeedsEntryChildren" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    constexpr const utf8* kBrokenXML = R"(<KartItemCatalog>
  <RankTable from="1" to="1"><Entry item="banana"/></RankTable>
  <Item id="banana" type="Banana" projectile="banana"/>
  <RankTable from="3" to="3"/>
  <RankTable from="5" to="4"><Entry item="banana"/></RankTable>
  <Mystery/>
</KartItemCatalog>)";
    // 틀린 원소가 하나라도 있으면 파일째 거절한다. 맞게 적힌 첫 표도 남지 않는다
    sw::KartItemCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( kBrokenXML, "KartTest" ) );
    SW_EXPECT_TRUE( sw::KartItemCatalogTestAccess::findRankTable( catalog, 1, 0 ) == nullptr );

    SW_EXPECT_LOG( "XMLCatalog.NoEntries" );
    sw::KartItemCatalog   noItems;
    constexpr const utf8* kNoItemsXML = R"(<KartItemCatalog/>)";
    SW_EXPECT_FALSE( noItems.loadFromDetachedText( kNoItemsXML, "KartTest" ) );
}

/**
 * @brief [KartAITest] 아이템 판단: 받자마자는 안 쓰고 오래 들고 있지 않는다. 바나나는 뒤 차, 껍질은 앞 차 거리(없으면 안 쓴다), 방어막은 없을 때만
 */
SW_TEST_CASE( KartAITest, ItemDecisions )
{
    sw::KartAIDriver driver;
    driver.setSettings( KartTestUtil::makeAISettings() ); // 들고 있는 시간 · 사거리는 설정 칸이다(0.8 초 · 8 초 · 껍질 45 m · 바나나 15 m)
    sw::KartAIDriver::Context context;
    SW_EXPECT_FALSE( driver.shouldUseItem( context ) ); // 아이템 없음

    context._bHasItem     = SW_TRUE;
    context._itemHeldTime = 0.5f;
    context._itemType     = sw::KartItemType::Booster;
    SW_EXPECT_FALSE( driver.shouldUseItem( context ) ); // 받은 지 얼마 안 됐다
    context._itemHeldTime = 1.0f;
    SW_EXPECT_TRUE( driver.shouldUseItem( context ) );
    context._itemType = sw::KartItemType::LeaderShell;
    SW_EXPECT_TRUE( driver.shouldUseItem( context ) );

    context._itemType = sw::KartItemType::Banana;
    SW_EXPECT_FALSE( driver.shouldUseItem( context ) ); // 뒤 차 없음(-1)
    context._gapBehind = 16.0f;
    SW_EXPECT_FALSE( driver.shouldUseItem( context ) );
    context._gapBehind = 15.0f;
    SW_EXPECT_TRUE( driver.shouldUseItem( context ) );

    context._itemType = sw::KartItemType::GreenShell;
    SW_EXPECT_FALSE( driver.shouldUseItem( context ) );
    context._gapAhead = 45.0f;
    SW_EXPECT_TRUE( driver.shouldUseItem( context ) );
    context._gapAhead = 45.5f;
    SW_EXPECT_FALSE( driver.shouldUseItem( context ) );
    context._itemType = sw::KartItemType::RedShell;
    SW_EXPECT_FALSE( driver.shouldUseItem( context ) );

    context._itemHeldTime = 8.0f; // 더 들고 있지 않는다
    SW_EXPECT_TRUE( driver.shouldUseItem( context ) );

    context._itemHeldTime = 1.0f;
    context._itemType     = sw::KartItemType::Shield;
    SW_EXPECT_TRUE( driver.shouldUseItem( context ) );
    context._bShielded = SW_TRUE;
    SW_EXPECT_FALSE( driver.shouldUseItem( context ) );
}

/**
 * @brief [KartAITest] 운전: 겨눈 쪽으로 꺾고, 곡선이 크면 드리프트를 걸었다가 펴지면 놓으며, 아주 급하면 페달을 늦춘다. 빈 트랙은 입력이 없다
 */
SW_TEST_CASE( KartAITest, SteeringAndDrift )
{
    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );
    sw::KinematicVehicleSettings vehicle;
    vehicle._drift._minSpeed = 0.0f;
    sw::KinematicVehicleMotor motor;
    motor.setSettings( vehicle );
    motor.setGround( &track );
    const sw::float3 start = track.sample( 0.0f )._position;
    const float32    yaw   = KartTestUtil::computeTrackYaw( track, 0.0f );

    sw::KartAIDriver driver;
    sw::KartAIRules  settings = KartTestUtil::makeAISettings();
    settings._driftStartAngle = 3.0f; // 드리프트 없이 조향만 본다
    driver.setSettings( settings );
    motor.reset( start, yaw + 1.2f ); // 길보다 오른쪽을 본다
    SW_EXPECT_NEAR( -1.0f, driver.updateInput( track, motor, 0.0f )._steer, kKartTolerance );
    motor.reset( start, yaw - 1.2f );
    SW_EXPECT_NEAR( 1.0f, driver.updateInput( track, motor, 0.0f )._steer, kKartTolerance );
    SW_EXPECT_NEAR( 1.0f, driver.updateInput( track, motor, 0.0f )._throttle, kKartTolerance );

    settings._brakeAngle = 0.1f;
    driver.setSettings( settings );
    SW_EXPECT_NEAR( 0.4f, driver.updateInput( track, motor, 0.0f )._throttle, kKartTolerance );

    settings._brakeAngle      = 2.2f;
    settings._driftStartAngle = 0.1f;
    settings._driftEndAngle   = 0.01f;
    driver.setSettings( settings );
    const sw::KinematicVehicleInput drifting = driver.updateInput( track, motor, 0.0f );
    SW_EXPECT_EQUAL( -1, driver.getDriftSide() ); // 왼쪽 곡선
    SW_EXPECT_TRUE( drifting._bDriftHeld != SW_FALSE );
    SW_EXPECT_NEAR( -1.0f, drifting._steer, kKartTolerance ); // 걸 때는 그쪽으로 꺾는다

    settings._driftEndAngle = 1.0f;
    driver.setSettings( settings );
    SW_EXPECT_TRUE( driver.updateInput( track, motor, 0.0f )._bDriftHeld == SW_FALSE );
    SW_EXPECT_EQUAL( 0, driver.getDriftSide() );

    sw::KartTrack empty;
    SW_EXPECT_NEAR( 0.0f, driver.updateInput( empty, motor, 0.0f )._throttle, kKartTolerance );
}

/**
 * @brief [KartGhostTest] 입력 양자화: 축을 범위로 자르고 단추를 옮긴다. 한 번 거친 입력은 다시 거쳐도 그대로다(기록하는 차와 재생이 같은 값으로 달린다)
 */
SW_TEST_CASE( KartGhostTest, QuantizesInput )
{
    sw::KinematicVehicleInput input;
    input._throttle                  = 5.0f;
    input._steer                     = -5.0f;
    input._bDriftHeld                = SW_TRUE;
    input._bJumpPressed              = SW_TRUE;
    const sw::KartGhost::Frame frame = KartGhostTestAccess::encodeInput( input, true );
    SW_EXPECT_EQUAL( 127, static_cast<int32>( frame._throttle ) );
    SW_EXPECT_EQUAL( -127, static_cast<int32>( frame._steer ) );
    const sw::KartGhostButton kPressed = sw::EnumUtil::setFlag( sw::EnumUtil::setFlag( sw::KartGhostButton::Drift, sw::KartGhostButton::Jump ), sw::KartGhostButton::UseItem );
    SW_EXPECT_EQUAL( kPressed, frame._buttons );

    const sw::KinematicVehicleInput decoded = sw::KartGhost::decodeInput( frame );
    SW_EXPECT_NEAR( 1.0f, decoded._throttle, kKartTolerance );
    SW_EXPECT_NEAR( -1.0f, decoded._steer, kKartTolerance );
    SW_EXPECT_TRUE( decoded._bDriftHeld != SW_FALSE );
    SW_EXPECT_TRUE( decoded._bBoostPressed == SW_FALSE );

    input._throttle                       = 0.3333f;
    input._steer                          = -0.71f;
    const sw::KinematicVehicleInput once  = sw::KartGhost::quantizeInput( input );
    const sw::KinematicVehicleInput twice = sw::KartGhost::quantizeInput( once );
    SW_EXPECT_TRUE( once._throttle == twice._throttle );
    SW_EXPECT_TRUE( once._steer == twice._steer );
    SW_EXPECT_NEAR( 0.3333f, once._throttle, 0.01f );
}

/**
 * @brief [KartGhostTest] 프레임 쓰기와 읽기가 맞고, 범위 밖 축(-128)은 쓰지 않으며, 비트가 모자라면 읽지 못한다
 */
SW_TEST_CASE( KartGhostTest, FrameBits )
{
    sw::KartGhost::Frame frame;
    frame._throttle = -127;
    frame._steer    = 42;
    frame._buttons  = sw::KartGhostButton::Boost;
    sw::BitWriter writer;
    SW_REQUIRE_TRUE( KartGhostTestAccess::writeFrame( writer, frame ) );

    sw::KartGhost::Frame broken;
    broken._throttle = -128;
    sw::BitWriter brokenWriter;
    SW_EXPECT_FALSE( KartGhostTestAccess::writeFrame( brokenWriter, broken ) );

    const sw::vector<uint8> bytes = writer.releaseBytes();
    sw::BitReader           reader( bytes.data(), static_cast<int32>( bytes.size() ) );
    sw::KartGhost::Frame    read;
    SW_REQUIRE_TRUE( KartGhostTestAccess::readFrame( reader, read ) );
    SW_EXPECT_EQUAL( -127, static_cast<int32>( read._throttle ) );
    SW_EXPECT_EQUAL( 42, static_cast<int32>( read._steer ) );
    SW_EXPECT_EQUAL( sw::KartGhostButton::Boost, read._buttons );

    sw::BitReader emptyReader( bytes.data(), 0 );
    SW_EXPECT_FALSE( KartGhostTestAccess::readFrame( emptyReader, read ) );
}

/**
 * @brief [KartGhostTest] 왕복은 머리와 프레임을 지키고 쓰던 버퍼를 다시 써도 된다. 깨진 바이트는 거절하고 상태를 둔다. 결함: 음수 기록을 받았다(0 은 "끝까지 달리지 않음" 인데 음수는 뜻이 없다). 결함: 0 에 가까운 걸음을 받아 재생이 멈췄다
 */
SW_TEST_CASE( KartGhostTest, SerializeRoundTripAndRejection )
{
    sw::KartGhost ghost;
    ghost.begin( sw::float3{ 1.0f, 2.0f, 3.0f }, 0.5f, 0.125f );
    sw::KinematicVehicleInput input;
    input._throttle = 1.0f;
    ghost.record( input );
    input._steer = -1.0f;
    ghost.record( input, true );
    ghost.setFinishTime( 9.5f );

    sw::vector<uint8> buffer{ 1, 2, 3 }; // 앞의 내용은 버린다
    SW_REQUIRE_TRUE( ghost.serialize( buffer ) );

    sw::KartGhost restored;
    SW_REQUIRE_TRUE( restored.deserialize( buffer.data(), static_cast<int32>( buffer.size() ) ) );
    SW_REQUIRE_EQUAL( 2, restored.getFrameCount() );
    SW_EXPECT_NEAR( 2.0f, restored.getStartPosition()._y, kKartTolerance );
    SW_EXPECT_NEAR( 0.5f, restored.getStartYaw(), kKartTolerance );
    SW_EXPECT_NEAR( 0.125f, restored.getStep(), kKartTolerance );
    SW_EXPECT_NEAR( 9.5f, restored.getFinishTime(), kKartTolerance );
    SW_EXPECT_EQUAL( sw::KartGhostButton::UseItem, restored.getFrames()[1]._buttons );

    SW_EXPECT_FALSE( restored.deserialize( nullptr, 10 ) );
    SW_EXPECT_FALSE( restored.deserialize( buffer.data(), 0 ) );
    SW_EXPECT_FALSE( restored.deserialize( buffer.data(), 12 ) ); // 머리 중간에서 잘렸다

    const sw::FormatDesc& ghostFormat = sw::KartGhost::kFormat;
    const auto            read        = [&restored]( const sw::vector<uint8>& bytes )
    { return restored.deserialize( bytes.data(), static_cast<int32>( bytes.size() ) ); };
    SW_EXPECT_TRUE( read( KartTestUtil::writeGhostHead( ghostFormat, 0.1f, 0.0f, 0 ) ) ); // 형식은 맞다
    SW_REQUIRE_TRUE( restored.deserialize( buffer.data(), static_cast<int32>( buffer.size() ) ) );

    SW_EXPECT_FALSE( read( KartTestUtil::writeGhostHead( sw::FormatDesc{ "NOPE" }, 0.1f, 0.0f, 0 ) ) );
    SW_EXPECT_FALSE( read( KartTestUtil::writeGhostHead( ghostFormat, 0.0f, 0.0f, 0 ) ) );
    SW_EXPECT_FALSE( read( KartTestUtil::writeGhostHead( ghostFormat, -0.1f, 0.0f, 0 ) ) );
    SW_EXPECT_FALSE( read( KartTestUtil::writeGhostHead( ghostFormat, std::numeric_limits<float32>::quiet_NaN(), 0.0f, 0 ) ) );
    // 결함: 0 에 가까운 양수 걸음을 받아, 재생의 고정 걸음 타이머가 한 프레임에 수십억 걸음을 돌며 멈췄다
    SW_EXPECT_FALSE( read( KartTestUtil::writeGhostHead( ghostFormat, std::numeric_limits<float32>::denorm_min(), 0.0f, 0 ) ) );
    SW_EXPECT_FALSE( read( KartTestUtil::writeGhostHead( ghostFormat, sw::KartGhost::kMinStep * 0.5f, 0.0f, 0 ) ) );
    SW_EXPECT_TRUE( read( KartTestUtil::writeGhostHead( ghostFormat, sw::KartGhost::kMinStep, 0.0f, 0 ) ) );
    SW_REQUIRE_TRUE( restored.deserialize( buffer.data(), static_cast<int32>( buffer.size() ) ) );
    SW_EXPECT_FALSE( read( KartTestUtil::writeGhostHead( ghostFormat, 0.1f, -1.0f, 0 ) ) );
    SW_EXPECT_FALSE( read( KartTestUtil::writeGhostHead( ghostFormat, 0.1f, 0.0f, 1000000 ) ) ); // 남은 바이트로 담을 수 없는 수
    SW_EXPECT_EQUAL( 2, restored.getFrameCount() );
}

/**
 * @brief [KartGhostTest] 재생: 프레임 시간을 고정 걸음으로 나누고 기록이 끝나면 멈춘다. 열지 않은 재생은 끝난 상태다
 */
SW_TEST_CASE( KartGhostTest, PlayerStopsAtEnd )
{
    sw::KartGhost ghost;
    ghost.begin( sw::float3{}, 0.0f, 0.125f );
    for ( int32 frame = 0; frame < 3; ++frame )
    {
        ghost.record( sw::KinematicVehicleInput{} );
    }
    sw::KartTrack track;
    SW_REQUIRE_TRUE( track.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );
    sw::KartGhostPlayer player;
    player.initialize( ghost, sw::KinematicVehicleSettings{}, track );
    SW_EXPECT_FALSE( KartGhostPlayerTestAccess::isFinished( player ) );
    SW_EXPECT_EQUAL( 2, player.advance( sw::GameSeconds{ 0.25f } ) );
    SW_EXPECT_EQUAL( 1, player.advance( sw::GameSeconds{ 0.25f } ) ); // 두 걸음 몫이지만 하나 남았다
    SW_EXPECT_TRUE( KartGhostPlayerTestAccess::isFinished( player ) );
    SW_EXPECT_EQUAL( 3, getFrameIndex( player ) );
    SW_EXPECT_FALSE( KartGhostPlayerTestAccess::step( player ) );
    SW_EXPECT_EQUAL( 0, player.advance( sw::GameSeconds{ 0.25f } ) );

    sw::KartGhostPlayer empty;
    SW_EXPECT_TRUE( KartGhostPlayerTestAccess::isFinished( empty ) );
    SW_EXPECT_FALSE( KartGhostPlayerTestAccess::step( empty ) );
}

/**
 * @brief [KartRaceTest] 결함: 격자에 서기 전에 기록을 걸면 출발 위치가 틀려 재생이 다른 길로 갔다. 양자화한 입력과 부스트 패드까지 같은 순서로 돌아 경로가 같다
 */
SW_TEST_CASE_F( KartRaceTest, GhostReplaysSamePath )
{
    sw::KartBoostPadDef pad;
    pad._at              = 0.02f;
    pad._width           = 30.0f;
    pad._length          = 8.0f;
    sw::KartTrackDef def = KartTestUtil::makeRingDef( 3, {} );
    def._listBoostPad.push_back( pad );

    SW_REQUIRE_TRUE( _track.initialize( def ) );
    initializeRace( _race, _settings );
    SW_REQUIRE_TRUE( _race.addRacer( sw::KinematicVehicleSettings{}, false ) == 0 );
    sw::KartGhost ghost;
    _race.startGhostRecording( 0, ghost ); // 출발 전에 건다
    _race.start();
    SW_EXPECT_NEAR( racer( 0 )._motor.getPosition()._x, ghost.getStartPosition()._x, kKartTolerance );
    SW_EXPECT_NEAR( racer( 0 )._motor.getPosition()._z, ghost.getStartPosition()._z, kKartTolerance );

    constexpr int32 kStepCount = 300;
    for ( int32 stepIndex = 0; stepIndex < kStepCount; ++stepIndex )
    {
        sw::KartRacerInput input;
        input._vehicle._throttle = 1.0f;
        input._vehicle._steer    = stepIndex % 60 < 30 ? 0.123f : -0.2f;
        _race.setInput( 0, input );
        KartRaceTestAccess::step( _race );
    }
    SW_REQUIRE_EQUAL( kStepCount, ghost.getFrameCount() );
    SW_EXPECT_TRUE( countEvents( sw::KartRaceEvent::Type::BoostPad ) >= 1 ); // 패드를 밟은 판이다

    sw::KartGhostPlayer player;
    player.initialize( ghost, sw::KinematicVehicleSettings{}, _track );
    while ( KartGhostPlayerTestAccess::step( player ) )
    {
    }
    SW_EXPECT_EQUAL( kStepCount, getFrameIndex( player ) );
    SW_EXPECT_NEAR( racer( 0 )._motor.getPosition()._x, player.getMotor().getPosition()._x, kKartTolerance );
    SW_EXPECT_NEAR( racer( 0 )._motor.getPosition()._z, player.getMotor().getPosition()._z, kKartTolerance );
}

/**
 * @brief [KartRaceTest] 단계: 차가 없으면 시작하지 않고, 카운트다운 동안은 시간이 흐르지 않으며, 시작 뒤에는 차를 더하지 못한다. 열지 않은 경기에는 더하지 못한다
 */
SW_TEST_CASE_F( KartRaceTest, PhasesAndCountdown )
{
    SW_REQUIRE_TRUE( _track.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );
    _settings._countdown = sw::Duration::fromSeconds( 0.25 );
    _settings._step      = 0.1f;
    initializeRace( _race, _settings );
    _race.start();
    SW_EXPECT_EQUAL( sw::MatchPhase::Waiting, _race.getPhase() );
    SW_EXPECT_EQUAL( 0, _race.update( sw::GameSeconds{ 0.0f } ) );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_EQUAL( sw::MatchPhase::Waiting, _race.getPhase() );

    SW_EXPECT_TRUE( _race.addRacer( sw::KinematicVehicleSettings{}, false ) == 0 );
    _race.start();
    SW_EXPECT_EQUAL( sw::MatchPhase::Warmup, _race.getPhase() );
    SW_EXPECT_FALSE( _race.addRacer( sw::KinematicVehicleSettings{}, false ).has_value() );
    SW_EXPECT_EQUAL( 1, racer( 0 )._place );

    KartRaceTestAccess::step( _race );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_EQUAL( sw::MatchPhase::Warmup, _race.getPhase() );
    SW_EXPECT_NEAR( 0.0f, KartRaceTestAccess::getRaceTime( _race ), kKartTolerance );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_EQUAL( sw::MatchPhase::InProgress, _race.getPhase() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::RaceStarted ) );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_NEAR( 0.1f, KartRaceTestAccess::getRaceTime( _race ), kKartTolerance );

    sw::KartRace noTrack; // 열지 않은 경기다
    SW_EXPECT_FALSE( noTrack.addRacer( sw::KinematicVehicleSettings{}, false ).has_value() );
    SW_EXPECT_TRUE( noTrack.findRacer( 0 ) == nullptr );
    SW_EXPECT_FALSE( KartRaceTestAccess::findRacerAtPlace( noTrack, 1 ).has_value() );
}

/**
 * @brief [KartRaceTest] 바퀴: 체크포인트를 차례로 다 지나야 오른다. 앞뒤로 넘나들면 통과가 취소되고, 결승선을 뒤로 넘으면 바퀴와 기록을 되돌린다. 마지막 바퀴 뒤에 결승이다
 */
SW_TEST_CASE_F( KartRaceTest, LapsRequireEveryCheckpointInOrder )
{
    open( KartTestUtil::makeRingDef( 2, { 0.25f, 0.5f, 0.75f } ), 1 );
    SW_EXPECT_EQUAL( 0, racer( 0 )._lap );

    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) ); // 출발 격자에서 결승선을 넘으면 1 바퀴째
    SW_EXPECT_EQUAL( 1, racer( 0 )._lap );
    SW_EXPECT_EQUAL( 0, racer( 0 )._nextCheckpoint );
    SW_EXPECT_EQUAL( 0, countEvents( sw::KartRaceEvent::Type::LapCompleted ) );

    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) ); // 체크포인트 없이 — 지름길
    SW_EXPECT_EQUAL( 1, racer( 0 )._lap );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::CheckpointMissed ) );

    SW_REQUIRE_TRUE( driveGate( 0, 2, true ) ); // 순서가 틀렸다
    SW_EXPECT_EQUAL( 0, racer( 0 )._nextCheckpoint );
    SW_REQUIRE_TRUE( driveGate( 0, 1, true ) );
    SW_EXPECT_EQUAL( 1, racer( 0 )._nextCheckpoint );
    SW_REQUIRE_TRUE( driveGate( 0, 1, false ) ); // 뒤로 지나면 취소
    SW_EXPECT_EQUAL( 0, racer( 0 )._nextCheckpoint );
    SW_REQUIRE_TRUE( driveGate( 0, 1, true ) );
    SW_REQUIRE_TRUE( driveGate( 0, 2, true ) );
    SW_REQUIRE_TRUE( driveGate( 0, 3, true ) );
    SW_EXPECT_EQUAL( 3, racer( 0 )._nextCheckpoint );

    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) );
    SW_EXPECT_EQUAL( 2, racer( 0 )._lap );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::LapCompleted ) );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::FinalLap ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), racer( 0 )._listLapStepCount.size() );
    SW_EXPECT_TRUE( racer( 0 )._bestLapTime.has_value() );
    SW_EXPECT_TRUE( raceBestLapTime().has_value() );

    SW_REQUIRE_TRUE( driveGate( 0, 1, true ) );
    SW_REQUIRE_TRUE( driveGate( 0, 2, true ) );
    SW_REQUIRE_TRUE( driveGate( 0, 3, true ) );
    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) );
    SW_EXPECT_EQUAL( sw::MatchPhase::Ended, _race.getPhase() );
    SW_EXPECT_TRUE( racer( 0 )._bFinished == SW_TRUE );
    SW_EXPECT_EQUAL( 1, racer( 0 )._finishPlace );
    SW_EXPECT_TRUE( racer( 0 )._finishTime.has_value() );
    SW_EXPECT_EQUAL( size_t( 2 ), racer( 0 )._listLapStepCount.size() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::Finished ) );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::RaceEnded ) );
}

/**
 * @brief [KartRaceTest] 결함: 결승선을 뒤로 넘어 바퀴를 지워도 경기 최고 기록은 지운 바퀴로 남았다. 차 기록과 함께 되돌린다
 */
SW_TEST_CASE_F( KartRaceTest, RevokedLapLeavesNoBestTime )
{
    open( KartTestUtil::makeRingDef( 3, {} ), 1 );
    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) );
    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) );
    SW_REQUIRE_EQUAL( 2, racer( 0 )._lap );
    SW_EXPECT_TRUE( raceBestLapTime().has_value() );

    SW_REQUIRE_TRUE( drive( 0, 0.0f, false ) );
    SW_EXPECT_EQUAL( 1, racer( 0 )._lap );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::LapRevoked ) );
    SW_EXPECT_TRUE( racer( 0 )._listLapStepCount.empty() );
    SW_EXPECT_FALSE( racer( 0 )._bestLapTime.has_value() );
    SW_EXPECT_FALSE( raceBestLapTime().has_value() );

    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) ); // 다시 넘으면 그 바퀴의 시작부터 잰다
    SW_EXPECT_EQUAL( 2, racer( 0 )._lap );
    SW_REQUIRE_EQUAL( size_t( 1 ), racer( 0 )._listLapStepCount.size() );
    SW_REQUIRE_TRUE( raceBestLapTime().has_value() );
    SW_EXPECT_NEAR( KartRaceTestAccess::toSeconds( _race, racer( 0 )._listLapStepCount[0] ), *raceBestLapTime(), kKartTolerance );

    SW_REQUIRE_TRUE( drive( 0, 0.0f, false ) );
    SW_REQUIRE_TRUE( drive( 0, 0.0f, false ) ); // 1 바퀴를 지우고 출발선 전으로
    SW_EXPECT_EQUAL( 0, racer( 0 )._lap );
    SW_REQUIRE_TRUE( drive( 0, 0.0f, false ) ); // 출발선 전에서는 더 내려가지 않는다
    SW_EXPECT_EQUAL( 0, racer( 0 )._lap );
}

/**
 * @brief [KartRaceTest] 결함: 경기가 차의 알림을 버려 드리프트 단계 · 미니터보가 게임에 닿지 않았다 — 드리프트를 모았다 풀면 단계 알림과 미니터보 알림이 온다
 */
SW_TEST_CASE_F( KartRaceTest, DriftChargeAndMiniTurboReachTheRaceEvents )
{
    open( KartTestUtil::makeRingDef( 3, {} ), 1 );
    sw::KartRacerInput input;
    input._vehicle._throttle = 1.0f;
    for ( int32 stepIndex = 0; stepIndex < 90; ++stepIndex )
    {
        _race.setInput( 0, input );
        KartRaceTestAccess::step( _race );
    }
    input._vehicle._steer      = -1.0f; // 트랙이 왼쪽으로 돈다
    input._vehicle._bDriftHeld = SW_TRUE;
    for ( int32 stepIndex = 0; stepIndex < 48; ++stepIndex ) // 첫 단계(0.6 초)를 넘긴다
    {
        _race.setInput( 0, input );
        KartRaceTestAccess::step( _race );
    }
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::DriftCharged ) );
    SW_EXPECT_EQUAL( 0, countEvents( sw::KartRaceEvent::Type::MiniTurbo ) );
    input._vehicle._bDriftHeld = SW_FALSE;
    _race.setInput( 0, input );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::MiniTurbo ) );
}

/**
 * @brief [KartRaceTest] 결함: 한 걸음에 문 하나만 세어, 같은 자리의 두 문(또는 한 걸음 안의 가까운 문)은 뒤의 문을 영영 지나지 못해 바퀴를 끝낼 수 없었다
 */
SW_TEST_CASE_F( KartRaceTest, TwoGatesInOneStepBothCount )
{
    open( KartTestUtil::makeRingDef( 3, { 0.5f, 0.5f } ), 1 );
    SW_REQUIRE_EQUAL( 2, _track.getCheckpointCount() );
    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) );
    SW_REQUIRE_TRUE( driveGate( 0, 1, true ) );
    SW_EXPECT_EQUAL( 2, racer( 0 )._nextCheckpoint );
    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) );
    SW_EXPECT_EQUAL( 2, racer( 0 )._lap );

    SW_REQUIRE_TRUE( driveGate( 0, 1, true ) );
    SW_EXPECT_EQUAL( 2, racer( 0 )._nextCheckpoint );
    SW_REQUIRE_TRUE( driveGate( 0, 1, false ) ); // 함께 취소된다
    SW_EXPECT_EQUAL( 0, racer( 0 )._nextCheckpoint );
}

/**
 * @brief [KartRaceTest] 결승선을 지난 걸음에 바로 뒤의 체크포인트까지 넘으면 새 바퀴의 문으로 센다 — 세지 않으면 되돌아가 다시 넘어야 바퀴를 끝낸다
 */
SW_TEST_CASE_F( KartRaceTest, CheckpointRightAfterTheFinishLineCountsInTheSameStep )
{
    // 문은 결승선 바로 뒤(약 0.0006 m) — 페달을 밟은 어느 걸음이든 결승선과 함께 넘는다.
    open( KartTestUtil::makeRingDef( 3, { 1.0e-6f } ), 1 );
    SW_REQUIRE_EQUAL( 1, _track.getCheckpointCount() );
    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) );
    SW_EXPECT_EQUAL( 1, racer( 0 )._lap );
    SW_EXPECT_EQUAL( 1, racer( 0 )._nextCheckpoint );
    SW_REQUIRE_TRUE( drive( 0, 0.0f, true ) );
    SW_EXPECT_EQUAL( 2, racer( 0 )._lap );
}

/**
 * @brief [KartRaceTest] 순위는 진행값 순이고, 진행값은 다음 문을 넘지 못한다(문을 건너뛴 차가 앞선 것처럼 보이지 않는다). 첫 결승 뒤 시한이 지나면 남은 차를 지금 순위로 끝낸다
 */
SW_TEST_CASE_F( KartRaceTest, PlacesAndFinishTimeout )
{
    _settings._finishTimeout = sw::Duration::fromSeconds( 0.05 );
    open( KartTestUtil::makeRingDef( 1, {} ), 3 );
    _race.placeRacer( 2, _track.sample( -2.0f )._position, KartTestUtil::computeTrackYaw( _track, -2.0f ) ); // 격자 앞으로
    KartRaceTestAccess::step( _race );
    SW_EXPECT_TRUE( KartRaceTestAccess::findRacerAtPlace( _race, 1 ) == 2 );
    SW_EXPECT_EQUAL( 1, racer( 2 )._place );
    SW_EXPECT_FALSE( KartRaceTestAccess::findRacerAtPlace( _race, 0 ).has_value() );
    SW_EXPECT_FALSE( KartRaceTestAccess::findRacerAtPlace( _race, 4 ).has_value() );
    SW_EXPECT_TRUE( countEvents( sw::KartRaceEvent::Type::PlaceChanged ) >= 1 );

    _race.placeRacer( 1, _track.sample( -3.0f )._position, KartTestUtil::computeTrackYaw( _track, -3.0f ) );
    SW_REQUIRE_TRUE( drive( 2, 0.0f, true ) ); // 1 바퀴째
    SW_REQUIRE_TRUE( drive( 2, 0.0f, true ) ); // 결승
    SW_EXPECT_EQUAL( 1, racer( 2 )._finishPlace );
    SW_REQUIRE_TRUE( racer( 2 )._finishTime.has_value() );
    SW_EXPECT_NEAR( KartRaceTestAccess::getRaceTime( _race ), *racer( 2 )._finishTime, 0.5f );

    stepTimes( 10 );
    SW_REQUIRE_EQUAL( sw::MatchPhase::Ended, _race.getPhase() );
    SW_EXPECT_EQUAL( 2, racer( 1 )._finishPlace ); // 더 앞에 있었다
    SW_EXPECT_EQUAL( 3, racer( 0 )._finishPlace );
    SW_EXPECT_FALSE( racer( 1 )._finishTime.has_value() ); // 기록 없음
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::RaceEnded ) );
    const float32 endedAt = KartRaceTestAccess::getRaceTime( _race );
    stepTimes( 5 );
    SW_EXPECT_NEAR( endedAt, KartRaceTestAccess::getRaceTime( _race ), kKartTolerance );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::RaceEnded ) );
}

/**
 * @brief [KartRaceTest] 탈락 경주는 남을 차만큼 바퀴를 마치면 뒤 차를 꼴찌 순위로 떨어뜨리고, 출발 뒤에는 켤 수 없다
 */
SW_TEST_CASE_F( KartRaceTest, KnockoutDropsTheLastCarEachLap )
{
    _settings._countdown = sw::Duration::fromSeconds( 0.01 ); // 카운트다운이 없으면 `start` 가 바로 출발해 켤 수 없다
    open( KartTestUtil::makeRingDef( 2, {} ), 3 );
    SW_EXPECT_TRUE( _race.setKnockoutPerCut( 1 ) );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_FALSE( _race.setKnockoutPerCut( 2 ) );

    SW_REQUIRE_TRUE( drive( 2, 0.0f, true ) );
    SW_REQUIRE_TRUE( drive( 2, 0.0f, true ) ); // 첫 바퀴 — 아직 둘이 남을 만큼 지나지 않았다
    SW_EXPECT_EQUAL( 0, _race.getEliminatedCount() );
    SW_REQUIRE_TRUE( drive( 1, 0.0f, true ) );
    SW_REQUIRE_TRUE( drive( 1, 0.0f, true ) );
    SW_EXPECT_EQUAL( 1, _race.getEliminatedCount() );
    SW_EXPECT_TRUE( racer( 0 )._bEliminated == SW_TRUE );
    SW_EXPECT_EQUAL( 3, racer( 0 )._finishPlace );
    SW_EXPECT_FALSE( racer( 0 )._finishTime.has_value() );
    SW_EXPECT_TRUE( KartRaceTestAccess::findRacerAtPlace( _race, 3 ) == 0 );
}

/**
 * @brief [KartRaceTest] 녹아웃 투어 코스는 한 바퀴 안의 체크포인트마다 뒤 차를 떨어뜨린다
 */
SW_TEST_CASE_F( KartRaceTest, CheckpointKnockoutCutsAtEveryGate )
{
    sw::KartTrackDef def     = KartTestUtil::makeRingDef( 1, { 0.25f, 0.5f, 0.75f } );
    def._bCheckpointKnockout = true;
    _settings._countdown     = sw::Duration::fromSeconds( 0.01 );
    open( def, 4 );
    SW_EXPECT_TRUE( _race.setKnockoutPerCut( 1 ) );
    for ( int32 index = 3; index >= 1; --index )
    {
        SW_REQUIRE_TRUE( drive( index, 0.0f, true ) );
    }
    SW_EXPECT_EQUAL( 0, _race.getEliminatedCount() );
    for ( int32 index = 3; index >= 1; --index )
    {
        SW_REQUIRE_TRUE( driveGate( index, 1, true ) );
    }
    SW_EXPECT_EQUAL( 1, _race.getEliminatedCount() );
    SW_EXPECT_EQUAL( 4, racer( 0 )._finishPlace );
    SW_REQUIRE_TRUE( driveGate( 3, 2, true ) );
    SW_REQUIRE_TRUE( driveGate( 2, 2, true ) );
    SW_EXPECT_EQUAL( 2, _race.getEliminatedCount() );
    SW_EXPECT_EQUAL( 3, racer( 1 )._finishPlace );
}

/**
 * @brief [KartRaceTest] 역주행 시간은 이어서 거꾸로 달린 시간이다 - 끊기면 처음부터 센다
 */
SW_TEST_CASE_F( KartRaceTest, WrongWayTimerCountsOnlyUnbrokenReversing )
{
    _settings._wrongWayDelay = sw::Duration::fromSeconds( 10 );
    open( KartTestUtil::makeRingDef( 3, {} ), 1 );
    sw::KartRacerInput input;
    input._vehicle._throttle = 1.0f;
    const float32 yaw        = KartTestUtil::computeTrackYaw( _track, 200.0f ) + sw::MathUtil::kPi;
    _race.placeRacer( 0, _track.sample( 200.0f )._position, yaw );
    for ( int32 stepIndex = 0; stepIndex < 120 && racer( 0 )._wrongWaySince.has_value() == false; ++stepIndex )
    {
        _race.setInput( 0, input );
        KartRaceTestAccess::step( _race );
    }
    SW_REQUIRE_TRUE( racer( 0 )._wrongWaySince.has_value() );

    // 멈추면(앞으로 달리지 않아도) 처음부터 다시 센다
    _race.placeRacer( 0, _track.sample( 200.0f )._position, yaw );
    _race.setInput( 0, sw::KartRacerInput{} );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_FALSE( racer( 0 )._wrongWaySince.has_value() );
}

/**
 * @brief [KartRaceTest] 역주행: 정한 시간 동안 거꾸로 달리면 알리고, 앞으로 달리면 풀린다
 */
SW_TEST_CASE_F( KartRaceTest, WrongWayDetection )
{
    _settings._wrongWayDelay = sw::Duration::fromSeconds( 0.5 );
    open( KartTestUtil::makeRingDef( 3, {} ), 1 );
    sw::KartRacerInput input;
    input._vehicle._throttle = 1.0f;

    _race.placeRacer( 0, _track.sample( 200.0f )._position, KartTestUtil::computeTrackYaw( _track, 200.0f ) + sw::MathUtil::kPi );
    for ( int32 stepIndex = 0; stepIndex < 120 && racer( 0 )._bWrongWay == SW_FALSE; ++stepIndex )
    {
        _race.setInput( 0, input );
        KartRaceTestAccess::step( _race );
    }
    SW_EXPECT_TRUE( racer( 0 )._bWrongWay == SW_TRUE );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::WrongWay ) );
    SW_EXPECT_TRUE( KartRaceTestAccess::getRaceTime( _race ) >= 0.5f );

    _race.placeRacer( 0, _track.sample( 200.0f )._position, KartTestUtil::computeTrackYaw( _track, 200.0f ) );
    for ( int32 stepIndex = 0; stepIndex < 120 && racer( 0 )._bWrongWay == SW_TRUE; ++stepIndex )
    {
        _race.setInput( 0, input );
        KartRaceTestAccess::step( _race );
    }
    SW_EXPECT_TRUE( racer( 0 )._bWrongWay == SW_FALSE );
    SW_EXPECT_EQUAL( 2, countEvents( sw::KartRaceEvent::Type::WrongWay ) );
    SW_EXPECT_FALSE( racer( 0 )._wrongWaySince.has_value() );
}

/**
 * @brief [KartRaceTest] 눌림은 다음 걸음까지 남고 그 걸음에 쓰인다. 맞아서 도는 동안의 입력은 버린다
 */
SW_TEST_CASE_F( KartRaceTest, PressesLatchUntilNextStep )
{
    open( KartTestUtil::makeRingDef( 3, {} ), 1 );
    sw::KartRacerInput pressed;
    pressed._bUseItem               = SW_TRUE;
    pressed._vehicle._bBoostPressed = SW_TRUE;
    _race.setInput( 0, pressed );
    _race.setInput( 0, sw::KartRacerInput{} ); // 같은 걸음 안에 뗐다
    SW_EXPECT_TRUE( racer( 0 )._input._bUseItem == SW_TRUE );
    SW_EXPECT_TRUE( racer( 0 )._input._vehicle._bBoostPressed == SW_TRUE );

    _race.giveItem( 0, "boost" );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_TRUE( racer( 0 )._input._bUseItem == SW_FALSE );
    SW_EXPECT_TRUE( racer( 0 )._itemID.empty() ); // 그 걸음에 썼다
    SW_EXPECT_TRUE( racer( 0 )._motor.isBoosting() );

    sw::KartItemFragment hit;
    hit._spinTime = sw::Duration::fromSeconds( 1 );
    SW_REQUIRE_TRUE( KartRaceTestAccess::applyHit( _race, 0, -1, {}, hit ) );
    _race.giveItem( 0, "boost" );
    _race.setInput( 0, pressed );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_TRUE( racer( 0 )._input._bUseItem == SW_FALSE );
    SW_EXPECT_EQUAL( sw::hashed_string( "boost" ), racer( 0 )._itemID ); // 도는 동안은 쓰지 못한다

    _race.setInput( 7, pressed ); // 없는 차는 아무 일도 없다
    _race.setInput( -1, pressed );
}

/**
 * @brief [KartRaceTest] 아이템 쓰기: 부스터 · 방어막, 빈손 · 없는 차 · 모르는 아이템. 방어막은 한 번 막고 사라지며 뚫는 아이템은 막지 못한다. 결함: 시작 전에도 쓸 수 있었다
 */
SW_TEST_CASE_F( KartRaceTest, ItemUseAndShield )
{
    SW_REQUIRE_TRUE( _track.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );
    initializeRace( _race, _settings );
    SW_REQUIRE_TRUE( _race.addRacer( sw::KinematicVehicleSettings{}, false ) == 0 );
    _race.giveItem( 0, "boost" );
    SW_EXPECT_FALSE( KartRaceTestAccess::useItem( _race, 0 ) ); // 아직 시작 전
    SW_EXPECT_EQUAL( sw::hashed_string( "boost" ), racer( 0 )._itemID );
    _race.start();

    SW_EXPECT_FALSE( KartRaceTestAccess::useItem( _race, -1 ) );
    SW_EXPECT_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );
    SW_EXPECT_TRUE( racer( 0 )._motor.isBoosting() );
    SW_EXPECT_FALSE( KartRaceTestAccess::useItem( _race, 0 ) ); // 빈손
    _race.giveItem( 0, "nothing" );
    SW_EXPECT_FALSE( KartRaceTestAccess::useItem( _race, 0 ) );

    _race.giveItem( 0, "shield" );
    SW_EXPECT_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );
    SW_EXPECT_TRUE( racer( 0 )._shieldTime.isActive() );

    sw::KartItemFragment hit;
    hit._spinTime = sw::Duration::fromSeconds( 1 );
    SW_EXPECT_FALSE( KartRaceTestAccess::applyHit( _race, 0, -1, {}, hit ) );
    SW_EXPECT_FALSE( racer( 0 )._spinTime.isActive() );
    SW_EXPECT_FALSE( racer( 0 )._shieldTime.isActive() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::ShieldBlocked ) );

    SW_EXPECT_TRUE( KartRaceTestAccess::applyHit( _race, 0, -1, {}, hit ) );
    SW_EXPECT_TRUE( racer( 0 )._spinTime.isActive() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::Hit ) );

    _race.giveItem( 0, "shield" );
    SW_EXPECT_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );
    hit._bIgnoresShield = true;
    SW_EXPECT_TRUE( KartRaceTestAccess::applyHit( _race, 0, -1, {}, hit ) );
    SW_EXPECT_TRUE( racer( 0 )._shieldTime.isActive() ); // 뚫었으니 방어막은 그대로다

    SW_EXPECT_FALSE( KartRaceTestAccess::applyHit( _race, 9, -1, {}, hit ) );
}

/**
 * @brief [KartRaceTest] 날거나 놓이는 아이템의 운동은 탄 카탈로그의 탄이다. 탄을 적지 않은 조각은 아이템 카탈로그가 받지 않는다.
 *        뽑기 표의 아이템에 `KartItem` 조각이 없거나 탄 카탈로그에 없는 탄은 경기를 열 때 알리며, 그 아이템은 써도 나가지 않고 남는다
 */
SW_TEST_CASE_F( KartRaceTest, ItemsFlyByTheirProjectile )
{
    SW_EXPECT_LOG( "KartItems.ItemNeedsProjectile" );
    SW_EXPECT_LOG( "ItemCatalog.ItemInvalidFieldsSkipped" );
    SW_EXPECT_LOG( "KartRace.ItemProjectileMissing" );
    SW_EXPECT_LOG( "KartRace.RankTableItemMissing" );
    // 탄을 적지 않은 조각이 하나라도 있으면 아이템 카탈로그가 파일째 거절한다
    sw::ItemCatalog bareItems;
    SW_EXPECT_FALSE( bareItems.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="bare"><KartItem type="GreenShell"/></Item>
  <Item id="boost"><KartItem type="Booster" boost="2"/></Item>
</ItemCatalog>)",
                                                     "KartTest" ) );
    SW_EXPECT_TRUE( bareItems.find( "boost" ) == nullptr );
    // 아이템 카탈로그만 보면 맞는 표다. 없는 탄 · 조각 없는 아이템은 경기를 열 때 걸린다
    sw::ItemCatalog brokenItems;
    SW_REQUIRE_TRUE( brokenItems.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="lost"><KartItem type="GreenShell" projectile="ghost_shell"/></Item>
  <Item id="boost"><KartItem type="Booster" boost="2"/></Item>
  <Item id="potion"/>
</ItemCatalog>)",
                                                       "KartTest" ) );
    sw::KartItemCatalog brokenTables;
    SW_REQUIRE_TRUE( brokenTables.loadFromDetachedText( R"(<KartItemCatalog>
  <RankTable from="1" to="4"><Entry item="lost"/><Entry item="boost"/><Entry item="potion"/></RankTable>
</KartItemCatalog>)",
                                                        "KartTest" ) );
    SW_REQUIRE_TRUE( _track.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );
    SW_EXPECT_FALSE( _race.initialize( _settings, _track, &brokenItems, &brokenTables, &_projectiles ) );
    SW_REQUIRE_TRUE( _race.addRacer( sw::KinematicVehicleSettings{}, false ) == 0 );
    _race.start();
    _race.giveItem( 0, "lost" );
    SW_EXPECT_FALSE( KartRaceTestAccess::useItem( _race, 0 ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "lost" ), racer( 0 )._itemID );
    SW_EXPECT_TRUE( _race.getProjectiles().empty() );
    _race.giveItem( 0, "boost" ); // 탄을 쓰지 않는 아이템은 그대로 된다
    SW_EXPECT_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );
    _race.giveItem( 0, "potion" ); // 조각이 없는 아이템은 카트 아이템이 아니다
    SW_EXPECT_FALSE( KartRaceTestAccess::useItem( _race, 0 ) );

    // 탄의 값이 운동을 정한다: 녹색 껍질은 탄의 속력 45 로 날고 탄의 반지름만큼 앞에서 나간다.
    SW_REQUIRE_TRUE( _race.initialize( _settings, _track, &_items, &_rankTables, &_projectiles ) );
    SW_REQUIRE_TRUE( _race.addRacer( sw::KinematicVehicleSettings{}, false ) == 0 );
    _race.start();
    _race.giveItem( 0, "green" );
    SW_REQUIRE_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), _race.getProjectiles().size() );
    SW_EXPECT_NEAR( 45.0f, _race.getProjectiles()[0].getSpeed(), kKartTolerance );
    SW_EXPECT_NEAR( 1.2f, _race.getProjectiles()[0]._radius, kKartTolerance );
    SW_EXPECT_TRUE( _race.getProjectiles()[0]._lifetime == sw::Duration::fromSeconds( 1 ) );
    SW_EXPECT_TRUE( _race.getProjectiles()[0]._defID == sw::hashed_string( "green" ) ); // 반응은 아이템이 정한다
}

/**
 * @brief [KartRaceTest] 바나나: 차 뒤에 멈춰 남고(수명 0) 밟은 차가 돈다. 쏜 차도 유예가 지나면 맞는다
 */
SW_TEST_CASE_F( KartRaceTest, BananaStaysAndHits )
{
    open( KartTestUtil::makeRingDef( 3, {} ), 2 );
    _race.giveItem( 0, "banana" );
    SW_REQUIRE_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), _race.getProjectiles().size() );
    const sw::float3 dropped = _race.getProjectiles()[0]._position;
    const sw::float3 behind  = pointAhead( 0, -2.5f );
    SW_EXPECT_NEAR( behind._x, dropped._x, kKartTolerance );
    SW_EXPECT_NEAR( behind._z, dropped._z, kKartTolerance );

    stepTimes( 120 );
    SW_REQUIRE_EQUAL( size_t( 1 ), _race.getProjectiles().size() );
    SW_EXPECT_NEAR( dropped._x, _race.getProjectiles()[0]._position._x, kKartTolerance );
    SW_EXPECT_EQUAL( 0, countEvents( sw::KartRaceEvent::Type::Hit ) );

    _race.placeRacer( 1, dropped, 0.0f );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_TRUE( _race.getProjectiles().empty() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::Hit ) );
    SW_EXPECT_TRUE( racer( 1 )._spinTime.isActive() );

    _race.giveItem( 1, "banana" );
    SW_REQUIRE_TRUE( KartRaceTestAccess::useItem( _race, 1 ) );
    const sw::float3 ownBanana = _race.getProjectiles()[0]._position;
    _race.placeRacer( 1, ownBanana, 0.0f );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_EQUAL( size_t( 1 ), _race.getProjectiles().size() ); // 유예 중이다
    stepTimes( 40 );
    SW_EXPECT_TRUE( _race.getProjectiles().empty() );
}

/**
 * @brief [KartRaceTest] 껍질: 녹색은 곧게 날아 앞 차를 맞히고, 맞히지 못하면 수명이 다해 사라진다
 */
SW_TEST_CASE_F( KartRaceTest, GreenShellFliesAndExpires )
{
    open( KartTestUtil::makeRingDef( 3, {} ), 2 );
    _race.placeRacer( 1, pointAhead( 0, 15.0f ), 0.0f );
    _race.giveItem( 0, "green" );
    SW_REQUIRE_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::ItemUsed ) );
    stepTimes( 40 );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::Hit ) );
    SW_EXPECT_TRUE( _race.getProjectiles().empty() );
    SW_EXPECT_TRUE( racer( 1 )._spinTime.isActive() );
    SW_EXPECT_FALSE( racer( 0 )._spinTime.isActive() );

    _race.placeRacer( 1, pointAhead( 0, -50.0f ), 0.0f ); // 비켰다
    _race.giveItem( 0, "green" );
    SW_REQUIRE_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), _race.getProjectiles().size() );
    stepTimes( 80 ); // 수명 1 초
    SW_EXPECT_TRUE( _race.getProjectiles().empty() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::Hit ) );
}

/**
 * @brief [KartRaceTest] 빨간 껍질은 바로 앞 순위의 차를 잡는다
 */
SW_TEST_CASE_F( KartRaceTest, RedShellTargetsCarAhead )
{
    open( KartTestUtil::makeRingDef( 3, {} ), 3 );
    _race.placeRacer( 1, pointAhead( 0, 5.0f ), 0.0f );
    _race.placeRacer( 2, pointAhead( 0, 2.0f ), 0.0f );
    KartRaceTestAccess::step( _race );
    const int32 ahead = KartRaceTestAccess::findRacerAtPlace( _race, racer( 0 )._place - 1 ).value();
    SW_REQUIRE_EQUAL( 2, ahead ); // 차 2 가 차 0 바로 앞이다
    _race.giveItem( 0, "red" );
    SW_REQUIRE_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), _race.getProjectiles().size() );
    SW_EXPECT_EQUAL( ahead, _race.getProjectiles()[0]._target.toIndex() );
}

/**
 * @brief [KartRaceTest] 결함: 1 등 공격은 이미 들어온 1 등을 쫓아 아무도 맞히지 못하고 떠돌았다. 경기 중인 맨 앞 차를 쫓는다. 들어온 차는 아이템을 쓰지 못하고 맞지도 않는다
 */
SW_TEST_CASE_F( KartRaceTest, LeaderShellChasesLeaderStillRacing )
{
    open( KartTestUtil::makeRingDef( 1, {} ), 3 );
    SW_REQUIRE_TRUE( drive( 2, 0.0f, true ) );
    SW_REQUIRE_TRUE( drive( 2, 0.0f, true ) );
    SW_REQUIRE_TRUE( racer( 2 )._bFinished == SW_TRUE );

    _race.giveItem( 2, "boost" );
    SW_EXPECT_FALSE( KartRaceTestAccess::useItem( _race, 2 ) ); // 들어온 차는 경기 밖이다
    sw::KartItemFragment hit;
    hit._spinTime = sw::Duration::fromSeconds( 1 );
    SW_EXPECT_FALSE( KartRaceTestAccess::applyHit( _race, 2, -1, {}, hit ) );

    _race.placeRacer( 1, pointAhead( 0, 4.0f ), 0.0f ); // 경기 중인 차의 맨 앞으로 세운다
    KartRaceTestAccess::step( _race );
    SW_REQUIRE_TRUE( KartRaceTestAccess::findRacerAtPlace( _race, 2 ) == 1 );

    _race.giveItem( 0, "blue" );
    SW_REQUIRE_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), _race.getProjectiles().size() );
    SW_EXPECT_EQUAL( 1, _race.getProjectiles()[0]._target.toIndex() );
    stepTimes( 2 );
    SW_EXPECT_TRUE( _race.getProjectiles().empty() );
    SW_EXPECT_TRUE( racer( 1 )._spinTime.isActive() );
}

/**
 * @brief [KartRaceTest] 상자: 빈손이면 순위 표로 뽑고, 들고 있어도 깨지며 아이템은 그대로다. 다시 놓일 때까지 먹지 못한다. 아이템을 끈 경기에는 상자가 깨지지 않는다
 */
SW_TEST_CASE_F( KartRaceTest, ItemBoxesRespawn )
{
    sw::KartTrackSpotDef box;
    box._at              = 0.25f;
    sw::KartTrackDef def = KartTestUtil::makeRingDef( 3, {} );
    def._listItemBox.push_back( box );
    _settings._itemBoxRespawn = sw::Duration::fromSeconds( 0.1 );
    open( def, 1 );
    const sw::float3 boxPosition = _track.getItemBoxPositions()[0];
    const sw::float3 away        = _track.sample( _track.getLength() * 0.75f )._position;
    SW_EXPECT_TRUE( _race.isItemBoxActive( 0 ) );
    SW_EXPECT_FALSE( _race.isItemBoxActive( -1 ) );
    SW_EXPECT_FALSE( _race.isItemBoxActive( 1 ) );

    _race.placeRacer( 0, boxPosition, 0.0f );
    KartRaceTestAccess::step( _race );
    SW_EXPECT_FALSE( _race.isItemBoxActive( 0 ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "banana" ), racer( 0 )._itemID ); // 1 등 표
    SW_EXPECT_EQUAL( 1, countEvents( sw::KartRaceEvent::Type::ItemBoxTaken ) );

    _race.placeRacer( 0, away, 0.0f );
    stepTimes( 12 );
    SW_EXPECT_TRUE( _race.isItemBoxActive( 0 ) );

    _race.giveItem( 0, "green" );
    _race.placeRacer( 0, boxPosition, 0.0f );
    KartRaceTestAccess::step( _race );
    sw::hashed_string lastTaken( "stale" );
    SW_EXPECT_FALSE( _race.isItemBoxActive( 0 ) ); // 들고 있어도 깨진다
    SW_EXPECT_EQUAL( sw::hashed_string( "green" ), racer( 0 )._itemID );
    SW_EXPECT_EQUAL( 2, countEvents( sw::KartRaceEvent::Type::ItemBoxTaken ) );
    for ( const sw::KartRaceEvent& event : _listEvent )
    {
        if ( event._type == sw::KartRaceEvent::Type::ItemBoxTaken && event._time > 0.0f )
            lastTaken = event._itemID;
    }
    SW_EXPECT_TRUE( lastTaken.empty() ); // 받은 것이 없다

    sw::KartRaceRules noItems = _settings;
    noItems._bItems           = false;
    sw::KartRace plain;
    initializeRace( plain, noItems );
    SW_REQUIRE_TRUE( plain.addRacer( sw::KinematicVehicleSettings{}, false ) == 0 );
    plain.start();
    plain.placeRacer( 0, boxPosition, 0.0f );
    KartRaceTestAccess::step( plain );
    SW_EXPECT_TRUE( plain.isItemBoxActive( 0 ) );
    SW_EXPECT_TRUE( plain.findRacer( 0 )->_itemID.empty() );
}

/**
 * @brief [KartRaceTest] 결함: 아이템을 켠 채 카탈로그를 주지 않으면 조용히 아이템 없는 경기가 되었다. 오류로 거절하고 경기를 둔다 — 끈 경기만 카탈로그 없이 열린다
 */
SW_TEST_CASE_F( KartRaceTest, ItemsOnNeedTheirCatalogs )
{
    SW_EXPECT_LOG( "KartRace.ItemCatalogMissing" );
    SW_REQUIRE_TRUE( _track.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );
    sw::KartRace race;
    SW_EXPECT_FALSE( race.initialize( _settings, _track, nullptr, &_rankTables, &_projectiles ) );
    SW_EXPECT_FALSE( race.initialize( _settings, _track, &_items, nullptr, &_projectiles ) );
    SW_EXPECT_FALSE( race.initialize( _settings, _track, &_items, &_rankTables, nullptr ) );
    SW_EXPECT_TRUE( getTrack( race ) == nullptr );
    _settings._bItems = false;
    SW_EXPECT_TRUE( race.initialize( _settings, _track, nullptr, nullptr, nullptr ) );
}

/**
 * @brief [KartRaceTest] 러버밴딩: 사람과 들어온 차는 1 이다. 뒤처진 AI 는 간격에 비례해 상한까지 빨라지고, 사람보다 앞선 AI 1 등은 느려진다. 끄면 1 이다
 */
SW_TEST_CASE_F( KartRaceTest, RubberBandScale )
{
    _settings._bRubberBand = true;
    open( KartTestUtil::makeRingDef( 3, {} ), 2, true ); // 0 은 사람, 1 은 AI
    const float32 length = _track.getLength();

    _race.placeRacer( 0, _track.sample( length - 10.0f )._position, 0.0f );
    _race.placeRacer( 1, _track.sample( length - 70.0f )._position, 0.0f );
    SW_EXPECT_NEAR( 1.0f, KartRaceTestAccess::computeRubberBandScale( _race, 0 ), kKartTolerance );
    const float32 gap = racer( 0 )._progress - racer( 1 )._progress;
    SW_EXPECT_NEAR( 60.0f, gap, 1.0f );
    SW_EXPECT_NEAR( 1.0f + 0.15f * gap / 120.0f, KartRaceTestAccess::computeRubberBandScale( _race, 1 ), kKartTolerance );

    _race.placeRacer( 1, _track.sample( length - 300.0f )._position, 0.0f );
    SW_EXPECT_NEAR( 1.15f, KartRaceTestAccess::computeRubberBandScale( _race, 1 ), kKartTolerance );

    _race.placeRacer( 1, _track.sample( length - 5.0f )._position, 0.0f );
    _race.placeRacer( 0, _track.sample( length - 65.0f )._position, 0.0f );
    const float32 lead = racer( 1 )._progress - racer( 0 )._progress;
    SW_EXPECT_NEAR( 1.0f - 0.05f * lead / 120.0f, KartRaceTestAccess::computeRubberBandScale( _race, 1 ), kKartTolerance );

    SW_EXPECT_NEAR( 1.0f, KartRaceTestAccess::computeRubberBandScale( _race, -1 ), kKartTolerance );

    sw::KartRaceRules off = _settings;
    off._bRubberBand      = false;
    sw::KartRace plain;
    initializeRace( plain, off );
    (void)plain.addRacer( sw::KinematicVehicleSettings{}, false );
    (void)plain.addRacer( sw::KinematicVehicleSettings{}, true );
    plain.start();
    SW_EXPECT_NEAR( 1.0f, KartRaceTestAccess::computeRubberBandScale( plain, 1 ), kKartTolerance );
}

/**
 * @brief [KartRaceTest] AI 차는 스스로 달려 앞으로 나아간다
 */
SW_TEST_CASE_F( KartRaceTest, AIDriverMakesProgress )
{
    open( KartTestUtil::makeRingDef( 3, {} ), 2, true );
    const float32 before = racer( 1 )._progress;
    stepTimes( 180 );
    SW_EXPECT_TRUE( racer( 1 )._progress > before + 10.0f );
    SW_EXPECT_TRUE( _track.isOnRoad( racer( 1 )._motor.getPosition() ) );
    SW_EXPECT_NEAR( before, racer( 0 )._progress, 1.0f ); // 사람은 입력이 없다
}

/**
 * @brief [KartRaceTest] 상태를 쓰고 읽은 경기는 같은 입력에 같은 경로를 낸다. 차 수가 다르면 거절한다
 */
SW_TEST_CASE_F( KartRaceTest, StateRoundTripContinuesSameRace )
{
    open( KartTestUtil::makeRingDef( 3, {} ), 2 );
    sw::KartRacerInput input;
    input._vehicle._throttle = 1.0f;
    input._vehicle._steer    = 0.1f;
    for ( int32 stepIndex = 0; stepIndex < 30; ++stepIndex )
    {
        _race.setInput( 0, input );
        KartRaceTestAccess::step( _race );
    }
    _race.giveItem( 0, "green" );
    SW_REQUIRE_TRUE( KartRaceTestAccess::useItem( _race, 0 ) );

    sw::Archive written;
    _race.writeState( written );

    sw::KartRace restored;
    initializeRace( restored, _settings );
    (void)restored.addRacer( sw::KinematicVehicleSettings{}, false );
    (void)restored.addRacer( sw::KinematicVehicleSettings{}, false );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( sw::MatchPhase::InProgress, restored.getPhase() );
    SW_REQUIRE_EQUAL( size_t( 1 ), restored.getProjectiles().size() );

    for ( int32 stepIndex = 0; stepIndex < 60; ++stepIndex )
    {
        _race.setInput( 0, input );
        restored.setInput( 0, input );
        KartRaceTestAccess::step( _race );
        KartRaceTestAccess::step( restored );
    }
    SW_EXPECT_NEAR( racer( 0 )._motor.getPosition()._x, restored.findRacer( 0 )->_motor.getPosition()._x, kKartTolerance );
    SW_EXPECT_NEAR( racer( 0 )._motor.getPosition()._z, restored.findRacer( 0 )->_motor.getPosition()._z, kKartTolerance );
    SW_EXPECT_NEAR( KartRaceTestAccess::getRaceTime( _race ), KartRaceTestAccess::getRaceTime( restored ), kKartTolerance );

    sw::KartRace solo;
    initializeRace( solo, _settings );
    (void)solo.addRacer( sw::KinematicVehicleSettings{}, false );
    sw::Archive readingAgain( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( solo.readState( readingAgain ) );
}

/**
 * @brief [KartRaceTest] 결함: 체크포인트 수를 트랙과 맞춰 보지 않아, 체크포인트가 줄어든 트랙에서 세이브를 읽으면 진행값 계산이 문 밖을 읽었다 — 거절하고 상태를 둔다
 */
SW_TEST_CASE_F( KartRaceTest, ReadStateRefusesCheckpointOutsideTrack )
{
    open( KartTestUtil::makeRingDef( 3, { 0.25f, 0.5f, 0.75f } ), 1 );
    SW_REQUIRE_EQUAL( 3, racer( 0 )._nextCheckpoint ); // 출발선 전에는 다 지난 것으로 본다
    sw::Archive written;
    _race.writeState( written );

    sw::KartTrack noGates;
    SW_REQUIRE_TRUE( noGates.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );
    sw::KartRace other;
    initializeRace( other, _settings, &noGates );
    SW_REQUIRE_TRUE( other.addRacer( sw::KinematicVehicleSettings{}, false ) == 0 );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( other.readState( reading ) );
    SW_EXPECT_EQUAL( sw::MatchPhase::Waiting, other.getPhase() );
    SW_EXPECT_EQUAL( 0, other.findRacer( 0 )->_nextCheckpoint );
}

/**
 * @brief [KartRaceTest] 결함: NaN · 음수 최고 기록, 경기 걸음보다 뒤의 첫 결승 걸음(시한 셈이 멈춘다)을 받았다 — 거절한다. 비어 있던 칸에 값을 끼운 바이트로 본다(맞는 값이면 읽힌다)
 */
SW_TEST_CASE_F( KartRaceTest, ReadStateRefusesBrokenTimes )
{
    open( KartTestUtil::makeRingDef( 3, {} ), 1 );
    stepTimes( 5 );
    sw::Archive written;
    _race.writeState( written );
    const sw::vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    // 리플렉션 머리 뒤: 경기 걸음(8) 들어온 수 · 탈락 수 · 탈락 인원 · 탈락 단계(4 씩), 이어서 최고 기록 · 첫 결승의 원소 수(uint32, 아직 둘 다 0)
    const size_t bestLapCountAt     = sw::StateIO::kReflectedHeaderBytes + sizeof( uint64 ) + 4 * sizeof( int32 );
    const size_t firstFinishCountAt = bestLapCountAt + sizeof( uint32 );
    const auto   readCount          = [&bytes]( size_t countAt )
    {
        uint32 count = 0;
        sw::Memory::copy( &count, bytes.data() + countAt, sizeof( count ) );
        return count;
    };
    SW_REQUIRE_EQUAL( uint32{ 0 }, readCount( bestLapCountAt ) );
    SW_REQUIRE_EQUAL( uint32{ 0 }, readCount( firstFinishCountAt ) );

    // 원소 수 0 을 원소 수 1 과 값으로 바꿔 끼운다.
    const auto readInserted = [this, &bytes]( size_t countAt, const void* pValue, size_t valueSize )
    {
        sw::vector<uint8>  patched( bytes.begin(), bytes.begin() + static_cast<ptrdiff_t>( countAt ) );
        const uint32       one         = 1;
        const uint8* const pCountBytes = reinterpret_cast<const uint8*>( &one );
        patched.insert( patched.end(), pCountBytes, pCountBytes + sizeof( one ) );
        const uint8* const pValueBytes = static_cast<const uint8*>( pValue );
        patched.insert( patched.end(), pValueBytes, pValueBytes + valueSize );
        patched.insert( patched.end(), bytes.begin() + static_cast<ptrdiff_t>( countAt + sizeof( uint32 ) ), bytes.end() );
        sw::Archive reading( patched.data(), patched.size() );
        return _race.readState( reading );
    };
    const float32 raceTime  = KartRaceTestAccess::getRaceTime( _race );
    const uint64  raceTicks = sw::test::ReflectedFieldRead::readReference<sw::KartStepCount>( _race, kFieldRaceStep ).getTicks();
    const float32 nan       = std::numeric_limits<float32>::quiet_NaN();
    const float32 goodLap   = 1.0f;
    const float32 negative  = -1.0f;
    SW_EXPECT_TRUE( readInserted( bestLapCountAt, &goodLap, sizeof( goodLap ) ) ); // 맞는 기록이면 읽힌다
    SW_EXPECT_FALSE( readInserted( bestLapCountAt, &nan, sizeof( nan ) ) );
    SW_EXPECT_FALSE( readInserted( bestLapCountAt, &negative, sizeof( negative ) ) );

    const uint64 sameStep  = raceTicks;
    const uint64 laterStep = raceTicks + 1;
    SW_EXPECT_TRUE( readInserted( firstFinishCountAt, &sameStep, sizeof( sameStep ) ) );
    SW_EXPECT_FALSE( readInserted( firstFinishCountAt, &laterStep, sizeof( laterStep ) ) );
    SW_EXPECT_NEAR( raceTime, KartRaceTestAccess::getRaceTime( _race ), kKartTolerance );
}

/**
 * @brief [KartRaceTest] 결정성: 사람과 AI 가 상자 · 아이템 · 러버밴딩을 지나는 같은 입력이면 상태 바이트가 같고, 중간 세이브를 읽어 이어 달려도 같다
 */
SW_TEST_CASE_F( KartRaceTest, RaceDeterminism )
{
    sw::KartTrackDef def = KartTestUtil::makeRingDef( 3, {} );
    for ( const float32 at : { 0.02f, 0.05f, 0.1f, 0.15f } )
    {
        sw::KartTrackSpotDef box;
        box._at = at;
        def._listItemBox.push_back( box );
    }
    SW_REQUIRE_TRUE( _track.initialize( def ) );
    _settings._bRubberBand    = true;
    _settings._itemBoxRespawn = sw::Duration::fromSeconds( 0.5 );

    const auto setup = [this]( sw::KartRace& race )
    {
        if ( race.initialize( _settings, _track, &_items, &_rankTables, &_projectiles ) == false )
            return false;
        if ( race.addRacer( sw::KinematicVehicleSettings{}, false ).has_value() == false || race.addRacer( sw::KinematicVehicleSettings{}, true ).has_value() == false )
            return false;
        race.start();
        return true;
    };
    const auto step = []( sw::KartRace& race, int32 stepIndex )
    {
        sw::KartRacerInput input;
        input._vehicle._throttle      = stepIndex % 17 == 0 ? 0.0f : 1.0f;
        input._vehicle._steer         = static_cast<float32>( stepIndex % 5 - 2 ) * 0.1f;
        input._vehicle._bDriftHeld    = static_cast<uint8>( stepIndex % 40 < 10 ? SW_TRUE : SW_FALSE );
        input._vehicle._bBoostPressed = static_cast<uint8>( stepIndex % 50 == 0 ? SW_TRUE : SW_FALSE );
        input._bUseItem               = static_cast<uint8>( stepIndex % 23 == 0 ? SW_TRUE : SW_FALSE );
        race.setInput( 0, input );
        (void)race.update( sw::GameSeconds{ 1.0f / 30.0f } );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<sw::KartRace>( setup, step, 240 ) );
}

/** @brief [KartRaceTest] AI 운전 수치는 데이터다 — 빠진 칸이 있으면 경기를 열지 않고, 적은 값이 AI 차에 그대로 간다 */
SW_TEST_CASE_F( KartRaceTest, AIDrivingValuesAreRequired )
{
    SW_EXPECT_LOG( "KartRace.AISettingsMissing" );
    SW_REQUIRE_TRUE( _track.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );
    sw::KartRaceRules missing = _settings;
    missing._ai._steerGain    = 0.0f;
    SW_EXPECT_FALSE( _race.initialize( missing, _track, &_items, &_rankTables, &_projectiles ) );
    sw::KartRaceRules written = _settings;
    written._ai._shellRange   = 12.0f;
    initializeRace( _race, written );
    SW_REQUIRE_TRUE( _race.addRacer( sw::KinematicVehicleSettings{}, true ) == 0 );
    SW_REQUIRE_TRUE( _race.findRacer( 0 ) != nullptr );
    SW_EXPECT_NEAR( 12.0f, getAISettings( _race.findRacer( 0 )->_ai )._shellRange, kKartTolerance );
}

SW_TEST_CASE_F( KartRaceTest, ThrottlePressedLateInTheCountdownBoostsTheStart )
{
    _settings._countdown   = sw::Duration::fromSeconds( 1 );
    _settings._startWindow = sw::Duration::fromSeconds( 0.5 );
    _settings._startBoost  = sw::Duration::fromSeconds( 1 );
    open( KartTestUtil::makeRingDef( 3, {} ), 2 );

    sw::KartRacerInput press;
    press._vehicle._throttle = 1.0f;
    _race.setInput( 0, press ); // 처음부터 누른다: 너무 이르다
    for ( int32 step = 0; step < 120; ++step )
    {
        if ( step == 45 )
            _race.setInput( 1, press ); // 끝 0.25 초에 누른다
        (void)_race.update( sw::GameSeconds{ _settings._step } );
    }
    SW_EXPECT_EQUAL( 0, _race.findRacer( 0 )->_startBoostCount );
    SW_EXPECT_EQUAL( 1, _race.findRacer( 1 )->_startBoostCount );
}

SW_TEST_CASE_F( KartRaceTest, KartBehindAnotherGetsASlipstreamBoost )
{
    _settings._slipstreamDistance = 10.0f;
    _settings._slipstreamTime     = sw::Duration::fromSeconds( 0.5 );
    _settings._slipstreamBoost    = sw::Duration::fromSeconds( 0.5 );
    open( KartTestUtil::makeRingDef( 3, {} ), 3 ); // 셋째 차는 첫째 차 바로 뒤 줄이다

    sw::KartRacerInput press;
    press._vehicle._throttle = 1.0f;
    for ( int32 step = 0; step < 90; ++step )
    {
        for ( int32 racer = 0; racer < 3; ++racer )
        {
            _race.setInput( racer, press );
        }
        (void)_race.update( sw::GameSeconds{ _settings._step } );
    }
    SW_EXPECT_TRUE( _race.findRacer( 2 )->_slipstreamCount >= 1 );
    SW_EXPECT_EQUAL( 0, _race.findRacer( 0 )->_slipstreamCount );
}

/**
 * @brief [KartRaceTest] 결함: 고스트가 입력만 되살려 출발 부스트 · 슬립스트림을 받은 판의 기록이 다른 길로 갔다. 저장했다 읽어도 같은 경로다
 */
SW_TEST_CASE_F( KartRaceTest, GhostReplaysStartBoostAndSlipstream )
{
    _settings._countdown          = sw::Duration::fromSeconds( 1 );
    _settings._startWindow        = sw::Duration::fromSeconds( 0.5 );
    _settings._startBoost         = sw::Duration::fromSeconds( 1 );
    _settings._slipstreamDistance = 10.0f;
    _settings._slipstreamTime     = sw::Duration::fromSeconds( 0.5 );
    _settings._slipstreamBoost    = sw::Duration::fromSeconds( 0.5 );
    SW_REQUIRE_TRUE( _track.initialize( KartTestUtil::makeRingDef( 3, {} ) ) );
    initializeRace( _race, _settings );
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_REQUIRE_TRUE( _race.addRacer( sw::KinematicVehicleSettings{}, false ) == index );
    }
    sw::KartGhost ghost;
    _race.startGhostRecording( 2, ghost ); // 셋째 차는 첫째 차 바로 뒤 줄이다
    _race.start();

    sw::KartRacerInput press;
    press._vehicle._throttle = 1.0f;
    for ( int32 step = 0; step < 240; ++step )
    {
        if ( step >= 45 )
        {
            _race.setInput( 0, press );
            _race.setInput( 2, press );
        }
        (void)_race.update( sw::GameSeconds{ _settings._step } );
    }
    SW_REQUIRE_EQUAL( 1, _race.findRacer( 2 )->_startBoostCount );
    SW_REQUIRE_TRUE( _race.findRacer( 2 )->_slipstreamCount >= 1 );
    SW_EXPECT_TRUE( ghost.getBoostList().size() >= 2 );

    sw::vector<uint8> bytes;
    SW_REQUIRE_TRUE( ghost.serialize( bytes ) );
    sw::KartGhost restored;
    SW_REQUIRE_TRUE( restored.deserialize( bytes.data(), static_cast<int32>( bytes.size() ) ) );
    SW_EXPECT_TRUE( restored.getBoostList().size() == ghost.getBoostList().size() );

    sw::KartGhostPlayer player;
    player.initialize( restored, sw::KinematicVehicleSettings{}, _track );
    while ( KartGhostPlayerTestAccess::step( player ) )
    {
    }
    SW_EXPECT_NEAR( _race.findRacer( 2 )->_motor.getPosition()._x, player.getMotor().getPosition()._x, kKartTolerance );
    SW_EXPECT_NEAR( _race.findRacer( 2 )->_motor.getPosition()._z, player.getMotor().getPosition()._z, kKartTolerance );
}

SW_TEST_CASE_F( KartRaceTest, CoinsRaiseTopSpeedAndTheGhostReplaysThem )
{
    sw::KartTrackDef     def = KartTestUtil::makeRingDef( 3, {} );
    sw::KartTrackSpotDef coin;
    coin._at = 0.02f;
    def._listCoin.push_back( coin );
    def._coinReach = 30.0f;
    SW_REQUIRE_TRUE( _track.initialize( def ) );
    initializeRace( _race, _settings );
    SW_REQUIRE_TRUE( _race.addRacer( sw::KinematicVehicleSettings{}, false ) == 0 );
    sw::KartGhost ghost;
    _race.startGhostRecording( 0, ghost );
    _race.start();
    for ( int32 step = 0; step < 300; ++step )
    {
        sw::KartRacerInput input;
        input._vehicle._throttle = 1.0f;
        _race.setInput( 0, input );
        KartRaceTestAccess::step( _race );
    }
    SW_EXPECT_EQUAL( 1, racer( 0 )._coinCount );
    SW_EXPECT_TRUE( racer( 0 )._coinScale > 1.0f );

    sw::KartGhostPlayer player;
    player.initialize( ghost, sw::KinematicVehicleSettings{}, _track );
    while ( KartGhostPlayerTestAccess::step( player ) )
    {
    }
    SW_EXPECT_NEAR( racer( 0 )._motor.getPosition()._x, player.getMotor().getPosition()._x, kKartTolerance );
    SW_EXPECT_NEAR( racer( 0 )._motor.getPosition()._z, player.getMotor().getPosition()._z, kKartTolerance );
}

SW_TEST_CASE_F( KartRaceTest, HoldingGuardSpendsTheTrailingItemInsteadOfSpinning )
{
    open( KartTestUtil::makeRingDef( 3, {} ), 1 );
    sw::KartRacerInput guard;
    guard._bGuardItem = SW_TRUE;
    _race.giveItem( 0, "banana" );
    _race.setInput( 0, guard );

    sw::KartItemFragment hit;
    hit._spinTime = sw::Duration::fromSeconds( 1 );
    SW_EXPECT_FALSE( KartRaceTestAccess::applyHit( _race, 0, -1, {}, hit ) );
    SW_EXPECT_TRUE( racer( 0 )._itemID.empty() );
    SW_EXPECT_EQUAL( 1, racer( 0 )._guardCount );
    SW_EXPECT_TRUE( KartRaceTestAccess::applyHit( _race, 0, -1, {}, hit ) ); // 끌던 것이 없으면 맞는다
}

SW_TEST_FILE_END()
