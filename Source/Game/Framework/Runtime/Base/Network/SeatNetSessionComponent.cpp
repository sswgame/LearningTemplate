#include "pch.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct SeatNetSessionComponentInternal
        {
            static constexpr float32 kMaxStepTime = 1.0f; ///< 멈췄다 돌아온 뒤의 한 번이 세는 상한(초)
            static constexpr float32 kToneHertz   = 440.0f;
            static constexpr uint32  kToneEpoch   = 0xFFFFFFFFu; ///< 시험음의 흐름 번호(연결 · 호스트와 겹치지 않는다)
        };
    } // namespace

    SeatNetSessionComponent::SeatNetSessionComponent( GameObject& owner )
        : NetSessionComponent{ owner }
    {
    }

    SeatNetSessionComponent::~SeatNetSessionComponent() = default;

    void SeatNetSessionComponent::onEndPlay()
    {
        _listHeard.clear();
        NetSessionComponent::onEndPlay();
    }

    void SeatNetSessionComponent::onNetSessionBegin( const SceneNetContext& link, GameObjectManager& /*manager*/, const SceneIterationKey& /*key*/ )
    {
        _listHeard.clear();
        _sentStateIndex = 0;
        _lastUpdateTime = GameInstanceSubsystem::getSubsystem<DeterministicRunSubsystem>().getClock().now();
        if ( isServer() )
        {
            _server.initialize( link._pPeers, getSeatCount(), kHostSeat + 1 );
            startSession( link, _server, "Seat server" );
        }
        else
        {
            _client.initialize( link._pPeers );
            startSession( link, _client, "Seat client" );
        }
    }

    void SeatNetSessionComponent::updateNetSession( GameObjectManager& manager )
    {
        using Internal                 = SeatNetSessionComponentInternal;
        const MonotonicNanoseconds now = GameInstanceSubsystem::getSubsystem<DeterministicRunSubsystem>().getClock().now();
        const float32              dt  = MathUtil::min( ( now - _lastUpdateTime ).toSecondsFloat32(), Internal::kMaxStepTime );
        _lastUpdateTime                = now;
        if ( isServer() == false )
        {
            updateClientGame( manager, _client );
            for ( SeatVoiceBlock& block : _client.takeHeard() )
            {
                pushHeard( std::move( block ) );
            }
            return;
        }
        _server.flush( dt );
        updateServerGame( manager, _server );
        for ( const SeatVoiceBlock& block : _server.takeVoice() )
        {
            routeVoice( manager, block );
        }
        // 상태 간격은 벽시계가 아니라 서버 틱이다 — 받는 쪽이 그 틱으로 보간하므로 표본 간격이 같은 시간축이어야 한다
        const uint32 sendIndex = manager.getSubsystem<SceneNetContextSubsystem>().getServerTick() / kStateStride;
        if ( sendIndex == _sentStateIndex )
            return;
        _sentStateIndex   = sendIndex;
        const uint32 mask = _server.getRemoteMask();
        for ( int32 seat = kHostSeat + 1; seat < getSeatCount(); ++seat )
        {
            if ( ( mask & ( 1u << seat ) ) == 0 )
                continue;
            vector<uint8> bytes;
            writeSeatState( manager, seat, bytes );
            if ( _server.sendState( seat, bytes ) == false )
                SW_LOG_ERROR_ID( "SeatSession.StateTooLarge", "자리 %# 의 상태 %# 바이트가 상한을 넘어 보내지 못했습니다", seat, bytes.size() );
        }
    }

    void SeatNetSessionComponent::submitVoice( const vector<uint8>& packet )
    {
        if ( packet.empty() || packet.size() > VoiceChatFormat::kMaxPacketBytes )
            return;
        if ( isReplica() )
        {
            _client.sendVoice( packet );
            return;
        }
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            routeVoice( *pManager, SeatVoiceBlock{ packet, 1.0f, kHostSeat, 0, ++_hostVoiceSequence } );
    }

    vector<SeatVoiceBlock> SeatNetSessionComponent::takeHeard()
    {
        vector<SeatVoiceBlock> listHeard = std::move( _listHeard );
        _listHeard.clear();
        return listHeard;
    }

    bool SeatNetSessionComponent::feedVoiceTone( float32 speakerSeat )
    {
        const int32        seat      = static_cast<int32>( speakerSeat );
        const bool         bInRange  = 0 <= seat && seat < getSeatCount();
        const bool         bMaySpeak = isReplica() == false || seat == getLocalSeat(); // 클라이언트는 자기 자리로만 말한다
        const bool         bCanSpeak = bInRange && bMaySpeak;
        GameObjectManager* pManager  = findMutableManager();
        if ( bCanSpeak == false || pManager == nullptr )
            return false;
        using Internal                = SeatNetSessionComponentInternal;
        const vector<int16> listFrame = VoiceChatEncoder::makeToneFrame( Internal::kToneHertz, _toneSequence * VoiceChatFormat::kFrameSamples );
        SeatVoiceBlock      block;
        block._seat  = seat;
        block._epoch = Internal::kToneEpoch;
        if ( _toneEncoder.encode( listFrame.data(), block._bytes ) == false )
            return false;
        block._sequence = ++_toneSequence;
        if ( isReplica() )
            submitVoice( block._bytes ); // 순번 · 흐름 번호는 연결이 매긴다
        else
            routeVoice( *pManager, block );
        return true;
    }

    void SeatNetSessionComponent::routeVoice( GameObjectManager& manager, const SeatVoiceBlock& block )
    {
        const int32 speaker = block._seat;
        onVoiceReceived( manager, speaker );
        const uint32 mask = isStarted() ? _server.getRemoteMask() : 0u;
        for ( int32 listener = 0; listener < getSeatCount(); ++listener )
        {
            const bool bPerson = listener == kHostSeat || ( mask & ( 1u << listener ) ) != 0;
            if ( listener == speaker || bPerson == false )
                continue;
            const float32 gain = computeVoiceGain( speaker, listener );
            if ( gain <= 0.0f )
                continue;
            SeatVoiceBlock heard = block;
            heard._gain          = gain;
            if ( listener == kHostSeat )
                pushHeard( std::move( heard ) );
            else
                _server.sendHeard( listener, heard );
        }
    }

    void SeatNetSessionComponent::pushHeard( SeatVoiceBlock&& block )
    {
        ++_heardCount;
        VectorUtil::pushKeepingLast( _listHeard, std::move( block ), SeatSessionMessage::kMaxQueuedVoice ); // 재생하는 쪽이 없으면(전용 서버) 낡은 것부터 버린다
    }
} // namespace sw
