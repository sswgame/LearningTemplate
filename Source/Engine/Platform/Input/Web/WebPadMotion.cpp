#include "pch.h"

#include "Engine/Platform/Input/Web/WebPadMotion.h"

#if defined( SW_PLATFORM_WEB )

    #include "Core/Log/Logger.h"

    #include "Engine/Platform/Input/Devices/GamepadDevice.h"

extern "C"
{
    int  swWebPadMotionAcquire( int padIndex );
    void swWebPadMotionRelease( int padIndex );
    int  swWebPadMotionIsBluetooth();
    void swWebPadMotionRequestFeature( int reportID );
    int  swWebPadMotionTakeFeature( uint8* pBuffer, int capacity );
    int  swWebPadMotionTakeReport( uint8* pBuffer, int capacity );
}

namespace sw
{
    namespace
    {
        struct WebPadMotionInternal
        {
            static constexpr uint32 kMaxReportsPerPoll = 64;
        };
    } // namespace

    WebPadMotion::WebPadMotion( uint32 padIndex )
        : _protocol{}
        , _padIndex{ padIndex }
        , _stage{ Stage::Idle }
    {
    }

    void WebPadMotion::poll( GamepadDevice& pad, bool bWanted )
    {
        // 원하지 않는 동안에는 WebHID 를 건드리지 않는다(선택 창 리스너도 달지 않는다)
        const bool bUnused = bWanted == false && _stage == Stage::Idle;
        if ( bUnused )
            return;
        const int productID = swWebPadMotionAcquire( static_cast<int>( _padIndex ) );
        if ( productID == 0 )
        {
            reset( pad );
            return;
        }
        switch ( _stage )
        {
            case Stage::Idle:
            {
                startCalibration( static_cast<uint16>( productID ) );
                break;
            }
            case Stage::Calibrating:
            {
                finishCalibration();
                break;
            }
            case Stage::Ready:
            {
                readReports( pad, bWanted );
                break;
            }
            case Stage::Failed:
            {
                break;
            }
        }
    }

    void WebPadMotion::release( GamepadDevice& pad )
    {
        swWebPadMotionRelease( static_cast<int>( _padIndex ) );
        reset( pad );
    }

    void WebPadMotion::reset( GamepadDevice& pad )
    {
        if ( _stage == Stage::Ready )
            pad.setSensorGyro( float3{} );
        _stage = Stage::Idle;
    }

    void WebPadMotion::startCalibration( uint16 productID )
    {
        const optional<SonyPadModel> model = SonyPadProtocol::findModel( productID );
        if ( model.has_value() == false )
        {
            _stage = Stage::Failed;
            return;
        }
        _protocol             = SonyPadProtocol{};
        _protocol._model      = *model;
        _protocol._bBluetooth = swWebPadMotionIsBluetooth() != 0;
        _protocol._bDongle    = productID == SonyPadProtocol::kDualShock4DongleProductID;
        // 블루투스 패드는 이 보고를 읽으면 모션이 든 전체 보고로 바꾼다
        swWebPadMotionRequestFeature( _protocol.getCalibrationReportID() );
        _stage = Stage::Calibrating;
    }

    void WebPadMotion::finishCalibration()
    {
        uint8        arrReport[SonyPadProtocol::kBluetoothReportSize]{};
        const uint32 reportSize = _protocol.getCalibrationReportSize();
        const int    length     = swWebPadMotionTakeFeature( arrReport, static_cast<int>( reportSize ) );
        if ( length == 0 )
            return; // 아직 답이 없다
        // 명세는 receiveFeatureReport 의 첫 바이트가 보고 ID 인지 정하지 않는다("may be") — 한 바이트 짧으면 ID 가 빠진 것이라 붙인다
        if ( length > 0 && static_cast<uint32>( length ) + 1 == reportSize )
        {
            for ( uint32 index = reportSize - 1; index > 0; --index )
            {
                arrReport[index] = arrReport[index - 1];
            }
            arrReport[0] = _protocol.getCalibrationReportID();
        }
        if ( length > 0 && _protocol.parseCalibration( span<const uint8>{ arrReport, reportSize } ) )
        {
            _stage = Stage::Ready;
            return;
        }
        SW_LOG_ERROR_ID( "WebPadMotion.CalibrationFailed", "패드 %# 의 자이로 보정 보고를 읽지 못했습니다", _padIndex );
        _stage = Stage::Failed;
    }

    void WebPadMotion::readReports( GamepadDevice& pad, bool bWanted )
    {
        uint8       arrReport[SonyPadProtocol::kBluetoothReportSize]{};
        HidPadState state{};
        float3      rateSum{};
        uint32      reportCount = 0;
        bool        bPadAbsent  = false;
        for ( uint32 index = 0; index < WebPadMotionInternal::kMaxReportsPerPoll; ++index )
        {
            const int length = swWebPadMotionTakeReport( arrReport, static_cast<int>( SonyPadProtocol::kBluetoothReportSize ) );
            if ( length <= 0 )
                break;
            const span<const uint8> report{ arrReport, static_cast<size_t>( length ) };
            bPadAbsent = _protocol.isPadAbsent( report );
            if ( _protocol.parseInput( report, state ) )
            {
                rateSum._x += state._sensorGyro._x;
                rateSum._y += state._sensorGyro._y;
                rateSum._z += state._sensorGyro._z;
                ++reportCount;
            }
        }
        if ( bWanted == false || bPadAbsent )
        {
            pad.setSensorGyro( float3{} );
            return;
        }
        if ( reportCount > 0 )
        {
            const float32 inverse = 1.0f / static_cast<float32>( reportCount );
            pad.setSensorGyro( float3{ rateSum._x * inverse, rateSum._y * inverse, rateSum._z * inverse } );
        }
    }
} // namespace sw

#endif
