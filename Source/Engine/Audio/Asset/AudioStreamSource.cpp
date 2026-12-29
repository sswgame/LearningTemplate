#include "pch.h"

#include "Engine/Audio/Asset/AudioStreamSource.h"

#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Audio/Asset/AudioPCM.h"
#include "Engine/Audio/Asset/AudioVorbisDecoder.h"
#include "Engine/Audio/AudioChannelLayout.h"

namespace sw
{
    namespace
    {
        constexpr int32 kStreamPCMBits   = 16;
        constexpr int32 kStreamFloatBits = 32;

        /** @brief WAV 의 16 비트 정수나 32 비트 float 샘플을 바이트 안에서 바로 읽는 디코더입니다. */
        class WAVStreamDecoder final : public IAudioStreamDecoder
        {
        public:
            WAVStreamDecoder( shared_ptr<const vector<uint8>> pBytes, size_t dataOffset, uint32 frameCount, uint16 channelCount, bool bFloat )
                : _pBytes{ std::move( pBytes ) }
                , _dataOffset{ dataOffset }
                , _frameCount{ frameCount }
                , _position{ 0 }
                , _channelCount{ channelCount }
                , _bFloat{ bFloat }
            {
            }

            uint32 readFrames( float32* pOut, uint32 frameCount ) override
            {
                const uint32 count = MathUtil::min( frameCount, _frameCount - _position );
                if ( count == 0 )
                    return 0;
                const size_t bytesPerSample = _bFloat ? sizeof( float32 ) : sizeof( int16 );
                const size_t sampleOffset   = static_cast<size_t>( _position ) * _channelCount;
                const size_t sampleCount    = static_cast<size_t>( count ) * _channelCount;
                const uint8* pSource        = _pBytes->data() + _dataOffset + sampleOffset * bytesPerSample;
                if ( _bFloat )
                {
                    Memory::copy( pOut, pSource, sampleCount * sizeof( float32 ) );
                }
                else
                {
                    for ( size_t sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex )
                    {
                        pOut[sampleIndex] = AudioPCM::readSampleInt16( pSource + sampleIndex * sizeof( int16 ) );
                    }
                }
                _position += count;
                return count;
            }

            bool seekToFrame( uint32 frame ) override
            {
                if ( _frameCount < frame )
                    return false;
                _position = frame;
                return true;
            }

        private:
            shared_ptr<const vector<uint8>> _pBytes;
            size_t                          _dataOffset;
            uint32                          _frameCount;
            uint32                          _position;
            uint16                          _channelCount;
            uint8                           _bFloat : 1;
        };
    } // namespace

    AudioStreamWindow::AudioStreamWindow() = default;

    bool AudioStreamWindow::open( const AudioStreamSource& source )
    {
        close();
        unique_ptr<IAudioStreamDecoder> pDecoder = source.openDecoder();
        if ( pDecoder == nullptr )
            return false;
        _pDecoder     = shared_ptr<IAudioStreamDecoder>( std::move( pDecoder ) );
        _channelCount = source.getInfo()._channelCount;
        _downmix      = source.getDownmix();
        _chunkFrames  = kChunkFrames;
        _listWindow.reserve( static_cast<size_t>( _chunkFrames + kRetainFrames ) * _channelCount );
        return true;
    }

    bool AudioStreamWindow::openDecoder( unique_ptr<IAudioStreamDecoder> pDecoder, uint16 channelCount, uint32 chunkFrames )
    {
        close();
        const bool bValidDecoder = pDecoder != nullptr && 1 <= channelCount && channelCount <= AudioChannelLayoutInfo::kStereoChannelCount && chunkFrames > 0;
        if ( bValidDecoder == false )
            return false;
        _pDecoder     = shared_ptr<IAudioStreamDecoder>( std::move( pDecoder ) );
        _channelCount = channelCount;
        _downmix      = AudioDownmix{};
        _chunkFrames  = chunkFrames;
        _listWindow.reserve( static_cast<size_t>( _chunkFrames + kRetainFrames ) * _channelCount );
        return true;
    }

    void AudioStreamWindow::close()
    {
        _pDecoder.reset();
        _listWindow.clear();
        _windowStart  = 0;
        _windowFrames = 0;
    }

    bool AudioStreamWindow::refill( uint32 retainFrames )
    {
        const uint32 retained = MathUtil::min( retainFrames, _windowFrames );
        if ( 0 < retained && retained < _windowFrames )
        {
            // 지나간 프레임을 버리고 마지막 몇 프레임만 앞으로 옮긴다.
            const uint32 dropped = _windowFrames - retained;
            Memory::move( _listWindow.data(), _listWindow.data() + static_cast<size_t>( dropped ) * _channelCount, static_cast<size_t>( retained ) * _channelCount * sizeof( float32 ) );
            _windowStart += dropped;
        }
        else if ( retained == 0 )
        {
            _windowFrames = 0;
        }
        _listWindow.resize( static_cast<size_t>( retained + _chunkFrames ) * _channelCount );
        const uint32 decoded = _pDecoder->readFrames( _listWindow.data() + static_cast<size_t>( retained ) * _channelCount, _chunkFrames );
        _windowFrames        = retained + decoded;
        _decodedFrameCount.add( decoded );
        return decoded > 0;
    }

    bool AudioStreamWindow::readFrame( uint32 frame, float32& outLeft, float32& outRight )
    {
        outLeft  = 0.0f;
        outRight = 0.0f;
        if ( _pDecoder == nullptr )
            return false;
        const bool bInWindow = _windowStart <= frame && frame - _windowStart < _windowFrames;
        if ( bInWindow == false )
        {
            // 창 바로 뒤(한 덩어리 안)의 앞 프레임은 건너뛰어도 seek 하지 않고 앞으로 푼다(Vorbis seek 는 페이지를 다시 찾아 비싸다)
            const uint32 windowEnd = _windowStart + _windowFrames;
            const bool   bForward  = _windowFrames > 0 && windowEnd <= frame && frame - windowEnd < _chunkFrames;
            if ( bForward )
            {
                while ( _windowStart + _windowFrames <= frame )
                {
                    if ( refill( kRetainFrames ) == false )
                        return false;
                }
            }
            else
            {
                // 되감기: 창 밖(루프를 한 바퀴 돌았거나 위치를 옮겼다)이다.
                if ( _pDecoder->seekToFrame( frame ) == false )
                    return false;
                _seekCount.add();
                _windowStart  = frame;
                _windowFrames = 0;
                if ( refill( 0 ) == false )
                    return false;
            }
            if ( frame < _windowStart || _windowFrames <= frame - _windowStart )
                return false;
        }
        const float32* pFrame = _listWindow.data() + static_cast<size_t>( frame - _windowStart ) * _channelCount;
        if ( _downmix._channelCount > 0 )
        {
            _downmix.apply( pFrame, outLeft, outRight );
            return true;
        }
        outLeft  = pFrame[0];
        outRight = _channelCount >= 2 ? pFrame[1] : pFrame[0];
        return true;
    }

    shared_ptr<const AudioStreamSource> AudioStreamSource::tryCreate( string_view path, vector<uint8>& inoutBytes, Duration minSeconds )
    {
        shared_ptr<AudioStreamSource> pSource = make_shared<AudioStreamSource>();

        const AudioFileFormat fileFormat = AudioClipAssetType::findFileFormat( path ); // 코덱은 접미사 칸이 정한다
        if ( fileFormat == AudioFileFormat::Vorbis )
        {
            AudioStreamInfo                 info;
            unique_ptr<IAudioStreamDecoder> pProbe = AudioVorbisDecoder::openStream( inoutBytes.data(), inoutBytes.size(), info, nullptr );
            if ( pProbe == nullptr )
                return nullptr;
            pSource->_info           = info;
            pSource->_format         = Format::Vorbis;
            const bool bNeedsDownmix = info._channelCount > 2;
            if ( bNeedsDownmix )
            {
                uint32     arrSpeakerBit[AudioDownmix::kMaxSourceChannelCount]{};
                const bool bDownmixReady = AudioDownmix::tryGetVorbisSpeakers( info._channelCount, arrSpeakerBit ) &&
                                           AudioDownmix::tryMakeForSpeakers( arrSpeakerBit, info._channelCount, pSource->_downmix );
                if ( bDownmixReady == false )
                    return nullptr;
            }
        }
        else if ( fileFormat == AudioFileFormat::WAV )
        {
            AudioPCM format;
            size_t   dataOffset{ 0 };
            uint32   dataBytes{ 0 };
            if ( AudioPCM::parseWAVLayout( inoutBytes.data(), inoutBytes.size(), format, dataOffset, dataBytes ) == false )
                return nullptr;
            const bool bChannelsOk              = 1 <= format._channelCount && format._channelCount <= AudioDownmix::kMaxSourceChannelCount;
            const bool bPCM16                   = format._bFloat == SW_FALSE && format._bitsPerSample == kStreamPCMBits;
            const bool bFloat32                 = format._bFloat == SW_TRUE && format._bitsPerSample == kStreamFloatBits;
            const bool bUnsupportedStreamFormat = bChannelsOk == false || ( bPCM16 == false && bFloat32 == false ) || format._sampleRate == 0;
            if ( bUnsupportedStreamFormat )
                return nullptr;
            const bool bNeedsDownmix = format._channelCount > 2;
            if ( bNeedsDownmix && AudioDownmix::tryMakeForWaveMask( format._channelCount, format._channelMask, pSource->_downmix ) == false )
                return nullptr;
            pSource->_info._sampleRate   = format._sampleRate;
            pSource->_info._channelCount = format._channelCount;
            pSource->_info._frameCount   = dataBytes / format.getBlockAlign();
            pSource->_dataOffset         = dataOffset;
            pSource->_format             = bFloat32 ? Format::WAVFloat32 : Format::WAVPCM16;
        }
        else
        {
            return nullptr;
        }
        const float64 minFrames = minSeconds.toSeconds() * static_cast<float64>( pSource->_info._sampleRate );
        if ( pSource->_info._frameCount == 0 || static_cast<float64>( pSource->_info._frameCount ) < minFrames )
            return nullptr;
        pSource->_pBytes = make_shared<const vector<uint8>>( std::exchange( inoutBytes, {} ) );
        return pSource;
    }

    unique_ptr<IAudioStreamDecoder> AudioStreamSource::openDecoder() const
    {
        if ( _pBytes == nullptr )
            return nullptr;
        if ( _format == Format::Vorbis )
        {
            AudioStreamInfo info = _info; // 탐색이 성공한 디코더 메모리 크기를 넘긴다
            return AudioVorbisDecoder::openStream( _pBytes->data(), _pBytes->size(), info, _pBytes );
        }
        return sw::make_unique<WAVStreamDecoder>( _pBytes, _dataOffset, _info._frameCount, _info._channelCount, _format == Format::WAVFloat32 );
    }
} // namespace sw
