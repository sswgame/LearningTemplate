#include "pch.h"

#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/Mix/AudioMixer.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Audio/Mix/AudioSnapshotMixer.h"
#include "Engine/Audio/DSP/AudioEffect.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Audio/Mix/AudioSnapshotMixerTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestAudioSnapshotMixer )

using namespace sw;

namespace
{
    /** @struct AudioEffectTestAccess @brief `AudioEffect` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AudioEffectTestAccess
    {
        static constexpr const utf8* kListParameterField = "_listParameter";

        static float32 getParameter( const AudioEffect& self, uint32 parameterIndex ) { return test::ReflectedFieldRead::readReference<vector<float32>>( self, kListParameterField )[parameterIndex]; }
    };

    struct AudioSnapshotTestUtil
    {
        static constexpr Duration kFadeSeconds = Duration::fromSeconds( AudioBlockView::kBlockSeconds * 2.0f ); // 블록 둘에 끝나는 페이드

        static AudioSnapshotDef makeSnapshot( const utf8* pName, float32 musicDb )
        {
            AudioSnapshotDef snapshot{};
            snapshot._name    = hashed_string( pName );
            snapshot._fadeIn  = kFadeSeconds;
            snapshot._fadeOut = kFadeSeconds;
            AudioSnapshotBusDef busVolume{};
            busVolume._bus      = hashed_string( "music" );
            busVolume._volumeDb = musicDb;
            snapshot._listBusVolume.push_back( busVolume );
            return snapshot;
        }

        static AudioMixerDef makeDesc()
        {
            AudioMixerDef desc{};
            AudioBusDef   master{};
            master._name = hashed_string( AudioMixerDef::kBusMaster );
            desc._listBus.push_back( master );
            AudioBusDef music{};
            music._name   = hashed_string( "music" );
            music._parent = master._name;
            desc._listBus.push_back( music );
            desc._listSnapshot.push_back( makeSnapshot( "Duck", -12.0f ) );
            desc._listSnapshot.push_back( makeSnapshot( "Hush", -6.0f ) );
            return desc;
        }

        static float32 getMusicOffsetDb( const AudioMixer& mixer )
        {
            return mixer.getBusVolumeOffsetDb( mixer.findBusIndex( hashed_string( "music" ) ).value() );
        }
    };
    using Util = AudioSnapshotTestUtil;
} // namespace

/** @brief [AudioSnapshotMixerTest] 세기는 페이드 시간에 맞춰 오르내리고 오프셋은 세기 x dB 다. 다 빠지면 목록에서 사라진다 */
SW_TEST_CASE( AudioSnapshotMixerTest, FadesInAndOut )
{
    AudioMixer mixer;
    SW_REQUIRE_TRUE( mixer.initialize( Util::makeDesc(), AudioChannelLayout::Stereo ) );
    AudioSnapshotMixer  snapshots;
    const hashed_string duck( "Duck" );

    snapshots.startSnapshot( mixer, duck );
    SW_EXPECT_NEAR( 0.0f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, duck ), 0.0001f );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( 0.5f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, duck ), 0.0001f );
    SW_EXPECT_NEAR( -6.0f, Util::getMusicOffsetDb( mixer ), 0.001f );
    snapshots.update( mixer );
    snapshots.update( mixer ); // 목표에서 멈춘다
    SW_EXPECT_NEAR( 1.0f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, duck ), 0.0001f );
    SW_EXPECT_NEAR( -12.0f, Util::getMusicOffsetDb( mixer ), 0.001f );

    snapshots.stopSnapshot( duck );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( 0.5f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, duck ), 0.0001f );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( 0.0f, Util::getMusicOffsetDb( mixer ), 0.001f );
    SW_EXPECT_NEAR( 0.0f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, duck ), 0.0001f );
}

/** @brief [AudioSnapshotMixerTest] 페이드 시간이 0 이면 바로 닿는다 — 0 으로 나누지 않는다 */
SW_TEST_CASE( AudioSnapshotMixerTest, ZeroFadeIsInstant )
{
    AudioMixerDef desc            = Util::makeDesc();
    desc._listSnapshot[0]._fadeIn = Duration::zero();
    AudioMixer mixer;
    SW_REQUIRE_TRUE( mixer.initialize( desc, AudioChannelLayout::Stereo ) );
    AudioSnapshotMixer snapshots;
    snapshots.startSnapshot( mixer, hashed_string( "Duck" ) );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( 1.0f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, hashed_string( "Duck" ) ), 0.0001f );
}

/** @brief [AudioSnapshotMixerTest] 켠 스냅샷들의 버스 오프셋은 더해진다 */
SW_TEST_CASE( AudioSnapshotMixerTest, BusOffsetsAdd )
{
    AudioMixer mixer;
    SW_REQUIRE_TRUE( mixer.initialize( Util::makeDesc(), AudioChannelLayout::Stereo ) );
    AudioSnapshotMixer snapshots;
    snapshots.setSnapshotIntensity( mixer, hashed_string( "Duck" ), 1.0f );
    snapshots.setSnapshotIntensity( mixer, hashed_string( "Hush" ), 0.5f );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( -15.0f, Util::getMusicOffsetDb( mixer ), 0.001f );
}

/** @brief [AudioSnapshotMixerTest] 게임이 끄는 세기는 페이드가 없고 0 이어도 목록에 남는다. 범위 밖 값은 0 ~ 1 로 자른다 */
SW_TEST_CASE( AudioSnapshotMixerTest, DrivenIntensityIsClampedAndStays )
{
    AudioMixer mixer;
    SW_REQUIRE_TRUE( mixer.initialize( Util::makeDesc(), AudioChannelLayout::Stereo ) );
    AudioSnapshotMixer  snapshots;
    const hashed_string duck( "Duck" );

    snapshots.setSnapshotIntensity( mixer, duck, 3.0f );
    SW_EXPECT_NEAR( 1.0f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, duck ), 0.0001f );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( -12.0f, Util::getMusicOffsetDb( mixer ), 0.001f );

    snapshots.setSnapshotIntensity( mixer, duck, -1.0f );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( 0.0f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, duck ), 0.0001f );

    // 0 에서 다시 끌어도 페이드 없이 바로 그 값이다
    snapshots.update( mixer );
    snapshots.setSnapshotIntensity( mixer, duck, 0.25f );
    SW_EXPECT_NEAR( 0.25f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, duck ), 0.0001f );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( -3.0f, Util::getMusicOffsetDb( mixer ), 0.001f );

    // 끄면 지금 세기에서 페이드로 내려간다
    snapshots.stopSnapshot( duck );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( 0.0f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, duck ), 0.0001f );
}

/** @brief [AudioSnapshotMixerTest] 없는 스냅샷은 오류를 남기고 아무것도 켜지 않는다 */
SW_TEST_CASE( AudioSnapshotMixerTest, UnknownSnapshotIsAnError )
{
    SW_EXPECT_LOG( "AudioSnapshotMixer.UnknownAudioSnapshot" );
    AudioMixer mixer;
    SW_REQUIRE_TRUE( mixer.initialize( Util::makeDesc(), AudioChannelLayout::Stereo ) );
    AudioSnapshotMixer snapshots;
    snapshots.startSnapshot( mixer, hashed_string( "Nope" ) );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( 0.0f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, hashed_string( "Nope" ) ), 0.0001f );
    SW_EXPECT_NEAR( 0.0f, Util::getMusicOffsetDb( mixer ), 0.001f );
}

/** @brief [AudioSnapshotMixerTest] 사용자 볼륨은 0 ~ 1 로 자른다. 음소거는 데이터 값과 OR 다 — 사용자가 꺼도 데이터의 음소거는 남는다 */
SW_TEST_CASE( AudioSnapshotMixerTest, UserStateCombinesWithData )
{
    AudioMixerDef desc       = Util::makeDesc();
    desc._listBus[1]._bMuted = true;
    AudioMixer mixer;
    SW_REQUIRE_TRUE( mixer.initialize( desc, AudioChannelLayout::Stereo ) );
    AudioSnapshotMixer  snapshots;
    const hashed_string music( "music" );
    const uint32        musicIndex = mixer.findBusIndex( music ).value();

    snapshots.setBusUserVolume( mixer, music, 5.0f );
    SW_EXPECT_NEAR( 1.0f, mixer.getBusUserVolume( musicIndex ), 0.0001f );
    snapshots.setBusMuted( mixer, music, false );
    SW_EXPECT_TRUE( mixer.isBusMuted( musicIndex ) );
    snapshots.setBusSolo( mixer, music, true );
    SW_EXPECT_TRUE( mixer.isBusSolo( musicIndex ) );
}

/** @brief [AudioSnapshotMixerTest] 사용자 상태 되돌리기(자동화 단계 사이)는 믹서 창이 건 볼륨 · 음소거 · 솔로를 풀고 그래프 데이터의 음소거만 남긴다 */
SW_TEST_CASE( AudioSnapshotMixerTest, ResetUserStateKeepsOnlyData )
{
    AudioMixerDef desc       = Util::makeDesc();
    desc._listBus[1]._bMuted = true;
    AudioMixer mixer;
    SW_REQUIRE_TRUE( mixer.initialize( desc, AudioChannelLayout::Stereo ) );
    AudioSnapshotMixer  snapshots;
    const hashed_string master( AudioMixerDef::kBusMaster );
    const uint32        masterIndex = mixer.findBusIndex( master ).value();
    const uint32        musicIndex  = mixer.findBusIndex( hashed_string( "music" ) ).value();

    snapshots.setBusUserVolume( mixer, master, 0.25f );
    snapshots.setBusMuted( mixer, master, true );
    snapshots.setBusSolo( mixer, master, true );
    snapshots.resetBusUserState( mixer );
    SW_EXPECT_NEAR( 1.0f, mixer.getBusUserVolume( masterIndex ), 0.0001f );
    SW_EXPECT_FALSE( mixer.isBusMuted( masterIndex ) );
    SW_EXPECT_FALSE( mixer.isBusSolo( masterIndex ) );
    SW_EXPECT_TRUE( mixer.isBusMuted( musicIndex ) );
}

/** @brief [AudioSnapshotMixerTest] 믹서를 갈아 끼우면 사용자 상태는 옮겨 가고(그때 생긴 버스 포함), 새 그래프에 없는 스냅샷은 지운다 */
SW_TEST_CASE( AudioSnapshotMixerTest, AdoptMixerKeepsUserStateAndDropsLostSnapshots )
{
    AudioMixer oldMixer;
    SW_REQUIRE_TRUE( oldMixer.initialize( Util::makeDesc(), AudioChannelLayout::Stereo ) );
    AudioSnapshotMixer  snapshots;
    const hashed_string music( "music" );
    snapshots.setBusUserVolume( oldMixer, music, 0.25f );
    snapshots.setBusUserVolume( oldMixer, hashed_string( "late" ), 0.75f ); // 아직 없는 버스의 값은 그 이름이 생길 때까지 들고 있다
    snapshots.setSnapshotIntensity( oldMixer, hashed_string( "Duck" ), 1.0f );
    snapshots.setSnapshotIntensity( oldMixer, hashed_string( "Hush" ), 1.0f );

    AudioMixerDef nextDesc = Util::makeDesc();
    nextDesc._listSnapshot.erase( nextDesc._listSnapshot.begin() ); // Duck 이 사라진다
    AudioBusDef late{};
    late._name   = hashed_string( "late" );
    late._parent = hashed_string( AudioMixerDef::kBusMaster );
    nextDesc._listBus.push_back( late );
    AudioMixer nextMixer;
    SW_REQUIRE_TRUE( nextMixer.initialize( nextDesc, AudioChannelLayout::Stereo ) );

    snapshots.applyMixer( nextMixer );
    SW_EXPECT_NEAR( 0.25f, nextMixer.getBusUserVolume( nextMixer.findBusIndex( music ).value() ), 0.0001f );
    SW_EXPECT_NEAR( 0.75f, nextMixer.getBusUserVolume( nextMixer.findBusIndex( hashed_string( "late" ) ).value() ), 0.0001f );
    SW_EXPECT_NEAR( 0.0f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, hashed_string( "Duck" ) ), 0.0001f );
    SW_EXPECT_NEAR( 1.0f, AudioSnapshotMixerTestAccess::getSnapshotIntensity( snapshots, hashed_string( "Hush" ) ), 0.0001f );
    snapshots.update( nextMixer );
    SW_EXPECT_NEAR( -6.0f, Util::getMusicOffsetDb( nextMixer ), 0.001f );
}

/** @brief [AudioSnapshotMixerTest] 스냅샷의 이펙트 파라미터는 그래프가 들어올 때 풀어 둔 슬롯으로 데이터 값에서 세기만큼 보간되고, 모두 빠지면 데이터 값으로 돌아온다 */
SW_TEST_CASE( AudioSnapshotMixerTest, EffectParameterBlendsThroughResolvedSlots )
{
    AudioMixerDef desc = Util::makeDesc();
    AudioEffectDef compressor{};
    compressor._type = hashed_string( "Compressor" );
    desc._listBus[1]._listEffect.push_back( compressor );
    AudioSnapshotEffectDef snapshotEffect{};
    snapshotEffect._bus       = hashed_string( "music" );
    snapshotEffect._effect    = hashed_string( "Compressor" );
    snapshotEffect._parameter = hashed_string( "thresholdDb" );
    snapshotEffect._value     = -30.0f;
    desc._listSnapshot[0]._listEffectParameter.push_back( snapshotEffect );

    AudioMixer mixer;
    SW_REQUIRE_TRUE( mixer.initialize( desc, AudioChannelLayout::Stereo ) );
    AudioSnapshotMixer snapshots;
    snapshots.resolveSlots( mixer );
    const AudioEffect* pEffect = mixer.findEffect( mixer.findBusIndex( hashed_string( "music" ) ).value(), hashed_string( "Compressor" ) );
    SW_REQUIRE_TRUE( pEffect != nullptr );
    const uint32 parameterIndex = pEffect->findParameterIndex( hashed_string( "thresholdDb" ) ).value();
    SW_EXPECT_NEAR( -18.0f, AudioEffectTestAccess::getParameter( *pEffect, parameterIndex ), 0.001f ); // 데이터에 적지 않은 값은 종류 기본값이다

    snapshots.setSnapshotIntensity( mixer, hashed_string( "Duck" ), 0.5f );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( -24.0f, AudioEffectTestAccess::getParameter( *pEffect, parameterIndex ), 0.001f );

    snapshots.setSnapshotIntensity( mixer, hashed_string( "Duck" ), 0.0f );
    snapshots.update( mixer );
    SW_EXPECT_NEAR( -18.0f, AudioEffectTestAccess::getParameter( *pEffect, parameterIndex ), 0.001f );
}

SW_TEST_FILE_END()
