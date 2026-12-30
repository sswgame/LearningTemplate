#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Facial/LiveLinkFaceLayout.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLiveLinkFaceLayout )

using namespace sw;

namespace
{
    struct LiveLinkFaceTestUtil
    {
        static constexpr uint8 kVersion = 6;

        static LiveLinkFaceLayout makeLayout()
        {
            LiveLinkFaceLayout layout{};
            layout._packetVersion = kVersion;
            layout._listChannel   = { hashed_string{ "JawOpen" }, hashed_string{ "MouthSmileLeft" }, hashed_string{ "MouthSmileRight" } };
            return layout;
        }

        static LiveLinkFaceFrame makeFrame()
        {
            LiveLinkFaceFrame frame{};
            frame._deviceID    = "iPhone";
            frame._subjectName = "Actor";
            frame._frameNumber = 42;
            frame._listValue   = { 0.25f, 0.5f, 1.0f };
            return frame;
        }

        static vector<uint8> makeBytes( const LiveLinkFaceFrame& frame, uint8 version = kVersion )
        {
            vector<uint8> listByte;
            LiveLinkFaceFrame::write( frame, version, listByte );
            return listByte;
        }
    };
    using Util = LiveLinkFaceTestUtil;
} // namespace

/** @brief [LiveLinkFaceTest] 쓴 패킷을 그대로 읽는다 — 빅 엔디언 값과 문자열 포함 */
SW_TEST_CASE( LiveLinkFaceTest, PacketRoundTrip )
{
    const vector<uint8>               listByte = Util::makeBytes( Util::makeFrame() );
    const expected<LiveLinkFaceFrame> parsed   = LiveLinkFaceFrame::parse( listByte.data(), listByte.size(), Util::makeLayout() );
    SW_REQUIRE_TRUE( parsed.has_value() );
    const LiveLinkFaceFrame& frame = *parsed;
    SW_EXPECT_TRUE( frame._deviceID == "iPhone" );
    SW_EXPECT_TRUE( frame._subjectName == "Actor" );
    SW_EXPECT_EQUAL( 42, frame._frameNumber );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( frame._listValue.size() ) );
    SW_EXPECT_NEAR( 0.5f, frame._listValue[1], 0.0001f );
}

/** @brief [LiveLinkFaceTest] 값의 바이트 순서는 빅 엔디언이다 — 장치가 보내는 형식과 맞춘 값으로 고정한다 */
SW_TEST_CASE( LiveLinkFaceTest, ValuesAreBigEndian )
{
    LiveLinkFaceFrame frame      = Util::makeFrame();
    frame._listValue             = { 0.0f, 0.0f, 1.0f }; // 1.0f = 0x3F800000
    const vector<uint8> listByte = Util::makeBytes( frame );
    SW_REQUIRE_TRUE( listByte.size() >= 4u );
    SW_EXPECT_EQUAL( 0x3Fu, static_cast<uint32>( listByte[listByte.size() - 4] ) );
    SW_EXPECT_EQUAL( 0x80u, static_cast<uint32>( listByte[listByte.size() - 3] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( listByte[listByte.size() - 1] ) );
}

/** @brief [LiveLinkFaceTest] 다른 판의 패킷은 채널 순서가 다를 수 있어 오류다 */
SW_TEST_CASE( LiveLinkFaceTest, OtherVersionIsRejected )
{
    const vector<uint8> listByte = Util::makeBytes( Util::makeFrame(), Util::kVersion + 1 );
    SW_EXPECT_FALSE( LiveLinkFaceFrame::parse( listByte.data(), listByte.size(), Util::makeLayout() ).has_value() );
}

/** @brief [LiveLinkFaceTest] 채널 수가 배치 표와 다르면 오류이고, 푼 앞부분을 남기지 않는다 */
SW_TEST_CASE( LiveLinkFaceTest, ChannelCountMismatchLeavesNoPartialFrame )
{
    LiveLinkFaceFrame source  = Util::makeFrame();
    source._listValue         = { 0.25f, 0.5f };
    const vector<uint8> bytes = Util::makeBytes( source );
    SW_EXPECT_FALSE( LiveLinkFaceFrame::parse( bytes.data(), bytes.size(), Util::makeLayout() ).has_value() );
}

/** @brief [LiveLinkFaceTest] 망에서 온 값이다 — 어느 자리에서 잘려도 범위 밖을 읽지 않고 오류다 */
SW_TEST_CASE( LiveLinkFaceTest, EveryTruncationIsRejected )
{
    const vector<uint8>      listByte = Util::makeBytes( Util::makeFrame() );
    const LiveLinkFaceLayout layout   = Util::makeLayout();
    for ( size_t size = 0; size < listByte.size(); ++size )
    {
        SW_EXPECT_FALSE( LiveLinkFaceFrame::parse( listByte.data(), size, layout ).has_value() );
    }
}

/** @brief [LiveLinkFaceTest] 마지막 채널 뒤에 남는 바이트가 있으면 형식이 어긋난 것이다 */
SW_TEST_CASE( LiveLinkFaceTest, TrailingBytesAreRejected )
{
    vector<uint8> listByte = Util::makeBytes( Util::makeFrame() );
    listByte.push_back( 0 );
    SW_EXPECT_FALSE( LiveLinkFaceFrame::parse( listByte.data(), listByte.size(), Util::makeLayout() ).has_value() );
}

/** @brief [LiveLinkFaceTest] 문자열 길이가 음수(UTF-16)거나 패킷보다 길면 오류다 */
SW_TEST_CASE( LiveLinkFaceTest, BadStringLengthIsRejected )
{
    const LiveLinkFaceLayout layout = Util::makeLayout();
    for ( const uint8 firstLengthByte : { static_cast<uint8>( 0xFF ), static_cast<uint8>( 0x7F ) } )
    {
        vector<uint8> listByte = Util::makeBytes( Util::makeFrame() );
        listByte[1]            = firstLengthByte; // 판 번호 뒤 장치 id 의 길이 맨 앞 바이트
        SW_EXPECT_FALSE( LiveLinkFaceFrame::parse( listByte.data(), listByte.size(), layout ).has_value() );
    }
}

/** @brief [LiveLinkFaceTest] 망에서 온 채널 값은 -1..2 로 자르고, 유한하지 않으면 패킷을 버린다 */
SW_TEST_CASE( LiveLinkFaceTest, ChannelValuesAreClampedAndFinite )
{
    LiveLinkFaceFrame frame = Util::makeFrame();
    frame._listValue        = { -5.0f, 5.0f, 0.5f };
    vector<uint8>                     listByte = Util::makeBytes( frame );
    const expected<LiveLinkFaceFrame> clamped  = LiveLinkFaceFrame::parse( listByte.data(), listByte.size(), Util::makeLayout() );
    SW_REQUIRE_TRUE( clamped.has_value() );
    SW_EXPECT_NEAR( -1.0f, clamped->_listValue[0], 0.0001f );
    SW_EXPECT_NEAR( 2.0f, clamped->_listValue[1], 0.0001f );

    // 마지막 값을 NaN(0x7FC00000)으로 바꾼다
    listByte[listByte.size() - 4] = 0x7F;
    listByte[listByte.size() - 3] = 0xC0;
    listByte[listByte.size() - 2] = 0;
    listByte[listByte.size() - 1] = 0;
    SW_EXPECT_FALSE( LiveLinkFaceFrame::parse( listByte.data(), listByte.size(), Util::makeLayout() ).has_value() );
}

/** @brief [LiveLinkFaceTest] 널 포인터는 오류다 */
SW_TEST_CASE( LiveLinkFaceTest, NullDataIsRejected )
{
    SW_EXPECT_FALSE( LiveLinkFaceFrame::parse( nullptr, 0, Util::makeLayout() ).has_value() );
}

/** @brief [LiveLinkFaceTest] 표정은 연결된 채널의 값 x 배율 합이다. 받은 패킷이 없으면 어떤 채널도 내지 않는다 */
SW_TEST_CASE( LiveLinkFaceTest, SourceSumsScaledChannels )
{
    const LiveLinkFaceLayout layout = Util::makeLayout();
    LiveLinkFaceMapping      mapping{};
    LiveLinkFaceExpression   smile{};
    smile._expression  = hashed_string{ "Smile" };
    smile._listChannel = {
        LiveLinkFaceChannelWeight{ hashed_string{ "MouthSmileLeft" }, 0.5f},
        LiveLinkFaceChannelWeight{hashed_string{ "MouthSmileRight" }, 0.5f}
    };
    mapping._listExpression.push_back( smile );

    LiveLinkFaceSource source{};
    source.initialize( layout, mapping );
    SW_EXPECT_FALSE( source.hasFrame() );
    const optional<uint32> smileInput = source.findInputIndex( hashed_string{ "Smile" } );
    SW_EXPECT_TRUE( smileInput.has_value() );
    SW_EXPECT_FALSE( source.findInputIndex( hashed_string{ "Frown" } ).has_value() );

    source.applyFrame( Util::makeFrame() );
    SW_EXPECT_TRUE( source.hasFrame() );
    SW_EXPECT_NEAR( 0.75f, source.getInputValue( *smileInput ), 0.0001f );

    // 값 수가 배치 표와 다른 프레임은 무시한다 — 앞 값이 남는다
    LiveLinkFaceFrame shortFrame{};
    shortFrame._listValue = { 1.0f };
    source.applyFrame( shortFrame );
    SW_EXPECT_NEAR( 0.75f, source.getInputValue( *smileInput ), 0.0001f );

    // 끊기면 프레임을 버린다 — 다음 프레임이 오면 다시 낸다
    source.clearFrame();
    SW_EXPECT_FALSE( source.hasFrame() );
    source.applyFrame( Util::makeFrame() );
    SW_EXPECT_TRUE( source.hasFrame() );

    // 다시 초기화하면 세대가 올라 입력 번호를 캐시한 쪽이 다시 짓는다
    const uint32 generation = source.getGeneration();
    source.initialize( layout, mapping );
    SW_EXPECT_TRUE( source.getGeneration() != generation );
}

/** @brief [LiveLinkFaceTest] 배치 표는 빈 이름 · 겹친 이름 · 빈 목록을 받지 않는다 */
SW_TEST_CASE( LiveLinkFaceTest, LayoutRejectsBadChannels )
{
    SW_EXPECT_LOG( "LiveLinkFace.LiveLinkFaceLayout" );
    SW_EXPECT_LOG( "LiveLinkFace.LiveLinkFaceLayout2" );
    LiveLinkFaceLayout layout{};
    SW_EXPECT_TRUE( layout.loadFromDetachedText( "<LiveLinkFaceLayout _packetVersion=\"6\"><_listChannel><item>A</item><item>B</item></_listChannel></LiveLinkFaceLayout>", "good" ) );
    SW_EXPECT_EQUAL( 6, layout._packetVersion );
    const vector<hashed_string> listGoodChannel{ hashed_string{ "A" }, hashed_string{ "B" } };
    SW_EXPECT_TRUE( layout._listChannel == listGoodChannel );

    SW_EXPECT_FALSE( layout.loadFromDetachedText( "<LiveLinkFaceLayout _packetVersion=\"6\"><_listChannel><item>A</item><item>A</item></_listChannel></LiveLinkFaceLayout>", "duplicate" ) );
    SW_EXPECT_TRUE( layout._listChannel == listGoodChannel ); // 진 다시 읽기는 앞 표를 지킨다
    SW_EXPECT_FALSE( layout.loadFromDetachedText( "<LiveLinkFaceLayout _packetVersion=\"6\"/>", "empty" ) );
}

/** @brief [LiveLinkFaceTest] 연결 표는 배치 표를 적어야 한다 — 기본 표로 물러서지 않는다 */
SW_TEST_CASE( LiveLinkFaceTest, MappingNeedsLayoutPath )
{
    SW_EXPECT_LOG( "LiveLinkFace.LiveLinkFaceMapping" );
    LiveLinkFaceMapping mapping{};
    SW_EXPECT_FALSE( mapping.loadFromDetachedText( "<LiveLinkFaceMapping/>", "no layout" ) );
    SW_EXPECT_TRUE( mapping.getLayout()._listChannel.empty() );
}

/** @brief [LiveLinkFaceTest] 연결 표는 읽을 때 적은 배치 표를 쥐고, 배치 표에 없는 채널을 적으면 읽지 않는다 */
SW_TEST_CASE( LiveLinkFaceTest, MappingHoldsItsLayout )
{
    const auto makeMapping = []( string_view channel )
    {
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "<LiveLinkFaceMapping _layoutPath=\"engine/animation/live_link_face.xml\"><_listExpression><LiveLinkFaceExpression _expression=\"Smile\"><_listChannel>"
                           "<LiveLinkFaceChannelWeight _channel=\"%#\"/></_listChannel></LiveLinkFaceExpression></_listExpression></LiveLinkFaceMapping>",
                           channel );
        return text.toString();
    };
    LiveLinkFaceMapping mapping{};
    SW_REQUIRE_TRUE( mapping.loadFromDetachedText( makeMapping( "JawOpen" ), "known channel" ) );
    SW_EXPECT_TRUE( VectorUtil::contains( mapping.getLayout()._listChannel, hashed_string{ "JawOpen" } ) );

    SW_EXPECT_LOG( "LiveLinkFace.LiveLinkFaceMapping3" );
    SW_EXPECT_FALSE( mapping.loadFromDetachedText( makeMapping( "NoSuchChannel" ), "unknown channel" ) );
    SW_EXPECT_TRUE( VectorUtil::contains( mapping.getLayout()._listChannel, hashed_string{ "JawOpen" } ) ); // 진 다시 읽기는 앞 연결 표와 배치 표를 지킨다
}

SW_TEST_FILE_END()
