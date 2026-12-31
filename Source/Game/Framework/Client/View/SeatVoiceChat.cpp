#include "pch.h"

#include "Game/Framework/Client/View/SeatVoiceChat.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/IClock.h"

#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        constexpr float32 kSpeechLevel    = 0.1f; ///< 마이크 RMS 가 이보다 크면 말하는 것이다
        constexpr uint32  kHoldFrameCount = 10;   ///< 말이 끊긴 뒤에도 보내는 프레임 수(200 ms, 말끝이 잘리지 않게)

        constexpr uint32   kClipSamples    = VoiceChatFormat::kFrameSamples * 5; ///< 100 ms
        constexpr uint32   kFadeSamples    = VoiceChatFormat::kSampleRate / 200; ///< 5 ms
        constexpr uint32   kVoiceSlotCount = 4;                                  ///< 자리마다 돌려 쓰는 클립 수
        constexpr Duration kFlushDelay     = Duration::fromMilliseconds( 150 );  ///< 이만큼 더 오지 않으면 자투리를 낸다

        /** @brief 쓸 수 있는 오디오 서브시스템입니다. 장치가 없는 프로세스(전용 서버)면 nullptr 입니다. */
        AudioSubsystem* findAudio()
        {
            AudioSubsystem* pAudio = GameInstanceSubsystem::findSubsystem<AudioSubsystem>();
            return pAudio != nullptr && pAudio->isInitialized() ? pAudio : nullptr;
        }
    } // namespace

    uint32 SeatVoiceChat::update( const GameObjectManager* pManager, SeatNetSessionComponent* pSession, bool bTalking )
    {
        if ( pSession != nullptr )
        {
            for ( const SeatHeardBody& block : pSession->takeHeard() )
            {
                _playback.push( block );
            }
        }
        _playback.update();
        vector<vector<uint8>> listPacket;
        _capture.update( pManager, bTalking, listPacket );
        if ( pSession != nullptr )
        {
            for ( const vector<uint8>& packet : listPacket )
            {
                pSession->submitVoice( packet );
            }
        }
        return static_cast<uint32>( listPacket.size() );
    }

    void SeatVoiceChat::close()
    {
        _capture.close();
        _playback.release();
    }

    SeatVoiceChat::Capture::Capture()
        : _microphone{}
        , _encoder{}
        , _listSample{}
        , _holdFrameLeft{ 0 }
    {
    }

    SeatVoiceChat::Capture::~Capture() = default;

    void SeatVoiceChat::Capture::update( const GameObjectManager* pManager, bool bTalking, vector<vector<uint8>>& outListPacket )
    {
        if ( bTalking == false || ContentRulesComponent::canUseMicrophone( pManager ) == false )
        {
            close();
            return;
        }
        if ( _microphone.open() == false )
            return;
        const bool bSpeech = _microphone.pollLevel( &_listSample ) >= kSpeechLevel;
        size_t     start   = 0;
        for ( ; _listSample.size() - start >= VoiceChatFormat::kFrameSamples; start += VoiceChatFormat::kFrameSamples )
        {
            if ( bSpeech )
                _holdFrameLeft = kHoldFrameCount;
            else if ( _holdFrameLeft == 0 )
                continue;
            else
                --_holdFrameLeft;
            vector<uint8> packet;
            if ( _encoder.encode( _listSample.data() + start, packet ) )
                outListPacket.push_back( std::move( packet ) );
        }
        _listSample.erase( _listSample.begin(), _listSample.begin() + static_cast<ptrdiff_t>( start ) );
    }

    void SeatVoiceChat::Capture::close()
    {
        if ( _microphone.isOpen() )
            _encoder.reset();
        _microphone.close();
        _listSample.clear();
        _holdFrameLeft = 0;
    }

    SeatVoiceChat::Playback::Playback()
        : _listStream{}
        , _listClipPath{}
    {
    }

    SeatVoiceChat::Playback::~Playback()
    {
        release();
    }

    void SeatVoiceChat::Playback::push( const SeatHeardBody& block )
    {
        Stream* pStream = VectorUtil::findBy<&Stream::_seat>( _listStream, block._seat );
        if ( pStream == nullptr )
        {
            _listStream.push_back( Stream{} );
            pStream        = &_listStream.back();
            pStream->_seat = block._seat;
        }
        if ( pStream->_decoder == nullptr )
            pStream->_decoder = make_unique<VoiceChatDecoder>();
        vector<int16> listDecoded;
        if ( pStream->_decoder->decode( block._epoch, block._sequence, block._bytes, listDecoded ) != VoiceChatDecoder::Result::Decoded )
            return;
        pStream->_gain     = block._gain;
        pStream->_lastPush = GameInstanceSubsystem::getSubsystem<DeterministicRunSubsystem>().getClock().now();
        pStream->_listSample.insert( pStream->_listSample.end(), listDecoded.begin(), listDecoded.end() );
        if ( pStream->_listSample.size() >= kClipSamples )
            play( *pStream );
    }

    void SeatVoiceChat::Playback::update()
    {
        const MonotonicNanoseconds now = GameInstanceSubsystem::getSubsystem<DeterministicRunSubsystem>().getClock().now();
        for ( Stream& stream : _listStream )
        {
            if ( stream._listSample.empty() == false && now - stream._lastPush >= kFlushDelay )
                play( stream );
        }
    }

    void SeatVoiceChat::Playback::play( Stream& stream )
    {
        AudioSubsystem* pAudio = findAudio();
        if ( pAudio == nullptr )
        {
            stream._listSample.clear();
            return;
        }
        shared_ptr<AudioClipData> pClip = make_shared<AudioClipData>();
        pClip->_listSample              = std::move( stream._listSample );
        pClip->_frameCount              = static_cast<uint32>( pClip->_listSample.size() );
        pClip->_sampleRate              = VoiceChatFormat::kSampleRate;
        pClip->_channelCount            = 1;
        stream._listSample.clear();
        const uint32 fadeCount = MathUtil::min( kFadeSamples, pClip->_frameCount / 2 );
        for ( uint32 index = 0; index < fadeCount; ++index )
        {
            const float32 ramp = static_cast<float32>( index ) / static_cast<float32>( fadeCount );
            int16&        head = pClip->_listSample[index];
            int16&        tail = pClip->_listSample[pClip->_frameCount - 1 - index];
            head               = MathUtil::roundToInt<int16>( static_cast<float32>( head ) * ramp );
            tail               = MathUtil::roundToInt<int16>( static_cast<float32>( tail ) * ramp );
        }
        StringBuilder path;
        path.append( "voice/stream_" ).append( stream._seat ).append( '_' ).append( stream._nextSlot );
        stream._nextSlot = ( stream._nextSlot + 1 ) % kVoiceSlotCount;
        const hashed_string clipPath{ path.toString() };
        VectorUtil::addUnique( _listClipPath, clipPath );
        AudioEngine& audio = pAudio->getEngine();
        audio.getClipCache().addClip( clipPath, std::move( pClip ) );
        AudioEngine::ClipPlayParams params;
        params._volumeDb = AudioMath::linearToDb( stream._gain );
        (void)audio.playClip( clipPath, hashed_string{ "voice" }, params ); // 끝나면 저절로 멈춘다
    }

    void SeatVoiceChat::Playback::release()
    {
        AudioSubsystem* pAudio = findAudio();
        if ( pAudio != nullptr )
        {
            for ( const hashed_string& path : _listClipPath )
            {
                pAudio->getEngine().getClipCache().addClip( path, nullptr ); // 녹음한 목소리를 캐시에 남기지 않는다
            }
        }
        _listClipPath.clear();
        _listStream.clear();
    }
} // namespace sw
