// `.animclip` · 원시 코덱 바이트는 신뢰 경계다 — 어느 길이로 잘려도 · 어느 개수를 꾸며도 · NaN 을 넣어도 거절하고 반쯤 읽은 클립을 남기지 않는다(nogpu).
#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Codec/RawAnimationCodec.h"
#include "Engine/Animation/Skeletal/Pose.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/TestPlayable.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestAnimationClipBytes )

using namespace sw;

namespace
{
    /** @struct AnimationClipTestAccess @brief `AnimationClip` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AnimationClipTestAccess
    {
        static constexpr const utf8* kListTrackNameField = "_listTrackName";

        static const vector<hashed_string>& getTrackNames( const AnimationClip& self ) { return test::ReflectedFieldRead::readReference<vector<hashed_string>>( self, kListTrackNameField ); }
    };

    struct XTestUtil
    {
        // 머리 뒤의 칸 자리는 `makeClipBytes` 가 알려 준다.
        struct ClipOffsets
        {
            size_t _duration{ 0 };
            size_t _trackCount{ 0 };
            size_t _firstTrackNameLength{ 0 };
            size_t _codecByteSize{ 0 };
            size_t _codecTrackCount{ 0 }; ///< 원시 코덱 블롭 머리의 트랙 수
            size_t _notifyCount{ 0 };
            size_t _curveCount{ 0 };
            size_t _keyCount{ 0 };
            size_t _keyValue{ 0 };
        };

        /** @brief 원시 코덱 표본 하나의 트랙 하나 크기입니다(float 10 개). */
        static constexpr size_t kRawTransformSize = 40;

        /** @brief 트랙 둘 · 원시 코덱 블롭(표본 하나, 트랙 둘) · 알림 하나 · 곡선 하나(키 하나)인 클립의 바이트를 손으로 씁니다(형식은 `AnimationClip::makeBytes` 와 같다). */
        static vector<uint8> makeClipBytes( ClipOffsets* pOutOffsets = nullptr )
        {
            ClipOffsets   offsets{};
            vector<uint8> bytes;
            ByteWriter    writer{ bytes };
            const uint8   arrMagic[4] = { 'S', 'W', 'A', 'C' };
            writer.writeBytes( arrMagic, sizeof( arrMagic ) );
            writer.writeUint32( AnimationClip::kVersion );
            writer.writeUint32( 1u ); // 반복
            offsets._duration = writer.getByteCount();
            writer.writeFloat32( 2.0f );
            writer.writeString( "Clip" );
            offsets._trackCount = writer.getByteCount();
            writer.writeUint32( 2u );
            offsets._firstTrackNameLength = writer.getByteCount();
            writer.writeString( "Hip" );
            writer.writeString( "Head" );
            writer.writeUint32( static_cast<uint32>( -1 ) ); // 루트 모션 없음
            writer.writeUint32( 0u );                        // 코덱 번호(원시)
            offsets._codecByteSize       = writer.getByteCount();
            const vector<uint8> rawBytes = makeRawBytes( 1, 30.0f, 2, 2 * kRawTransformSize );
            writer.writeUint32( static_cast<uint32>( rawBytes.size() ) );
            offsets._codecTrackCount = writer.getByteCount() + sizeof( uint32 ) * 2;
            writer.writeBytes( rawBytes.data(), rawBytes.size() );
            offsets._notifyCount = writer.getByteCount();
            writer.writeUint32( 1u );
            writer.writeString( "Step" );
            writer.writeFloat32( 0.5f );
            writer.writeFloat32( 0.0f );
            offsets._curveCount = writer.getByteCount();
            writer.writeUint32( 1u );
            writer.writeString( "Weight" );
            offsets._keyCount = writer.getByteCount();
            writer.writeUint32( 1u );
            writer.writeFloat32( 0.25f );
            offsets._keyValue = writer.getByteCount();
            writer.writeFloat32( 0.75f );
            if ( pOutOffsets != nullptr )
                *pOutOffsets = offsets;
            return bytes;
        }

        static void patch( vector<uint8>& inoutBytes, size_t offset, uint32 value ) { Memory::copy( inoutBytes.data() + offset, &value, sizeof( value ) ); }

        static void expectClipRefused( const vector<uint8>& bytes )
        {
            AnimationClip clip;
            SW_EXPECT_FALSE( clip.readFromBytes( bytes.data(), bytes.size(), "forged" ) );
            SW_EXPECT_EQUAL( 0u, clip.getTrackCount() );
            SW_EXPECT_TRUE( clip.getCurves().empty() );
        }

        /** @brief 샘플 수 · 샘플율 · 트랙 수 머리와 @p bodySize 바이트의 본문입니다. */
        static vector<uint8> makeRawBytes( uint32 sampleCount, float32 sampleRate, uint32 trackCount, size_t bodySize )
        {
            vector<uint8> bytes;
            ByteWriter    writer{ bytes };
            writer.writeUint32( sampleCount );
            writer.writeFloat32( sampleRate );
            writer.writeUint32( trackCount );
            bytes.resize( bytes.size() + bodySize, 0 );
            return bytes;
        }
    };
} // namespace

/** @brief [AnimationClipBytesTest] 손으로 쓴 바이트가 칸마다 읽힌다 — 아래 거절 테스트의 기준이 정말 올바른 파일이다 */
SW_TEST_CASE( AnimationClipBytesTest, WellFormedBytesRead )
{
    const vector<uint8> bytes = XTestUtil::makeClipBytes();
    AnimationClip       clip;
    SW_REQUIRE_TRUE( clip.readFromBytes( bytes.data(), bytes.size(), "good" ) );
    SW_EXPECT_TRUE( clip.getDuration() == Duration::fromSeconds( 2 ) );
    SW_EXPECT_TRUE( clip.getName() == hashed_string( "Clip" ) );
    SW_REQUIRE_EQUAL( 2u, clip.getTrackCount() );
    SW_EXPECT_TRUE( AnimationClipTestAccess::getTrackNames( clip )[1] == hashed_string( "Head" ) );
    SW_EXPECT_EQUAL( -1, clip.getRootMotionTrack() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, clip.getCurves().size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, clip.getCurves()[0]._listKey.size() );
    SW_EXPECT_NEAR( 0.75f, clip.getCurves()[0]._listKey[0]._value, 0.0f );
}

/** @brief [AnimationClipBytesTest] 진 다시 읽기는 앞서 읽은 클립을 그대로 둔다(새 값에 읽고 성공할 때만 옮긴다) */
SW_TEST_CASE( AnimationClipBytesTest, FailedReadKeepsThePreviousClip )
{
    SW_EXPECT_LOG( "AnimationClip.AnimationClipMalformed" );
    const vector<uint8> bytes = XTestUtil::makeClipBytes();
    AnimationClip       clip;
    SW_REQUIRE_TRUE( clip.readFromBytes( bytes.data(), bytes.size(), "good" ) );

    vector<uint8> longer = bytes;
    longer.push_back( 0 );
    SW_EXPECT_FALSE( clip.readFromBytes( longer.data(), longer.size(), "forged" ) );
    SW_EXPECT_TRUE( clip.getName() == hashed_string( "Clip" ) );
    SW_EXPECT_EQUAL( 2u, clip.getTrackCount() );
    SW_EXPECT_EQUAL( size_t{ 1 }, clip.getCurves().size() );
    SW_EXPECT_TRUE( clip.getDuration() == Duration::fromSeconds( 2 ) );
}

/** @brief [AnimationClipBytesTest] 어느 길이로 잘려도 거절하고 반쯤 읽은 클립을 남기지 않는다 */
SW_TEST_CASE( AnimationClipBytesTest, EveryTruncatedLengthIsRefused )
{
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_LOG( "AnimationClip.AnimationClipMalformed" );
    const vector<uint8> bytes = XTestUtil::makeClipBytes();
    for ( size_t length = 0; length < bytes.size(); ++length )
    {
        AnimationClip clip;
        SW_EXPECT_FALSE( clip.readFromBytes( bytes.data(), length, "truncated" ) );
        SW_EXPECT_EQUAL( 0u, clip.getTrackCount() );
    }
}

/** @brief [AnimationClipBytesTest] 꾸민 개수 · 길이는 할당 전에, NaN 은 칸에서 거절한다. 남는 바이트도 틀린 파일이다 */
SW_TEST_CASE( AnimationClipBytesTest, CraftedCountsAndNonFiniteValuesAreRefused )
{
    SW_EXPECT_LOG( "AnimationClip.AnimationClipMalformed" );
    XTestUtil::ClipOffsets offsets{};
    const vector<uint8>    bytes = XTestUtil::makeClipBytes( &offsets );

    for ( const size_t offset : { offsets._trackCount, offsets._firstTrackNameLength, offsets._codecByteSize, offsets._notifyCount, offsets._curveCount, offsets._keyCount } )
    {
        vector<uint8> crafted = bytes;
        XTestUtil::patch( crafted, offset, 0xFFFFFFFFu );
        XTestUtil::expectClipRefused( crafted );
    }
    for ( const size_t offset : { offsets._duration, offsets._keyValue } )
    {
        vector<uint8> crafted = bytes;
        XTestUtil::patch( crafted, offset, 0x7FC00000u );
        XTestUtil::expectClipRefused( crafted );
    }
    vector<uint8> longer = bytes;
    longer.push_back( 0 );
    XTestUtil::expectClipRefused( longer );
}

/** @brief [AnimationClipBytesTest] 커브 키 시각이 내림차순이면 거절한다 — 커브 평가는 오름차순을 믿는다 */
SW_TEST_CASE( AnimationClipBytesTest, UnsortedCurveKeyTimesAreRefused )
{
    SW_EXPECT_LOG( "AnimationClip.AnimationClipMalformed" );
    const vector<uint8> good = XTestUtil::makeClipBytes();
    AnimationClip       source;
    SW_REQUIRE_TRUE( source.readFromBytes( good.data(), good.size(), "good" ) );
    AnimationClipCurve curve;
    curve._name    = hashed_string( "Unsorted" );
    curve._listKey = {
        AnimationClipCurve::Key{0.5f, 0.0f},
        AnimationClipCurve::Key{1.0f, 1.0f}
    };
    AnimationClip sorted;
    SW_REQUIRE_TRUE( sorted.readFromBytes( good.data(), good.size(), "good" ) );
    sorted.addCurve( curve );
    vector<uint8> bytes;
    sorted.makeBytes( bytes );
    AnimationClip accepted;
    SW_REQUIRE_TRUE( accepted.readFromBytes( bytes.data(), bytes.size(), "sorted" ) ); // 대조: 오름차순은 받는다
    curve._listKey = {
        AnimationClipCurve::Key{1.0f, 0.0f},
        AnimationClipCurve::Key{0.5f, 1.0f}
    };
    source.addCurve( curve );
    vector<uint8> unsortedBytes;
    source.makeBytes( unsortedBytes );
    XTestUtil::expectClipRefused( unsortedBytes );
}

/** @brief [AnimationClipBytesTest] 블롭의 트랙 수가 트랙 이름 수와 다르면 거절한다 — 본 LOD 마스크는 이름 수 길이라 코덱이 그 밖을 읽는다 */
SW_TEST_CASE( AnimationClipBytesTest, CodecTrackCountMustMatchTrackNames )
{
    SW_EXPECT_LOG( "AnimationClip.AnimationClipMalformed" );
    XTestUtil::ClipOffsets offsets{};
    vector<uint8>          crafted = XTestUtil::makeClipBytes( &offsets );
    // 표본 둘 × 트랙 하나는 표본 하나 × 트랙 둘과 본문 크기가 같다 — 원시 코덱 혼자서는 맞는 블롭이다.
    XTestUtil::patch( crafted, offsets._codecTrackCount - sizeof( uint32 ) * 2, 2u );
    XTestUtil::patch( crafted, offsets._codecTrackCount, 1u );
    XTestUtil::expectClipRefused( crafted );
}

/** @brief [AnimationClipBytesTest] ACL 블롭은 읽을 때 해시까지 검사한다 — 본문 한 바이트를 바꾼 블롭은 ACL 압축 해제로 들어가지 않는다 */
SW_TEST_CASE( AnimationClipBytesTest, CorruptedACLBlobIsRefused )
{
    SW_EXPECT_LOG( "AnimationClip.AnimationClipMalformed" );
    const IAnimationCodec* pCodec = IAnimationCodec::getEntries().findByName( "acl" );
    SW_REQUIRE_TRUE( pCodec != nullptr );
    AnimationClip source;
    SW_REQUIRE_TRUE( source.compressFrom( test::PlayableTestUtil::makeChainRawClip( test::PlayableTestUtil::makeChainSkeleton( 2u ), 31u, 30.0f, 0.5f ), *pCodec, AnimationCodecSettings{}, nullptr ) );
    vector<uint8> bytes;
    source.makeBytes( bytes );
    AnimationClip good;
    SW_REQUIRE_TRUE( good.readFromBytes( bytes.data(), bytes.size(), "good" ) );

    // 블롭은 파일 가운데에 있다(뒤로는 빈 알림 · 커브 개수 8 바이트뿐이다). 블롭 끝 가까운 본문 바이트를 바꾼다.
    vector<uint8> corrupted = bytes;
    corrupted[corrupted.size() - sizeof( uint32 ) * 2 - 1] ^= 0x5Au;
    XTestUtil::expectClipRefused( corrupted );
}

/** @brief [RawAnimationCodecBytesTest] 샘플 수 × 트랙 수 × 40 이 넘쳐 길이가 맞아 보이는 머리와 NaN 샘플율은 표본을 읽기 전에 거절한다 */
SW_TEST_CASE( RawAnimationCodecBytesTest, WrappedLengthAndNonFiniteRateAreRefused )
{
    const RawAnimationCodec codec; // 상태 없는 코덱이라 그 자리에서 만든다
    Pose                    pose;

    vector<uint8> good = XTestUtil::makeRawBytes( 1, 30.0f, 1, 40 );
    // 표본 하나: 이동 3 · 회전 4 · 크기 3. 회전 w 와 크기는 1 이다.
    for ( const size_t offset : { size_t{ 36 }, size_t{ 40 }, size_t{ 44 }, size_t{ 48 } } )
    {
        XTestUtil::patch( good, offset, 0x3F800000u );
    }
    SW_EXPECT_TRUE( codec.decompressPose( good.data(), good.size(), 0.0f, pose, nullptr ) );

    // 2^31 × 2^31 × 40 = 2^64 × 10 → 그대로 곱하면 0 이라 머리만 있는 바이트가 맞아 보이고 표본 자리가 버퍼 밖이 된다.
    const vector<uint8> wrapped = XTestUtil::makeRawBytes( 0x80000000u, 30.0f, 0x80000000u, 0 );
    SW_EXPECT_FALSE( codec.decompressPose( wrapped.data(), wrapped.size(), 0.0f, pose, nullptr ) );

    const vector<uint8> mismatched = XTestUtil::makeRawBytes( 2, 30.0f, 1, 40 );
    SW_EXPECT_FALSE( codec.decompressPose( mismatched.data(), mismatched.size(), 0.0f, pose, nullptr ) );

    vector<uint8> nanRate = good;
    XTestUtil::patch( nanRate, sizeof( uint32 ), 0x7FC00000u );
    SW_EXPECT_FALSE( codec.decompressPose( nanRate.data(), nanRate.size(), 0.0f, pose, nullptr ) );
}

SW_TEST_FILE_END()
