#include "pch.h"

#include "Game/Framework/Client/View/VoiceCapture.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"

namespace sw
{
    namespace
    {
        struct VoiceCaptureInternal
        {
            static constexpr float32 kSpeechLevel    = 0.1f; ///< 마이크 RMS 가 이보다 크면 말하는 것이다
            static constexpr uint32  kHoldFrameCount = 10;   ///< 말이 끊긴 뒤에도 보내는 프레임 수(200 ms, 말끝이 잘리지 않게)
        };
    } // namespace
} // namespace sw

namespace sw
{
    VoiceCapture::VoiceCapture()
        : _microphone{}
        , _encoder{}
        , _listSample{}
        , _holdFrameLeft{ 0 }
    {
    }

    VoiceCapture::~VoiceCapture() = default;

    void VoiceCapture::update( const GameObjectManager* pManager, bool bTalking, vector<vector<uint8>>& outListPacket )
    {
        using Internal = VoiceCaptureInternal;
        if ( bTalking == false || ContentRulesComponent::canUseMicrophone( pManager ) == false )
        {
            close();
            return;
        }
        if ( _microphone.open() == false )
            return;
        const bool bSpeech = _microphone.pollLevel( &_listSample ) >= Internal::kSpeechLevel;
        size_t     start   = 0;
        for ( ; _listSample.size() - start >= VoiceChatFormat::kFrameSamples; start += VoiceChatFormat::kFrameSamples )
        {
            if ( bSpeech )
                _holdFrameLeft = Internal::kHoldFrameCount;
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

    void VoiceCapture::close()
    {
        if ( _microphone.isOpen() )
            _encoder.reset();
        _microphone.close();
        _listSample.clear();
        _holdFrameLeft = 0;
    }
} // namespace sw
