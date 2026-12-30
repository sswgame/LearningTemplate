#include "pch.h"

#include "Engine/Platform/Input/Device/MicrophoneDevice.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Platform/Input/Device/IMicrophoneBackend.h"

// 녹음 동의는 플레이어가 직접 켠다(기본 꺼짐). 장치가 이 값을 보므로 부르는 쪽이 확인을 빠뜨려도 열리지 않는다.
SW_GLOBAL_VARIABLE( bool, gv_microphoneConsent, false, "마이크 사용 동의 — 입김 입력과 음성 대화(다른 플레이어에게 전송) (사용자 설정 privacy.microphone)" );

namespace sw
{
    bool BreathDetector::update( const BreathRules& rules, GameSeconds frameTime, float32 level )
    {
        if ( level < rules._level )
        {
            _heldTime = Duration::zero();
            _bFired   = false;
            return false;
        }
        _heldTime += Duration::fromSeconds( frameTime.count() );
        const bool bFireNow = _bFired == false && _heldTime >= rules._holdTime;
        _bFired             = _bFired || bFireNow;
        return bFireNow;
    }

    void MicrophoneSampleSum::add( const int16* pSample, uint32 sampleCount )
    {
        constexpr float32 kFullScale = 32768.0f;
        for ( uint32 index = 0; index < sampleCount; ++index )
        {
            const float32 sample = static_cast<float32>( pSample[index] ) / kFullScale;
            _squareSum += sample * sample;
        }
        _count += sampleCount;
        if ( _pOutListSample != nullptr )
            _pOutListSample->insert( _pOutListSample->end(), pSample, pSample + sampleCount );
    }

    MicrophoneDevice::MicrophoneDevice()
        : _pBackend{ IMicrophoneBackend::createPlatformBackend() }
        , _level{ 0.0f }
    {
    }

    MicrophoneDevice::~MicrophoneDevice()
    {
        _pBackend->close();
    }

    bool MicrophoneDevice::hasConsent()
    {
        return gv_microphoneConsent;
    }

    bool MicrophoneDevice::open()
    {
        if ( hasConsent() == false )
        {
            _pBackend->close();
            return false;
        }
        if ( _pBackend->isOpen() )
            return true;
        _level = 0.0f; // 앞에 열었을 때의 세기를 잇지 않는다
        return _pBackend->open();
    }

    void MicrophoneDevice::close()
    {
        _pBackend->close();
    }

    bool MicrophoneDevice::isOpen() const
    {
        return _pBackend->isOpen();
    }

    float32 MicrophoneDevice::pollLevel( vector<int16>* pOutListSample )
    {
        // 열린 뒤에 설정에서 동의를 거두면 그 자리에서 닫는다.
        if ( hasConsent() == false )
            _pBackend->close();
        MicrophoneSampleSum sum;
        sum._pOutListSample = pOutListSample;
        _pBackend->poll( sum );
        if ( _pBackend->isOpen() == false )
            _level = 0.0f; // 동의를 거뒀거나 장치가 빠졌다
        else if ( sum._count > 0 )
            _level = MathUtil::sqrt( sum._squareSum / static_cast<float32>( sum._count ) );
        return _level;
    }
} // namespace sw
