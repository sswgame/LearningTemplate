#include "pch.h"

#include "Engine/Platform/Input/Web/WebPadMotion.h"

#if defined( SW_PLATFORM_WEB )

    #include "Core/Log/Logger.h"

    #include "Engine/Platform/Input/Core/HidPadState.h"
    #include "Engine/Platform/Input/Device/GamepadDevice.h"

extern "C"
{
    int  swWebPadMotionAcquire( int padIndex );
    void swWebPadMotionRelease( int padIndex );
    int  swWebPadMotionIsBluetooth( int padIndex );
    int  swWebPadMotionIsJoyConPair( int padIndex );
    void swWebPadMotionRequestFeature( int padIndex, int reportID );
    int  swWebPadMotionTakeFeature( int padIndex, uint8* pBuffer, int capacity );
    int  swWebPadMotionTakeReport( int padIndex, uint8* pBuffer, int capacity );
    void swWebPadMotionSendReport( int padIndex, const uint8* pBytes, int size );
}

namespace sw
{
    namespace
    {
        struct WebPadMotionInternal
        {
            static constexpr uint32 kMaxReportsPerPoll = 64;
            static constexpr uint32 kVendorShift       = 16; ///< `swWebPadMotionAcquire` 의 값에서 vendor 가 놓인 자리
            static constexpr uint32 kProductMask       = 0xFFFF;
        };
    } // namespace

    WebPadMotion::WebPadMotion( uint32 padIndex )
        : _sony{}
        , _switch{}
        , _padIndex{ padIndex }
        , _stage{ AsyncLoadState::Idle }
        , _bSwitch{ SW_FALSE }
    {
    }

    void WebPadMotion::poll( GamepadDevice& pad, float32 deltaTime, bool bWanted )
    {
        // 원하지 않는 동안에는 WebHID 를 건드리지 않는다(선택 창 리스너도 달지 않는다)
        const bool bUnused = bWanted == false && _stage == AsyncLoadState::Idle;
        if ( bUnused )
            return;
        const int deviceID = swWebPadMotionAcquire( static_cast<int>( _padIndex ) );
        if ( deviceID == 0 )
        {
            reset( pad );
            return;
        }
        switch ( _stage )
        {
            case AsyncLoadState::Idle:
            {
                startProtocol( static_cast<uint32>( deviceID ) );
                break;
            }
            case AsyncLoadState::Pending:
            {
                finishCalibration();
                break;
            }
            case AsyncLoadState::Ready:
            {
                readReports( pad, deltaTime, bWanted );
                break;
            }
            case AsyncLoadState::Failed:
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
        if ( _stage == AsyncLoadState::Ready )
            pad.setSensorGyro( float3{} );
        _stage = AsyncLoadState::Idle;
    }

    void WebPadMotion::startProtocol( uint32 deviceID )
    {
        using Internal         = WebPadMotionInternal;
        const uint16 vendorID  = static_cast<uint16>( deviceID >> Internal::kVendorShift );
        const uint16 productID = static_cast<uint16>( deviceID & Internal::kProductMask );
        if ( vendorID == SwitchPadProtocol::kVendorID )
        {
            const optional<SwitchPadType> type = SwitchPadProtocol::findType( productID );
            if ( type.has_value() == false )
            {
                _stage = AsyncLoadState::Failed;
                return;
            }
            // 한 짝은 가로로, 브라우저가 좌우를 합친 패드는 세로로 쥔 자리다
            _switch.reset( *type );
            if ( swWebPadMotionIsJoyConPair( static_cast<int>( _padIndex ) ) != 0 )
                _switch.setSideways( false );
            _bSwitch = SW_TRUE;
            _stage   = AsyncLoadState::Ready;
            return;
        }

        const optional<SonyPadModel> model = SonyPadProtocol::findModel( productID );
        if ( vendorID != SonyPadProtocol::kVendorID || model.has_value() == false )
        {
            _stage = AsyncLoadState::Failed;
            return;
        }
        _sony             = SonyPadProtocol{};
        _sony._model      = *model;
        _sony._bBluetooth = swWebPadMotionIsBluetooth( static_cast<int>( _padIndex ) ) != 0;
        _sony._bDongle    = productID == SonyPadProtocol::kDualShock4DongleProductID;
        _bSwitch          = SW_FALSE;
        // 블루투스 패드는 이 보고를 읽으면 모션이 든 전체 보고로 바꾼다
        swWebPadMotionRequestFeature( static_cast<int>( _padIndex ), _sony.getCalibrationReportID() );
        _stage = AsyncLoadState::Pending;
    }

    void WebPadMotion::finishCalibration()
    {
        uint8        arrReport[SonyPadProtocol::kBluetoothReportSize]{};
        const uint32 reportSize = _sony.getCalibrationReportSize();
        const int    length     = swWebPadMotionTakeFeature( static_cast<int>( _padIndex ), arrReport, static_cast<int>( reportSize ) );
        if ( length == 0 )
            return; // 아직 답이 없다
        // 명세는 receiveFeatureReport 의 첫 바이트가 보고 ID 인지 정하지 않는다("may be") — 한 바이트 짧으면 ID 가 빠진 것이라 붙인다
        if ( length > 0 && static_cast<uint32>( length ) + 1 == reportSize )
        {
            for ( uint32 index = reportSize - 1; index > 0; --index )
            {
                arrReport[index] = arrReport[index - 1];
            }
            arrReport[0] = _sony.getCalibrationReportID();
        }
        if ( length > 0 && _sony.parseCalibration( span<const uint8>{ arrReport, reportSize } ) )
        {
            _stage = AsyncLoadState::Ready;
            return;
        }
        SW_LOG_ERROR_ID( "WebPadMotion.CalibrationFailed", "패드 %# 의 자이로 보정 보고를 읽지 못했습니다", _padIndex );
        _stage = AsyncLoadState::Failed;
    }

    void WebPadMotion::readReports( GamepadDevice& pad, float32 deltaTime, bool bWanted )
    {
        uint8       arrReport[SonyPadProtocol::kBluetoothReportSize]{};
        HidPadState state{};
        float3      rateSum{};
        uint32      reportCount = 0;
        bool        bPadAbsent  = false;
        for ( uint32 index = 0; index < WebPadMotionInternal::kMaxReportsPerPoll; ++index )
        {
            const int length = swWebPadMotionTakeReport( static_cast<int>( _padIndex ), arrReport, static_cast<int>( SonyPadProtocol::kBluetoothReportSize ) );
            if ( length <= 0 )
                break;
            const span<const uint8> report{ arrReport, static_cast<size_t>( length ) };
            bPadAbsent        = _bSwitch == SW_FALSE && _sony.isPadAbsent( report );
            const bool bState = _bSwitch == SW_TRUE ? _switch.parseInput( report, state ) : _sony.parseInput( report, state );
            if ( bState )
            {
                rateSum._x += state._sensorGyro._x;
                rateSum._y += state._sensorGyro._y;
                rateSum._z += state._sensorGyro._z;
                ++reportCount;
            }
        }
        if ( _bSwitch == SW_TRUE )
        {
            // 초기화 답은 위 `parseInput` 이 받아 다음 단계로 넘겼다. 이번에 보낼 명령이 있으면 보낸다
            uint8        arrCommand[SwitchPadProtocol::kMaxCommandSize];
            const uint32 size = _switch.takeCommand( deltaTime, span<uint8>{ arrCommand, SwitchPadProtocol::kMaxCommandSize } );
            if ( size > 0 )
                swWebPadMotionSendReport( static_cast<int>( _padIndex ), arrCommand, static_cast<int>( size ) );
            if ( _switch.hasFailed() )
            {
                SW_LOG_ERROR_ID( "WebPadMotion.SwitchInitFailed", "패드 %# 의 Switch 컨트롤러가 초기화에 답하지 않아 자이로를 읽지 못합니다", _padIndex );
                pad.setSensorGyro( float3{} );
                _stage = AsyncLoadState::Failed;
                return;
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
