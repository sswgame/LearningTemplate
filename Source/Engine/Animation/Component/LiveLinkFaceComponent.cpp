#include "pch.h"

#include "Engine/Animation/Component/LiveLinkFaceComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    LiveLinkFaceComponent::LiveLinkFaceComponent( GameObject& owner )
        : Component{ owner }
        , _layout{}
        , _source{}
        , _frame{}
        , _listReceive{}
        , _transport{}
        , _sender{}
        , _port{ kDefaultPort }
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
        if ( _mappingPath.empty() )
        {
            SW_LOG_ERROR_ID( "LiveLinkFace.MappingMissing", "'%#' 의 Live Link Face 에 연결 표(_mappingPath)가 없다", getOwnerName().c_str() );
            return;
        }
        const shared_ptr<const LiveLinkFaceMapping> pMapping = _mappingPath.load().snapshot();
        if ( pMapping == nullptr )
            return; // 읽기가 까닭을 알렸다(연결 표가 고른 패킷 배치 표까지)
        _layout = pMapping->getLayout();
        _source.initialize( _layout, *pMapping );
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
