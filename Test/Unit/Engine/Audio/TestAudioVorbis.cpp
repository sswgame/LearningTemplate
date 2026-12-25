#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Audio/AudioPCM.h"
#include "Engine/Audio/AudioVorbisDecoder.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAudioVorbis )

// AudioVorbisTest — 저장소의 실제 .ogg 를 디코더가 끝까지 푸는지(nogpu).
// 약어 일괄 변경이 Ogg 페이지 매직 "OggS" 를 "OGGS" 로 바꿔 모든 .ogg 가 디코드에 실패했다(1dafbae0c9) — 형식 매직은 바깥 규격이라 이름 규칙의 대상이 아니다.

/**
 * @brief [AudioVorbisTest] 실제 Vorbis 파일을 풀면 채널 · 표본율 · PCM 바이트가 있다
 */
SW_TEST_CASE( AudioVorbisTest, DecodesARealOggFile )
{
    sw::StringBuilder<sw::constant::buffer::kMax512> path;
    path.appendFormat( "%#/Content/common/resource/sounds/kenney/impact_sounds/footstep/footstep_concrete_000.ogg", sw::ProcessRoots::get()._project.str() );
    sw::vector<uint8> bytes;
    SW_REQUIRE_TRUE( sw::FileUtil::readFile( sw::FileUtil::toDiskPath( path.view() ), bytes ).has_value() );
    SW_REQUIRE_TRUE( bytes.size() > 4 );

    sw::AudioPCM pcm;
    SW_REQUIRE_TRUE( sw::AudioVorbisDecoder::decode( bytes.data(), bytes.size(), pcm ) );
    SW_EXPECT_TRUE( pcm._channelCount > 0 );
    SW_EXPECT_TRUE( pcm._sampleRate > 0 );
    SW_EXPECT_TRUE( pcm._listData.empty() == false );
}

/**
 * @brief [AudioVorbisTest] 디코드 출력 상한은 경계까지 받고 넘는 첫 바이트부터 거절하며, 더하기가 넘쳐 감겨도 거절한다
 * @details 디코드 루프(OGG · Media Foundation)가 이 판정을, `AudioClipData::convertPCM` 이 같은 상한(`AudioPCM::kDecodeLimits`)을 쓴다. 변이: 덧셈으로 비교하면 마지막 단언이 진다.
 */
SW_TEST_CASE( AudioVorbisTest, DecodeOutputLimitRejectsTheFirstByteOver )
{
    constexpr sw::ReadLimits kLimits = sw::AudioPCM::kDecodeLimits;
    constexpr uint64         kLimit  = kLimits._maxByteCount;
    SW_EXPECT_TRUE( kLimits.allowsAppendedBytes( 0, kLimit ) );
    SW_EXPECT_TRUE( kLimits.allowsAppendedBytes( kLimit - 4, 4 ) );
    SW_EXPECT_FALSE( kLimits.allowsAppendedBytes( kLimit - 4, 5 ) );
    SW_EXPECT_FALSE( kLimits.allowsAppendedBytes( kLimit + 1, 0 ) );
    SW_EXPECT_FALSE( kLimits.allowsAppendedBytes( 16, static_cast<uint64>( -8 ) ) );
}

SW_TEST_FILE_END()
