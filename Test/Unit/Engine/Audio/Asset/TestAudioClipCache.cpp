#include "pch.h"

#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Audio/Asset/AudioPCM.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Audio/OfflineAudioEngine.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"

SW_TEST_FILE_BEGIN( TestAudioClipCache )

using namespace sw;

namespace
{
    /** @brief 모노 샘플 @p frameCount 개짜리 클립입니다(바이트는 frameCount × 2). */
    shared_ptr<const AudioClipData> makeClip( uint32 frameCount )
    {
        shared_ptr<AudioClipData> pClip = make_shared<AudioClipData>();
        pClip->_listSample.assign( frameCount, int16{ 0 } );
        pClip->_frameCount   = frameCount;
        pClip->_sampleRate   = 48000;
        pClip->_channelCount = 1;
        return pClip;
    }
} // namespace

/**
 * @brief [AudioClipCacheTest] 예산을 넘으면 아무도 잡지 않은 클립을 가장 오래 안 쓴 것부터 뺀다
 * @details 예전에는 캐시가 더하기만 해서 한 번 재생한 소리의 PCM 이 프로세스 끝까지 남았다(감사 S-3). 변이: `storeResult` 의 퇴출 호출을 빼면 첫 단언이 진다.
 */
SW_TEST_CASE( AudioClipCacheTest, EvictsUnreferencedClipsOverBudget )
{
    AudioClipCache cache;
    cache.setBudgetBytes( 1000 );
    cache.addClip( hashed_string( "a.wav" ), makeClip( 200 ) ); // 400 바이트
    cache.addClip( hashed_string( "b.wav" ), makeClip( 200 ) );
    SW_EXPECT_TRUE( cache.findClip( hashed_string( "a.wav" ) ) != nullptr ); // a 를 썼다 — 이제 b 가 가장 오래 안 쓴 것이다
    cache.addClip( hashed_string( "c.wav" ), makeClip( 200 ) );              // 1200 > 1000

    SW_EXPECT_FALSE( cache.findLoadState( hashed_string( "b.wav" ) ).has_value() );
    SW_EXPECT_TRUE( cache.findClip( hashed_string( "a.wav" ) ) != nullptr );
    SW_EXPECT_TRUE( cache.findClip( hashed_string( "c.wav" ) ) != nullptr );
    SW_EXPECT_EQUAL( uint64{ 800 }, cache.getCachedBytes() );
}

/** @brief [AudioClipCacheTest] 메모리 부족 통지(`evictUnused`)는 예산 안에 있어도 아무도 잡지 않은 클립을 모두 빼고, 재생 중인 것만 남깁니다. */
SW_TEST_CASE( AudioClipCacheTest, EvictUnusedKeepsOnlyPlayingClips )
{
    AudioClipCache cache;
    cache.setBudgetBytes( 1000 );
    cache.addClip( hashed_string( "a.wav" ), makeClip( 100 ) ); // 200 바이트
    const shared_ptr<const AudioClipData> pPlayingA = cache.findClip( hashed_string( "a.wav" ) );
    cache.addClip( hashed_string( "b.wav" ), makeClip( 100 ) );

    cache.evictUnused();
    SW_EXPECT_TRUE( cache.findLoadState( hashed_string( "a.wav" ) ).has_value() );
    SW_EXPECT_FALSE( cache.findLoadState( hashed_string( "b.wav" ) ).has_value() );
    SW_EXPECT_EQUAL( uint64{ 200 }, cache.getCachedBytes() );
}

/** @brief [AudioClipCacheTest] 재생 중인 보이스가 잡은 클립은 빼지 않는다 — 모두 잡혀 있으면 예산을 넘긴 채 둔다. */
SW_TEST_CASE( AudioClipCacheTest, PlayingClipIsNotEvicted )
{
    AudioClipCache cache;
    cache.setBudgetBytes( 1000 );
    cache.addClip( hashed_string( "a.wav" ), makeClip( 200 ) );
    const shared_ptr<const AudioClipData> pPlayingA = cache.findClip( hashed_string( "a.wav" ) ); // 보이스가 재생 중이다
    cache.addClip( hashed_string( "b.wav" ), makeClip( 200 ) );
    const shared_ptr<const AudioClipData> pPlayingB = cache.findClip( hashed_string( "b.wav" ) );
    cache.addClip( hashed_string( "c.wav" ), makeClip( 200 ) ); // 넘었지만 a · b 는 재생 중, c 는 방금 넣었다

    SW_EXPECT_TRUE( cache.findLoadState( hashed_string( "a.wav" ) ).has_value() );
    SW_EXPECT_TRUE( cache.findLoadState( hashed_string( "b.wav" ) ).has_value() );
    SW_EXPECT_TRUE( cache.findLoadState( hashed_string( "c.wav" ) ).has_value() );
    SW_EXPECT_EQUAL( uint64{ 1200 }, cache.getCachedBytes() );

    // 다음 넣기는 잡히지 않은 c 만 뺄 수 있다 — a · b 가 c 보다 오래됐어도 재생 중이라 남는다.
    cache.addClip( hashed_string( "d.wav" ), makeClip( 50 ) ); // 100 바이트, 1300 > 1000
    SW_EXPECT_FALSE( cache.findLoadState( hashed_string( "c.wav" ) ).has_value() );
    SW_EXPECT_TRUE( cache.findLoadState( hashed_string( "a.wav" ) ).has_value() );
    SW_EXPECT_EQUAL( uint64{ 900 }, cache.getCachedBytes() );
}

/** @brief [AudioClipCacheTest] 같은 경로를 바꿔 넣으면 바이트 합이 옛 클립을 빼고 새 클립을 더한다(핫 리로드). */
SW_TEST_CASE( AudioClipCacheTest, ReplacingClipKeepsByteCountExact )
{
    AudioClipCache cache;
    cache.setBudgetBytes( 1000 );
    cache.addClip( hashed_string( "a.wav" ), makeClip( 200 ) );
    cache.addClip( hashed_string( "a.wav" ), makeClip( 100 ) );
    SW_EXPECT_EQUAL( uint64{ 200 }, cache.getCachedBytes() );
    cache.clear();
    SW_EXPECT_EQUAL( uint64{ 0 }, cache.getCachedBytes() );
}

/**
 * @brief [AudioClipCacheTest] 퇴출은 최근 사용 목록의 앞(가장 오래 안 쓴 것)부터 걷고, 재생 중인 것은 건너뛰어 그다음 것을 뺀다
 * @details 예전에는 퇴출마다 맵 전체를 훑어 가장 작은 사용 시각을 찾았다. 변이: `LRUCache::touch` 가 순서를 새로 하지 않으면 넣은 순서대로 c 가 빠져 끝 단언들이 진다.
 */
SW_TEST_CASE( AudioClipCacheTest, EvictionWalksRecencyOrderSkippingPlaying )
{
    AudioClipCache cache;
    cache.setBudgetBytes( 1000 );
    cache.addClip( hashed_string( "a.wav" ), makeClip( 100 ) ); // 200 바이트
    const shared_ptr<const AudioClipData> pPlayingA = cache.findClip( hashed_string( "a.wav" ) );
    cache.addClip( hashed_string( "b.wav" ), makeClip( 100 ) );
    cache.addClip( hashed_string( "c.wav" ), makeClip( 100 ) );
    cache.addClip( hashed_string( "d.wav" ), makeClip( 100 ) );
    SW_EXPECT_TRUE( cache.findLoadState( hashed_string( "c.wav" ) ).has_value() ); // 순서: a b d c

    cache.addClip( hashed_string( "e.wav" ), makeClip( 200 ) ); // 1200 > 1000 — a 는 재생 중, 그다음 b 를 뺀다
    SW_EXPECT_TRUE( cache.findLoadState( hashed_string( "a.wav" ) ).has_value() );
    SW_EXPECT_FALSE( cache.findLoadState( hashed_string( "b.wav" ) ).has_value() );
    SW_EXPECT_EQUAL( uint64{ 1000 }, cache.getCachedBytes() );

    // 위에서 a 를 다시 물어 순서가 d c e a 다 — 다음 퇴출은 d 를 뺀다(c 는 d 보다 늦게 물었다).
    cache.addClip( hashed_string( "f.wav" ), makeClip( 100 ) );
    SW_EXPECT_FALSE( cache.findLoadState( hashed_string( "d.wav" ) ).has_value() );
    SW_EXPECT_TRUE( cache.findLoadState( hashed_string( "c.wav" ) ).has_value() );
    SW_EXPECT_EQUAL( uint64{ 1000 }, cache.getCachedBytes() );
}

/**
 * @brief [AudioClipCacheTest] 푼 클립은 샘플마다 2 바이트이고, 16 비트 원본의 값이 양 끝까지 그대로 남는다
 * @details float 로 두면 같은 소리가 두 배를 상주시킨다(허브의 푼 소리 8.9 MB). 변이: `_listSample` 을 float32 로 되돌리면 바이트 기대가, 배율을 32767 로 바꾸면 값 기대가 진다.
 */
SW_TEST_CASE( AudioClipCacheTest, DecodedClipKeepsSixteenBitSamples )
{
    const vector<int16> listSource{ std::numeric_limits<int16>::min(), -12345, -1, 0, 1, 12345, std::numeric_limits<int16>::max(), 7 };
    AudioPCM            pcm;
    pcm._sampleRate    = 48000;
    pcm._channelCount  = 2;
    pcm._bitsPerSample = 16;
    for ( const int16 sample : listSource )
    {
        pcm._listData.push_back( static_cast<uint8>( static_cast<uint16>( sample ) & 0xffu ) );
        pcm._listData.push_back( static_cast<uint8>( static_cast<uint16>( sample ) >> 8 ) );
    }
    AudioClipData clip;
    SW_REQUIRE_TRUE( AudioClipData::convertPCM( pcm, clip ) );
    SW_EXPECT_TRUE( clip._listSample == listSource );
    SW_EXPECT_EQUAL( pcm._listData.size(), clip.getByteCount() );

    SW_EXPECT_EQUAL( std::numeric_limits<int16>::max(), AudioPCM::toInt16Sample( 1.5f ) ); // 범위 밖은 감기지 않고 잘린다
    SW_EXPECT_EQUAL( std::numeric_limits<int16>::min(), AudioPCM::toInt16Sample( -1.5f ) );
}

/**
 * @brief [AudioClipCacheTest] 소리 파일의 코덱은 종류의 접미사 칸이 정한다(대소문자 무시) — 디코더 고르기가 확장자 글을 다시 비교하지 않는다
 * @details 음성 대조: `.wav` 줄의 형식 칸을 빠뜨리면 기본값(Vorbis)이 되어 WAV 기대가 진다. 접미사 찾기가 대소문자를 가리면 `.OGG` 기대가 진다.
 */
SW_TEST_CASE( AudioClipCacheTest, FileFormatComesFromTheSuffixRow )
{
    SW_EXPECT_TRUE( AudioClipAssetType::findFileFormat( "game/sfx/step.OGG" ) == AudioFileFormat::Vorbis );
    SW_EXPECT_TRUE( AudioClipAssetType::findFileFormat( "game/sfx/step.wav" ) == AudioFileFormat::WAV );
    SW_EXPECT_TRUE( AudioClipAssetType::findFileFormat( "game/music/theme.mp3" ) == AudioFileFormat::Other );
    SW_EXPECT_TRUE( AudioClipAssetType::findFileFormat( "game/sfx/step.txt" ) == AudioFileFormat::Other );
}

/**
 * @brief [AudioClipCacheTest] 이벤트 라이브러리를 올려도 소리를 읽지도 풀지도 않는다 — 처음 낼 때 그 이벤트의 소리만 읽어 푼다
 * @details 올릴 때 모두 풀면 허브 라이브러리 하나가 한 번도 내지 않은 소리까지 68 MB, 압축 바이트만 읽어도 3.6 MB 를 상주시킨다. 로드 작업을 부른 자리에서 끝내 이 스레드의 Audio 바이트로 본다.
 *          변이: `loadEventLibrary` 가 `requestClip` 을 부르면 아래 세 기대가 지고, 파일 바이트만 쥐어도 Audio 바이트 기대가 진다.
 */
SW_TEST_CASE( AudioClipCacheTest, LoadingLibraryDoesNotReadClips )
{
    const test::ScopedDeterministicRunPolicy policy{ true };
    const utf8* const                        pClipPath = "common/sounds/artisticdude/swishes/swish_07.ogg";
    const hashed_string                      eventName( "test.swish" );
    test::OfflineAudioEngine                 audio;
    AudioClipCache&                          cache       = audio.getEngine().getClipCache();
    const uint64                             beforeBytes = cache.getCachedBytes();

    AudioClipEntry clip;
    clip._path = pClipPath;
    AudioEventDef event;
    event._name = eventName;
    event._bus  = hashed_string( AudioMixerDef::kBusSFX );
    event._listClip.push_back( clip );
    const shared_ptr<AudioEventLibrary> pLibrary = make_shared<AudioEventLibrary>();
    pLibrary->_listEvent.push_back( event );
    const int64 beforeTagBytes = Memory::getThreadLiveBytes( AudioClipCache::kMemoryTag );
    SW_REQUIRE_TRUE( audio.getEngine().loadEventLibrary( hashed_string( "swish.audioevents.xml" ), pLibrary ) );
    SW_EXPECT_TRUE( pLibrary.use_count() > 1 ); // 엔진이 정의를 베끼지 않고 함께 쥔다 — 게임이 다시 설 때마다 사본을 만들지 않는다
    SW_EXPECT_EQUAL( beforeTagBytes, Memory::getThreadLiveBytes( AudioClipCache::kMemoryTag ) );
    SW_EXPECT_FALSE( cache.findLoadState( clip._path.getKey() ).has_value() );
    SW_EXPECT_EQUAL( beforeBytes, cache.getCachedBytes() );

    SW_EXPECT_TRUE( audio.getEngine().postEvent( eventName, AudioEmitterID{} ).isValid() );
    SW_EXPECT_TRUE( cache.findLoadState( clip._path.getKey() ) == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( cache.getCachedBytes() > beforeBytes );
}

SW_TEST_FILE_END()
