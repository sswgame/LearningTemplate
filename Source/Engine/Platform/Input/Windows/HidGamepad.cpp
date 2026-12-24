#include "pch.h"

#include "Engine/Platform/Input/Windows/HidGamepad.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Module/DynamicLibrary.h"

// windows.h(PlatformOSHeaders) 뒤에 와야 한다
#include <hidsdi.h>
#include <setupapi.h>

namespace sw
{
    namespace
    {
        struct HidGamepadInternal
        {
            static constexpr uint32 kMaxReportsPerRead = 64;

            /** @brief hid.dll · setupapi.dll 의 함수입니다. 링크 의존을 늘리지 않게 XInput 처럼 처음 쓸 때 불러옵니다. */
            struct API
            {
                bool                                            _bLoaded{ false };
                decltype( &::HidD_GetHidGuid )                  _pfnGetClassGUID{ nullptr };
                decltype( &::HidD_GetAttributes )               _pfnGetAttributes{ nullptr };
                decltype( &::HidD_GetPreparsedData )            _pfnGetPreparsedData{ nullptr };
                decltype( &::HidD_FreePreparsedData )           _pfnFreePreparsedData{ nullptr };
                decltype( &::HidD_GetFeature )                  _pfnGetFeature{ nullptr };
                decltype( &::HidP_GetCaps )                     _pfnGetCaps{ nullptr };
                decltype( &::SetupDiGetClassDevsW )             _pfnGetClassDevs{ nullptr };
                decltype( &::SetupDiEnumDeviceInterfaces )      _pfnEnumDeviceInterfaces{ nullptr };
                decltype( &::SetupDiGetDeviceInterfaceDetailW ) _pfnGetInterfaceDetail{ nullptr };
                decltype( &::SetupDiDestroyDeviceInfoList )     _pfnDestroyDeviceInfoList{ nullptr };
            };

            template <typename TFunction>
            static bool tryResolve( const DynamicLibraryView& library, const utf8* pName, TFunction& outFunction )
            {
                outFunction = reinterpret_cast<TFunction>( library.findSymbol( pName ) );
                return outFunction != nullptr;
            }

            static API loadAPI()
            {
                API            api{};
                DynamicLibrary hidLibrary   = DynamicLibrary::loadSystem( "hid.dll" );
                DynamicLibrary setupLibrary = DynamicLibrary::loadSystem( "setupapi.dll" );
                if ( hidLibrary.isValid() == false || setupLibrary.isValid() == false )
                    return api;
                const DynamicLibraryView hid   = hidLibrary.leakForProcessLifetime();
                const DynamicLibraryView setup = setupLibrary.leakForProcessLifetime();

                bool bAll = tryResolve( hid, "HidD_GetHidGuid", api._pfnGetClassGUID );
                bAll &= tryResolve( hid, "HidD_GetAttributes", api._pfnGetAttributes );
                bAll &= tryResolve( hid, "HidD_GetPreparsedData", api._pfnGetPreparsedData );
                bAll &= tryResolve( hid, "HidD_FreePreparsedData", api._pfnFreePreparsedData );
                bAll &= tryResolve( hid, "HidD_GetFeature", api._pfnGetFeature );
                bAll &= tryResolve( hid, "HidP_GetCaps", api._pfnGetCaps );
                bAll &= tryResolve( setup, "SetupDiGetClassDevsW", api._pfnGetClassDevs );
                bAll &= tryResolve( setup, "SetupDiEnumDeviceInterfaces", api._pfnEnumDeviceInterfaces );
                bAll &= tryResolve( setup, "SetupDiGetDeviceInterfaceDetailW", api._pfnGetInterfaceDetail );
                bAll &= tryResolve( setup, "SetupDiDestroyDeviceInfoList", api._pfnDestroyDeviceInfoList );
                api._bLoaded = bAll;
                return api;
            }

            static const API& getAPI()
            {
                static const API s_api = loadAPI();
                return s_api;
            }

            /** @brief 걸어 둔 겹친 I/O 가 버퍼를 놓을 때까지 기다립니다. */
            static void cancelPending( HANDLE device, OVERLAPPED& overlapped )
            {
                CancelIoEx( device, &overlapped );
                DWORD byteCount = 0;
                GetOverlappedResult( device, &overlapped, &byteCount, TRUE );
            }
        };
    } // namespace

    HidGamepad::HidGamepad()
        : _arrChannel{}
        , _sony{}
        , _channelCount{ 0 }
        , _kind{ Kind::Sony }
        , _bSonyState{ SW_FALSE }
        , _bOpenFailureLogged{ SW_FALSE }
    {
    }

    HidGamepad::~HidGamepad()
    {
        close();
    }

    bool HidGamepad::isReady() const
    {
        if ( _kind == Kind::Sony )
            return isOpen() && _bSonyState == SW_TRUE;
        for ( uint32 index = 0; index < _channelCount; ++index )
        {
            if ( _arrChannel[index]._switch.isReady() == false )
                return false;
        }
        return isOpen();
    }

    bool HidGamepad::isComplete() const
    {
        if ( _channelCount == 0 )
            return false;
        const bool bJoyCon = _kind == Kind::Switch && _arrChannel[0]._switch.getKind() != SwitchPadKind::Pro;
        return bJoyCon == false || _channelCount == kMaxChannelCount;
    }

    bool HidGamepad::open()
    {
        const HidGamepadInternal::API& api = HidGamepadInternal::getAPI();
        if ( api._bLoaded == false )
            return false;
        close();

        ::GUID hidGUID{}; // sw::GUID 와 이름이 겹친다
        api._pfnGetClassGUID( &hidGUID );
        const HDEVINFO deviceList = api._pfnGetClassDevs( &hidGUID, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE );
        if ( deviceList == INVALID_HANDLE_VALUE )
            return false;

        vector<uint8> detailBytes;
        for ( DWORD index = 0; isComplete() == false; ++index )
        {
            SP_DEVICE_INTERFACE_DATA interfaceData{};
            interfaceData.cbSize = sizeof( interfaceData );
            if ( api._pfnEnumDeviceInterfaces( deviceList, nullptr, &hidGUID, index, &interfaceData ) == FALSE )
                break;

            DWORD detailSize = 0;
            api._pfnGetInterfaceDetail( deviceList, &interfaceData, nullptr, 0, &detailSize, nullptr );
            if ( detailSize < sizeof( SP_DEVICE_INTERFACE_DETAIL_DATA_W ) )
                continue;
            detailBytes.assign( detailSize, 0 );
            SP_DEVICE_INTERFACE_DETAIL_DATA_W* pDetail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>( detailBytes.data() );
            pDetail->cbSize                            = sizeof( SP_DEVICE_INTERFACE_DETAIL_DATA_W );
            if ( api._pfnGetInterfaceDetail( deviceList, &interfaceData, pDetail, detailSize, nullptr, nullptr ) == FALSE )
                continue;
            openPath( pDetail->DevicePath );
        }
        api._pfnDestroyDeviceInfoList( deviceList );
        if ( _channelCount == kMaxChannelCount )
        {
            _arrChannel[0]._switch.setSideways( false );
            _arrChannel[1]._switch.setSideways( false );
        }
        return isOpen();
    }

    void HidGamepad::logOpenFailureOnce( const utf8* pReason )
    {
        if ( _bOpenFailureLogged == SW_FALSE )
            SW_LOG_ERROR_ID( "HidGamepad.OpenFailed", "HID 패드를 찾았지만 쓰지 못합니다: %#", pReason );
        _bOpenFailureLogged = SW_TRUE;
    }

    void HidGamepad::openPath( const wchar_t* pPath )
    {
        const HidGamepadInternal::API& api    = HidGamepadInternal::getAPI();
        const HANDLE                   device = CreateFileW( pPath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr );
        if ( device == INVALID_HANDLE_VALUE )
            return; // 키보드처럼 다른 프로세스가 배타로 쥔 HID 는 열리지 않는다

        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof( attributes );

        optional<SonyPadModel>  sonyModel;
        optional<SwitchPadKind> switchKind;
        if ( api._pfnGetAttributes( device, &attributes ) != FALSE )
        {
            if ( attributes.VendorID == SonyPadProtocol::kVendorID )
                sonyModel = SonyPadProtocol::findModel( attributes.ProductID );
            if ( attributes.VendorID == SwitchPadProtocol::kVendorID )
                switchKind = SwitchPadProtocol::findKind( attributes.ProductID );
        }
        bool bWanted = sonyModel.has_value() || switchKind.has_value();
        if ( _channelCount > 0 )
        {
            const SwitchPadKind first = _arrChannel[0]._switch.getKind();
            bWanted                   = switchKind.has_value() && *switchKind != SwitchPadKind::Pro && *switchKind != first;
        }

        PHIDP_PREPARSED_DATA pReportData = nullptr;
        if ( bWanted == false || api._pfnGetPreparsedData( device, &pReportData ) == FALSE )
        {
            CloseHandle( device );
            return;
        }
        HIDP_CAPS  caps{};
        const bool bCaps = api._pfnGetCaps( pReportData, &caps ) == HIDP_STATUS_SUCCESS;
        api._pfnFreePreparsedData( pReportData );
        if ( bCaps == false )
        {
            logOpenFailureOnce( "HidP_GetCaps 실패" );
            CloseHandle( device );
            return;
        }

        if ( sonyModel.has_value() )
        {
            _sony             = SonyPadProtocol{};
            _sony._model      = *sonyModel;
            _sony._bBluetooth = caps.InputReportByteLength > SonyPadProtocol::kUsbReportSize;
            _sony._bDongle    = attributes.ProductID == SonyPadProtocol::kDualShock4DongleProductID;
            vector<uint8> feature( caps.FeatureReportByteLength, 0 );
            const auto    readFeature = [&api, &feature, device]( uint8 reportID )
            {
                if ( feature.empty() )
                    return false;
                feature[0] = reportID;
                return api._pfnGetFeature( device, feature.data(), static_cast<ULONG>( feature.size() ) ) != FALSE;
            };
            // 패드가 없는 동글은 늘 열거되므로 조용히 지나간다
            const bool bEmptyDongle = _sony._bDongle && ( readFeature( SonyPadProtocol::kPairingReportID ) == false ||
                                                          SonyPadProtocol::hasPairedSerial( span<const uint8>{ feature.data(), feature.size() } ) == false );
            if ( bEmptyDongle )
            {
                CloseHandle( device );
                return;
            }
            // 보정 보고를 읽으면 블루투스 패드가 모션이 든 전체 보고로 바꾼다(hid-playstation)
            const bool bScaleRead = feature.size() >= _sony.getCalibrationReportSize() && readFeature( _sony.getCalibrationReportID() ) &&
                                    _sony.parseCalibration( span<const uint8>{ feature.data(), feature.size() } );
            if ( bScaleRead == false )
            {
                logOpenFailureOnce( "보정 보고를 읽지 못했습니다" );
                CloseHandle( device );
                return;
            }
        }

        Channel& channel    = _arrChannel[_channelCount];
        channel._device     = device;
        channel._readEvent  = CreateEventW( nullptr, TRUE, FALSE, nullptr );
        channel._writeEvent = CreateEventW( nullptr, TRUE, FALSE, nullptr );
        channel._state      = HidPadState{};
        channel._buffer.assign( caps.InputReportByteLength, 0 );
        channel._writeBuffer.assign( caps.OutputReportByteLength, 0 );
        if ( switchKind.has_value() )
            channel._switch.reset( *switchKind );
        const bool bEvents = channel._readEvent != nullptr && channel._writeEvent != nullptr;
        if ( bEvents == false || requestRead( channel ) == false )
        {
            closeChannel( channel );
            return;
        }
        _kind = sonyModel.has_value() ? Kind::Sony : Kind::Switch;
        ++_channelCount;
    }

    void HidGamepad::closeChannel( Channel& channel )
    {
        if ( channel._device != INVALID_HANDLE_VALUE )
        {
            if ( channel._bReadPending )
                HidGamepadInternal::cancelPending( channel._device, channel._overlapped );
            if ( channel._bWritePending )
                HidGamepadInternal::cancelPending( channel._device, channel._writeOverlapped );
            channel._bReadPending  = false;
            channel._bWritePending = false;
            CloseHandle( channel._device );
            channel._device = INVALID_HANDLE_VALUE;
        }
        if ( channel._readEvent != nullptr )
        {
            CloseHandle( channel._readEvent );
            channel._readEvent = nullptr;
        }
        if ( channel._writeEvent != nullptr )
        {
            CloseHandle( channel._writeEvent );
            channel._writeEvent = nullptr;
        }
    }

    void HidGamepad::close()
    {
        for ( Channel& channel : _arrChannel )
        {
            closeChannel( channel );
        }
        _channelCount = 0;
        _bSonyState   = SW_FALSE;
    }

    bool HidGamepad::requestRead( Channel& channel )
    {
        ResetEvent( channel._readEvent );
        channel._overlapped        = OVERLAPPED{};
        channel._overlapped.hEvent = channel._readEvent;
        if ( ReadFile( channel._device, channel._buffer.data(), static_cast<DWORD>( channel._buffer.size() ), nullptr, &channel._overlapped ) == FALSE &&
             GetLastError() != ERROR_IO_PENDING )
            return false;
        channel._bReadPending = true;
        return true;
    }

    bool HidGamepad::writeCommand( Channel& channel, float32 deltaTime )
    {
        if ( channel._bWritePending )
        {
            DWORD byteCount = 0;
            if ( GetOverlappedResult( channel._device, &channel._writeOverlapped, &byteCount, FALSE ) == FALSE )
                return GetLastError() == ERROR_IO_INCOMPLETE;
            channel._bWritePending = false;
        }

        uint8        arrCommand[SwitchPadProtocol::kMaxCommandSize];
        const uint32 size = channel._switch.takeCommand( deltaTime, span<uint8>{ arrCommand, SwitchPadProtocol::kMaxCommandSize } );
        if ( size == 0 )
            return true;
        if ( channel._writeBuffer.size() < size )
            return false;
        // HID 쓰기는 장치의 출력 보고 길이 그대로여야 한다
        for ( uint32 index = 0; index < channel._writeBuffer.size(); ++index )
        {
            channel._writeBuffer[index] = index < size ? arrCommand[index] : 0;
        }
        ResetEvent( channel._writeEvent );
        channel._writeOverlapped        = OVERLAPPED{};
        channel._writeOverlapped.hEvent = channel._writeEvent;
        if ( WriteFile( channel._device, channel._writeBuffer.data(), static_cast<DWORD>( channel._writeBuffer.size() ), nullptr, &channel._writeOverlapped ) == FALSE &&
             GetLastError() != ERROR_IO_PENDING )
        {
            // 블루투스 패드에는 USB 명령(0x80)의 출력 보고가 없다 — 답이 없는 것으로 두고 초기화가 넘어가게 한다
            constexpr uint8 kUsbCommandReportID = 0x80;
            return arrCommand[0] == kUsbCommandReportID;
        }
        channel._bWritePending = true;
        return true;
    }

    bool HidGamepad::readChannel( Channel& channel, float32 deltaTime, HidPadState& outState )
    {
        float3 rateSum{};
        uint32 reportCount = 0;
        for ( uint32 index = 0; index < HidGamepadInternal::kMaxReportsPerRead; ++index )
        {
            DWORD byteCount = 0;
            if ( GetOverlappedResult( channel._device, &channel._overlapped, &byteCount, FALSE ) == FALSE )
            {
                if ( GetLastError() == ERROR_IO_INCOMPLETE )
                    break;
                channel._bReadPending = false;
                return false;
            }
            channel._bReadPending = false;
            const span<const uint8> report{ channel._buffer.data(), byteCount };
            if ( _kind == Kind::Sony && _sony.isPadAbsent( report ) )
                return false;
            const bool bState = _kind == Kind::Sony ? _sony.parseInput( report, channel._state ) : channel._switch.parseInput( report, channel._state );
            if ( bState )
            {
                rateSum._x += channel._state._sensorGyro._x;
                rateSum._y += channel._state._sensorGyro._y;
                rateSum._z += channel._state._sensorGyro._z;
                ++reportCount;
                _bSonyState = _kind == Kind::Sony ? SW_TRUE : SW_FALSE;
            }
            if ( requestRead( channel ) == false )
                return false;
        }

        if ( _kind == Kind::Switch )
        {
            if ( writeCommand( channel, deltaTime ) == false )
                return false;
            if ( channel._switch.hasFailed() )
            {
                logOpenFailureOnce( "Switch 패드가 초기화에 답하지 않습니다" );
                return false;
            }
        }

        outState = channel._state;
        if ( reportCount > 0 )
        {
            const float32 inverse = 1.0f / static_cast<float32>( reportCount );
            outState._sensorGyro  = float3{ rateSum._x * inverse, rateSum._y * inverse, rateSum._z * inverse };
        }
        return true;
    }

    bool HidGamepad::read( float32 deltaTime, HidPadState& outState )
    {
        if ( isOpen() == false )
            return false;

        HidPadState arrState[kMaxChannelCount]{};
        for ( uint32 index = 0; index < _channelCount; ++index )
        {
            if ( readChannel( _arrChannel[index], deltaTime, arrState[index] ) == false )
                return false;
        }
        if ( _channelCount < kMaxChannelCount )
        {
            outState = arrState[0];
            return true;
        }
        const uint32 leftIndex = _arrChannel[0]._switch.getKind() == SwitchPadKind::JoyConLeft ? 0 : 1;
        outState               = SwitchPadProtocol::mergeJoyConStates( arrState[leftIndex], arrState[1 - leftIndex] );
        return true;
    }

    bool HidGamepad::setVibration( float32 lowFrequency, float32 highFrequency )
    {
        if ( _kind != Kind::Switch )
            return false;
        for ( uint32 index = 0; index < _channelCount; ++index )
        {
            SwitchPadProtocol& protocol = _arrChannel[index]._switch;
            // 좌우 한 쌍이면 왼쪽은 저주파, 오른쪽은 고주파만 낸다(SDL)
            const bool bPair = _channelCount == kMaxChannelCount;
            const bool bLeft = protocol.getKind() == SwitchPadKind::JoyConLeft;
            protocol.setVibration( bPair && bLeft == false ? 0.0f : lowFrequency, bPair && bLeft ? 0.0f : highFrequency );
        }
        return true;
    }
} // namespace sw
