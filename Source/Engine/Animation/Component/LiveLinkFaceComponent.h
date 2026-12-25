/**
 * @file LiveLinkFaceComponent.h
 * @brief 얼굴 추적 입력 — Live Link Face(ARKit) 앱의 UDP 패킷을 받아 표정 값으로 옮깁니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/Facial/LiveLinkFaceLayout.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/UDPNetTransport.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class LiveLinkFaceComponent @brief 같은 오브젝트의 `FacialAnimationComponent` 에 받은 표정을 겁니다. */
    REFLECT( Category = "Animation 3D", DisplayName = "Live Link Face", Tooltip = "Receives Live Link Face (ARKit) packets over UDP and drives the sibling facial animation's expressions" )
    class SW_API LiveLinkFaceComponent : public Component
    {
    public:
        REFLECT_BODY();

        /** @brief Live Link Face 앱의 기본 대상 포트입니다. */
        static constexpr int32 kDefaultPort = 11111;
        static constexpr int32 kMaxPort     = 65535;
        /** @brief 한 틱에 읽는 패킷 수 상한입니다. 앱은 60 Hz 로 보내므로 넉넉하고, 넘치게 쏟아붓는 송신기가 게임 스레드를 붙잡지 못한다. 남은 것은 다음 틱이 읽는다. */
        static constexpr uint32 kMaxPacketsPerTick = 64;

        explicit LiveLinkFaceComponent( GameObject& owner );
        ~LiveLinkFaceComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        /** @brief 쌓인 패킷을 읽어 마지막 것을 표정 값으로 옮깁니다. */
        void onTick( TickContext& context ) override;

        void setMappingPath( string_view path ) { _mappingPath = path; }
        /** @brief 받을 포트입니다(0 이면 운영체제가 고른다 — 테스트). 시작 전에 정합니다. */
        void setPort( int32 port ) { _port = port; }
        /** @brief 이 기계(127.0.0.1)에서 온 패킷만 받습니다. 기본은 켜짐이고, 휴대폰 앱에서 받으려면 끈다(모든 네트워크 카드에서 연다). 시작 전에 정합니다. */
        void setLoopbackOnly( bool bLoopbackOnly ) { _bLoopbackOnly = bLoopbackOnly ? SW_TRUE : SW_FALSE; }
        /** @brief 실제로 연 포트입니다. 열지 못했으면 0 입니다. */
        uint16                    getBoundPort() const;
        const LiveLinkFaceSource& getSource() const { return _source; }

    private:
        PROPERTY( Category = "Live Link Face", DisplayName = "Mapping", Tooltip = "Channel to expression mapping of this head (*.livelinkface.xml)" )
        AssetRef<LiveLinkFaceMapping> _mappingPath{};
        PROPERTY( Category = "Live Link Face", DisplayName = "Port", Min = 0, Max = 65535, Tooltip = "UDP port the Live Link Face app sends to (0 lets the OS pick)" )
        int32 _port;
        PROPERTY( Category = "Live Link Face", DisplayName = "Packet Timeout", Min = 0.0, Units = s, Tooltip = "Without packets for this long the live expressions return to 0 (0 keeps the last face)" )
        Duration _packetTimeout{ Duration::fromSeconds( 1 ) }; ///< 앱은 60 Hz 로 보낸다 — 1 초면 망이 흔들린 것이 아니라 끊긴 것이다

        PROPERTY( Transient )
        LiveLinkFaceLayout _layout;
        PROPERTY( Transient )
        LiveLinkFaceSource _source;
        PROPERTY( Transient )
        LiveLinkFaceFrame _frame;
        PROPERTY( Transient )
        SecretBuffer _listReceive;
        PROPERTY( Transient, Units = ms )
        Duration _sincePacket{}; ///< 마지막 유효 패킷 뒤로 흐른 게임 시간
        PROPERTY( Transient )
        unique_ptr<UDPNetTransport> _transport;
        PROPERTY( Transient )
        NetAddress   _sender;           ///< 처음으로 유효한 패킷을 보낸 주소(이번 재생). 아직 없으면 포트 0
        Subscription _faceRegistration; ///< 얼굴에 건 입력의 구독(`onBeginPlay` 가 받고 `onEndPlay` 가 놓는다)
        PROPERTY( Category = "Live Link Face", DisplayName = "Loopback Only", Tooltip = "Accept packets from this machine only (local sender, tests)" )
        uint8 _bLoopbackOnly : 1;
        PROPERTY( Transient )
        uint8                  _bReportedError : 1; ///< 이번 재생에서 깨진 패킷을 알렸다(재생마다 한 번)
        [[maybe_unused]] uint8 _reserved       : 6;
    };
} // namespace sw
