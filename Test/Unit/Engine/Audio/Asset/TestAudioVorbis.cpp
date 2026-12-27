#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Audio/Asset/AudioPCM.h"
#include "Engine/Audio/Asset/AudioStreamSource.h"
#include "Engine/Audio/Asset/AudioVorbisDecoder.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAudioVorbis )

namespace
{
    /** @brief 저장소의 Ogg 를 읽고, 주석 패킷을 늘려 다시 페이지로 나누는 도우미입니다. */
    struct OGGTestFile
    {
        static constexpr size_t kPageHeaderSize  = 27;
        static constexpr size_t kMaxSegmentCount = 255;
        static constexpr uint8  kFullLacing      = 255; ///< 이 값이면 패킷이 다음 조각으로 이어진다

        /** @brief 저장소 뿌리 기준 @p relativePath 의 바이트를 읽습니다. */
        [[nodiscard]] static bool read( sw::string_view relativePath, sw::vector<uint8>& outBytes )
        {
            sw::StringBuilder<sw::constant::buffer::kMax512> path;
            path.appendFormat( "%#/%#", sw::ProcessRoots::get()._project.str(), relativePath );
            return sw::FileUtil::readFile( sw::FileUtil::toDiskPath( path.view() ), outBytes ).has_value();
        }

        /** @brief @p pageOffset 에서 시작하는 페이지의 본문 크기입니다. */
        static size_t computeBodySize( const sw::vector<uint8>& bytes, size_t pageOffset )
        {
            size_t       bodySize     = 0;
            const size_t segmentCount = bytes[pageOffset + kPageHeaderSize - 1];
            for ( size_t segmentIndex = 0; segmentIndex < segmentCount; ++segmentIndex )
            {
                bodySize += bytes[pageOffset + kPageHeaderSize + segmentIndex];
            }
            return bodySize;
        }

        /**
         * @brief @p source 의 주석 패킷을 글 @p commentSize 바이트짜리로 바꿉니다. 둘째 페이지(주석 + 설정 패킷)만 다시 나누고 나머지 페이지는 그대로 둡니다.
         * @details 다시 나눈 페이지의 CRC 는 0 이고 뒤 페이지의 순번도 고치지 않는다. stb_vorbis 는 차례로 읽을 때 둘 다 보지 않는다.
         */
        static sw::vector<uint8> makeWithComment( const sw::vector<uint8>& source, size_t commentSize )
        {
            const size_t secondPage   = kPageHeaderSize + source[kPageHeaderSize - 1] + computeBodySize( source, 0 );
            const size_t segmentCount = source[secondPage + kPageHeaderSize - 1];
            const size_t bodyOffset   = secondPage + kPageHeaderSize + segmentCount;
            const size_t thirdPage    = bodyOffset + computeBodySize( source, secondPage );

            sw::vector<uint8> body;
            sw::ByteWriter    bodyWriter( body );
            bodyWriter.writeBytes( reinterpret_cast<const uint8*>( "\x03vorbis" ), 7 );
            bodyWriter.writeUint32( 0 ); // 공급자 글 길이
            bodyWriter.writeUint32( 1 ); // 주석 수
            bodyWriter.writeByteVector( sw::vector<uint8>( commentSize, static_cast<uint8>( 'A' ) ) );
            bodyWriter.writeUint8( 1 ); // 끝 비트

            sw::vector<uint8> lacingList( body.size() / kFullLacing, kFullLacing );
            lacingList.push_back( static_cast<uint8>( body.size() % kFullLacing ) );

            // 원본 둘째 페이지에서 주석 패킷을 건너뛰고 나머지(설정 패킷)를 그대로 잇는다.
            size_t segmentIndex = 0;
            size_t setupOffset  = bodyOffset;
            uint8  lacing       = kFullLacing;
            while ( segmentIndex < segmentCount && lacing == kFullLacing )
            {
                lacing = source[secondPage + kPageHeaderSize + segmentIndex];
                setupOffset += lacing;
                ++segmentIndex;
            }
            for ( ; segmentIndex < segmentCount; ++segmentIndex )
            {
                lacingList.push_back( source[secondPage + kPageHeaderSize + segmentIndex] );
            }
            bodyWriter.writeBytes( source.data() + setupOffset, thirdPage - setupOffset );

            sw::vector<uint8> result;
            sw::ByteWriter    writer( result );
            writer.writeBytes( source.data(), secondPage );
            uint32 pageSequence  = 1;
            size_t writtenBytes  = 0;
            bool   bContinuation = false;
            for ( size_t firstSegment = 0; firstSegment < lacingList.size(); firstSegment += kMaxSegmentCount )
            {
                const size_t pageSegmentCount = sw::MathUtil::min( kMaxSegmentCount, lacingList.size() - firstSegment );
                size_t       pageBytes        = 0;
                bool         bPacketEnds      = false;
                for ( size_t index = 0; index < pageSegmentCount; ++index )
                {
                    pageBytes += lacingList[firstSegment + index];
                    bPacketEnds = bPacketEnds || lacingList[firstSegment + index] != kFullLacing;
                }
                writer.writeBytes( reinterpret_cast<const uint8*>( "OggS" ), 4 );
                writer.writeUint8( 0 );
                writer.writeUint8( bContinuation ? 1 : 0 );
                writer.writeUint64( bPacketEnds ? 0 : ~uint64{ 0 } ); // 끝나는 패킷이 없는 페이지의 granule 은 -1 이다(RFC 3533)
                writer.writeBytes( source.data() + 14, 4 );           // 스트림 번호
                writer.writeUint32( pageSequence );
                writer.writeUint32( 0 ); // CRC
                writer.writeUint8( static_cast<uint8>( pageSegmentCount ) );
                writer.writeBytes( lacingList.data() + firstSegment, pageSegmentCount );
                writer.writeBytes( body.data() + writtenBytes, pageBytes );
                writtenBytes += pageBytes;
                bContinuation = lacingList[firstSegment + pageSegmentCount - 1] == kFullLacing;
                ++pageSequence;
            }
            writer.writeBytes( source.data() + thirdPage, source.size() - thirdPage );
            return result;
        }
    };
} // namespace

// AudioVorbisTest — 저장소의 실제 .ogg 를 디코더가 끝까지 푸는지(nogpu).
// 약어 일괄 변경이 Ogg 페이지 매직 "OggS" 를 "OGGS" 로 바꿔 모든 .ogg 가 디코드에 실패했다(1dafbae0c9) — 형식 매직은 바깥 규격이라 이름 규칙의 대상이 아니다.

/**
 * @brief [AudioVorbisTest] 실제 Vorbis 파일을 풀면 채널 · 표본율 · PCM 바이트가 있다
 */
SW_TEST_CASE( AudioVorbisTest, DecodesARealOggFile )
{
    sw::vector<uint8> bytes;
    SW_REQUIRE_TRUE( OGGTestFile::read( "Content/common/resource/sounds/kenney/impact_sounds/footstep/footstep_concrete_000.ogg", bytes ) );
    SW_REQUIRE_TRUE( bytes.size() > 4 );

    sw::AudioPCM pcm;
    SW_REQUIRE_TRUE( sw::AudioVorbisDecoder::decode( bytes.data(), bytes.size(), pcm ) );
    SW_EXPECT_TRUE( pcm._channelCount > 0 );
    SW_EXPECT_TRUE( pcm._sampleRate > 0 );
    SW_EXPECT_TRUE( pcm._dataBytes.empty() == false );
}

/**
 * @brief [AudioVorbisTest] 주석이 한 페이지(65,025 바이트)를 넘는 Ogg 도 열리고 소리는 원본과 같다
 * @details 앨범 표지가 든 음악 파일의 모양이다. stb_vorbis 1.25 는 granule 이 -1 인 가운데 페이지를 VORBIS_invalid_granule_pos 로 거절했다(ThirdParty/stb 포트의 패치가 고친다).
 */
SW_TEST_CASE( AudioVorbisTest, OpensACommentLargerThanOnePage )
{
    sw::vector<uint8> source;
    SW_REQUIRE_TRUE( OGGTestFile::read( "Content/common/resource/sounds/kenney/impact_sounds/footstep/footstep_concrete_000.ogg", source ) );
    sw::AudioPCM expected;
    SW_REQUIRE_TRUE( sw::AudioVorbisDecoder::decode( source.data(), source.size(), expected ) );

    const sw::vector<uint8> bytes = OGGTestFile::makeWithComment( source, 100000 );
    sw::AudioPCM            pcm;
    SW_REQUIRE_TRUE( sw::AudioVorbisDecoder::decode( bytes.data(), bytes.size(), pcm ) );
    SW_EXPECT_TRUE( pcm._dataBytes == expected._dataBytes );

    sw::AudioStreamInfo info;
    SW_REQUIRE_TRUE( sw::AudioVorbisDecoder::openStream( bytes.data(), bytes.size(), info, nullptr ) != nullptr );
    SW_EXPECT_EQUAL( static_cast<size_t>( info._frameCount ) * expected.getBlockAlign(), expected._dataBytes.size() );
}

/**
 * @brief [AudioVorbisTest] 쓰는 항목이 0 인 sparse 코드북이 든 195 바이트 Ogg 는 죽지 않고 거절한다
 * @details 상류 이슈 nothings/stb 2073 의 입력이다. 주석 헤더는 정상이라 입구의 검사를 지나 stb_vorbis 까지 닿고, 패치 전에는 첫 프레임을 풀다 NULL 을 읽어 프로세스가 죽었다.
 */
SW_TEST_CASE( AudioVorbisTest, RejectsAnEmptySparseCodebook )
{
    sw::vector<uint8> bytes;
    SW_REQUIRE_TRUE( OGGTestFile::read( "Test/Unit/Engine/Audio/Asset/Snapshots/AudioVorbisTest.RejectsAnEmptySparseCodebook.ogg", bytes ) );
    SW_REQUIRE_EQUAL( bytes.size(), size_t{ 195 } );

    sw::AudioPCM pcm;
    SW_EXPECT_FALSE( sw::AudioVorbisDecoder::decode( bytes.data(), bytes.size(), pcm ) );
    sw::AudioStreamInfo info;
    SW_EXPECT_TRUE( sw::AudioVorbisDecoder::openStream( bytes.data(), bytes.size(), info, nullptr ) == nullptr );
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
