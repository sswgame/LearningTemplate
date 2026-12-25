#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Animation/Facial/LiveLinkFaceLayout.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Foundation/Network/Transport/UDPNetTransport.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class LiveLinkFaceComponent @brief 파일 머리말 참고. */
    REFLECT( Category = "Animation 3D", DisplayName = "Live Link Face", Tooltip = "Receives Live Link Face (ARKit) packets over UDP and drives the sibling facial animation's expressions" )
    class LiveLinkFaceComponent : public Component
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

    LiveLinkFaceComponent::LiveLinkFaceComponent( GameObject& owner )
        : Component{ owner }
        , _port{ kDefaultPort }
        , _layout{}
        , _source{}
        , _frame{}
        , _listReceive{}
        , _transport{}
        , _sender{}
        , _bLoopbackOnly{ SW_TRUE } // 배포 빌드가 모든 네트워크 카드에서 받지 않게 한다(언리얼 Live Link 도 원격 소스는 사용자가 켠다)
        , _bReportedError{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    LiveLinkFaceComponent::~LiveLinkFaceComponent() = default;

    void LiveLinkFaceComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        FacialAnimationComponent* pFace = getOwner().getComponent<FacialAnimationComponent>();
        if ( pFace == nullptr )
        {
            SW_LOG_ERROR_ID( "LiveLinkFace.LiveLinkFaceNeeds", "Live Link Face on '%#' needs a FacialAnimationComponent on the same object", getOwnerName().c_str() );
            return;
        }
        LiveLinkFaceMapping mapping;
        if ( mapping.loadFromAsset( _mappingPath.getAssetID() ) == false )
            return; // 읽기가 까닭을 알렸다(연결 표가 고른 패킷 배치 표까지)
        _layout = mapping.getLayout();
        _source.initialize( _layout, mapping );
        _bReportedError = SW_FALSE;
        _sender         = NetAddress{};
        // 데이터(씬 파일)의 값은 인스펙터 범위를 거치지 않는다 — uint16 으로 잘리면 다른 포트가 열린다.
        if ( _port < 0 || _port > kMaxPort )
        {
            SW_LOG_ERROR_ID( "LiveLinkFace.PortOutOfRange", "Live Link Face 포트 %# 는 0..%# 밖이다", _port, kMaxPort );
            return;
        }
        _transport = make_unique<UDPNetTransport>();
        if ( _transport->open( static_cast<uint16>( _port ), _bLoopbackOnly == SW_TRUE ) == false )
        {
            SW_LOG_ERROR_ID( "LiveLinkFace.LiveLinkFaceCould", "Live Link Face could not open UDP port %#", _port );
            _transport.reset();
            return;
        }
        _faceRegistration = pFace->registerLiveSource( &_source );
    }

    void LiveLinkFaceComponent::onEndPlay()
    {
        _faceRegistration.reset(); // 얼굴이 먼저 사라졌으면 이미 무효다
        if ( _transport != nullptr )
            _transport->close();
        _transport.reset();
        Component::onEndPlay();
    }

    void LiveLinkFaceComponent::onTick( TickContext& context )
    {
        if ( _transport == nullptr )
            return;
        NetAddress from{};
        bool       bApplied = false;
        // 늦게 읽어 쌓였으면 마지막 패킷이 지금 얼굴이다. 상한까지 풀고 마지막 성공 하나만 옮긴다.
        for ( uint32 packetIndex = 0; packetIndex < kMaxPacketsPerTick && _transport->receive( from, _listReceive ); ++packetIndex )
        {
            // 첫 유효 패킷을 보낸 기계만 받는다(같은 망의 다른 기계가 얼굴을 덮지 못하게). 앱을 다시 켜면 원본 포트가 바뀌므로 포트는 보지 않는다.
            if ( _sender.isValid() && _sender.hasSameHost( from ) == false )
                continue;
            expected<LiveLinkFaceFrame> parsed = LiveLinkFaceFrame::parse( _listReceive.data(), _listReceive.size(), _layout );
            if ( parsed.has_value() )
            {
                _sender  = from;
                _frame   = std::move( *parsed );
                bApplied = true;
                continue;
            }
            if ( _bReportedError == SW_FALSE )
                SW_LOG_ERROR_ID( "LiveLinkFace.LiveLinkFacePacket", "Live Link Face packet rejected (further rejections are not logged): %#", parsed.error() );
            _bReportedError = SW_TRUE;
        }
        if ( bApplied )
        {
            _sincePacket = Duration::zero();
            _source.applyFrame( _frame );
            return;
        }
        // 끊긴 뒤에도 마지막 표정이 굳어 남지 않게 한다.
        if ( _source.hasFrame() == false || _packetTimeout <= Duration::zero() )
            return;
        _sincePacket += Duration::fromSeconds( context.getDeltaTime().count() );
        if ( _sincePacket >= _packetTimeout )
            _source.clearFrame();
    }

    uint16 LiveLinkFaceComponent::getBoundPort() const
    {
        return _transport != nullptr ? _transport->getLocalAddress()._port : 0;
    }
} // namespace sw

#include "LiveLinkFaceComponent.cpp.gen.inl"
