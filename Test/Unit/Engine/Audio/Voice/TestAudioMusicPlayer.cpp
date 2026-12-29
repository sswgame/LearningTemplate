// AudioMusicPlayerTest — 적응형 음악을 시작 구간 안의 자리부터 내면 구간 시계가 그 자리에서 시작한다(채보 편집기의 미리 듣기가 읽는 시계). 음악 시계가 흐른 만큼까지만 건너뛴다(nogpu).
#include "pch.h"

#include "Engine/Audio/Asset/AudioMusicDef.h"
#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Audio/OfflineAudioEngine.h"

SW_TEST_FILE_BEGIN( TestAudioMusicPlayer )

namespace
{
    /** @brief 블록 하나가 흐르는 박입니다(음악의 기본 템포 120 BPM — 한 박이 0.5 초). */
    constexpr float64 kBlockBeats = static_cast<float64>( sw::AudioBlockView::kBlockFrameCount ) / static_cast<float64>( sw::AudioBlockView::kSampleRate ) * 2.0;

    /** @brief 픽스처의 클립 한 레이어를 되풀이하는 구간 하나짜리 음악입니다. */
    sw::shared_ptr<const sw::AudioMusicDef> makeLoopMusic()
    {
        sw::AudioMusicLayerDef layer;
        layer._path = sw::test::OfflineAudioEngine::kClipPath;
        sw::AudioMusicSegmentDef segment;
        segment._name = sw::hashed_string( "Song" );
        segment._listLayer.push_back( layer );
        sw::shared_ptr<sw::AudioMusicDef> pMusic = sw::make_shared<sw::AudioMusicDef>();
        pMusic->_bus                             = sw::hashed_string( sw::AudioMixerDef::kBusMusic );
        pMusic->_listSegment.push_back( segment );
        return pMusic;
    }
} // namespace

/**
 * @brief [AudioMusicPlayerTest] 2 초 들어간 자리부터 낸 음악의 구간 시계는 4 박(120 BPM)에서 시작해 그 뒤로 흐른다
 * @details 변이: 건너뛸 길이를 버리고 구간 시작을 지금으로 두면(`_segmentStart = now`) 첫 블록의 박이 0 근처라 단언이 진다.
 */
SW_TEST_CASE( AudioMusicPlayerTest, StartOffsetPlacesTheSegmentClock )
{
    const uint32                 blocksPerSecond = sw::AudioBlockView::kSampleRate / sw::AudioBlockView::kBlockFrameCount + 1;
    sw::test::OfflineAudioEngine offline;
    sw::AudioEngine&             engine = offline.getEngine();
    offline.renderBlocks( blocksPerSecond * 3 ); // 음악 시계가 건너뛸 길이보다 앞서게 먼저 흘린다

    SW_REQUIRE_TRUE( engine.startMusic( makeLoopMusic(), sw::Duration::zero(), sw::Duration::fromSeconds( 2 ) ).isValid() );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( engine.getMusicStatus()._bPlaying );
    const float64 startBeat = engine.getMusicStatus()._beat;
    SW_EXPECT_NEAR( 4.0 + kBlockBeats, startBeat, kBlockBeats + 1e-9 ); // 명령을 적용한 블록 하나가 흘렀다

    offline.renderBlocks( 8 );
    SW_EXPECT_NEAR( startBeat + 8.0 * kBlockBeats, engine.getMusicStatus()._beat, 1e-9 );
}

/** @brief [AudioMusicPlayerTest] 음악 시계가 흐른 것보다 멀리 건너뛰라고 하면 흐른 만큼만 건너뛰고, 구간 시계가 그 실제 자리를 알린다(시계가 음수로 감기지 않는다) */
SW_TEST_CASE( AudioMusicPlayerTest, OffsetBeyondTheClockSkipsOnlyWhatHasRun )
{
    constexpr uint32             kWarmBlocks = 4;
    sw::test::OfflineAudioEngine offline;
    sw::AudioEngine&             engine = offline.getEngine();
    offline.renderBlocks( kWarmBlocks );

    SW_REQUIRE_TRUE( engine.startMusic( makeLoopMusic(), sw::Duration::zero(), sw::Duration::fromSeconds( 60 ) ).isValid() );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( engine.getMusicStatus()._bPlaying );
    SW_EXPECT_TRUE( engine.getMusicStatus()._beat <= static_cast<float64>( kWarmBlocks + 2 ) * kBlockBeats );
}

/** @brief [AudioMusicPlayerTest] 건너뛸 길이를 주지 않으면 구간의 처음부터 낸다(게임이 부르는 길 그대로) */
SW_TEST_CASE( AudioMusicPlayerTest, NoOffsetStartsAtTheSegmentBeginning )
{
    sw::test::OfflineAudioEngine offline;
    sw::AudioEngine&             engine = offline.getEngine();
    offline.renderBlocks( 16 );

    SW_REQUIRE_TRUE( engine.startMusic( makeLoopMusic(), sw::Duration::zero() ).isValid() );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( engine.getMusicStatus()._beat <= 2.0 * kBlockBeats );
}

SW_TEST_FILE_END()
