/**
 * @file LiveLinkDevCommands.cpp
 * @brief 얼굴 추적 기기(Live Link Face 앱) 대신 패킷을 보내는 개발 명령 `livelink.send` 입니다. 받는 쪽은 실제 기기와 같은 소켓 · 파서를 지난다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Animation/Component/LiveLinkFaceComponent.h"
#include "Engine/Animation/Facial/LiveLinkFaceLayout.h"
#include "Engine/Data/Content/AssetID.h"

#include "Foundation/Network/Transport/Datagram/UDPNetTransport.h"

namespace sw
{
    namespace
    {
        struct LiveLinkDevCommandsInternal
        {
            /** @brief `livelink.send <object> <channel> <value>` — 채널 하나만 값을 갖고 나머지는 0 인 패킷 하나를 그 오브젝트가 실제로 연 포트로 보냅니다(씬이 포트를 0 으로 두면 운영체제가 고른다). */
            static DevCommandResult runSend( const vector<string>& listArgument )
            {
                float32 value = 0.0f;
                if ( StringUtil::parseFloat( listArgument[2], value ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<LiveLinkFaceComponent*> receiver = AutomationTarget::findComponentInActiveScene<LiveLinkFaceComponent>( listArgument[0] );
                if ( receiver.has_value() == false )
                    return DevCommandFailure::make( receiver.error() );
                const uint16 port = ( *receiver )->getBoundPort();
                if ( port == 0 )
                    return DevCommandFailure::makeFormat( "livelink.send: '%#' 가 연 포트가 없다(시작 전이거나 열기에 실패했다 - 로그 참고)", listArgument[0] );
                LiveLinkFaceLayout layout;
                if ( layout.loadFromAsset( AssetID{ "engine/animation/live_link_face.xml" } ) == false )
                    return DevCommandFailure::make( "livelink.send: the packet layout could not be read (see the log)" );
                const optional<uint32> channel = VectorUtil::findIndex<uint32>( layout._listChannel, hashed_string( listArgument[1] ) );
                if ( channel.has_value() == false )
                    return DevCommandFailure::makeFormat( "livelink.send: the packet layout has no channel '%#'", listArgument[1] );
                LiveLinkFaceFrame frame;
                frame._deviceID    = "livelink.send";
                frame._subjectName = "Scenario";
                frame._listValue.assign( layout._listChannel.size(), 0.0f );
                frame._listValue[*channel] = value;
                vector<uint8> listByte;
                LiveLinkFaceFrame::write( frame, static_cast<uint8>( layout._packetVersion ), listByte );
                UDPNetTransport transport;
                const bool      bSent = transport.open( 0, true ) && transport.send( NetAddress::makeLoopback( port ), listByte.data(), static_cast<int32>( listByte.size() ) );
                transport.close();
                return DevCommandReply::okOrFailureFormat( bSent, "livelink.send %#: %#", listArgument[1], bSent ? "sent" : "the socket refused the packet" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( LiveLinkSend, "livelink.send", "livelink.send <object> <channel> <value>", "Send one Live Link Face packet with a single non-zero channel to the UDP port the object opened (a stand-in for the phone app)",
                    &LiveLinkDevCommandsInternal::runSend );
} // namespace sw
