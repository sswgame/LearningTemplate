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
        : _device{ INVALID_HANDLE_VALUE }
        , _readEvent{ nullptr }
        , _writeEvent{ nullptr }
        , _overlapped{}
        , _writeOverlapped{}
        , _buffer{}
        , _writeBuffer{}
        , _sony{}
        , _switch{}
        , _state{}
        , _kind{ Kind::Sony }
        , _bReadPending{ SW_FALSE }
        , _bWritePending{ SW_FALSE }
        , _bOpenFailureLogged{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    HidGamepad::~HidGamepad()
    {
        close();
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
        bool          bOpened = false;
        for ( DWORD index = 0; bOpened == false; ++index )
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
            bOpened = openPath( pDetail->DevicePath );
        }
        api._pfnDestroyDeviceInfoList( deviceList );
        return bOpened;
    }

    void HidGamepad::logOpenFailureOnce( const utf8* pReason )
    {
        if ( _bOpenFailureLogged == SW_FALSE )
            SW_LOG_ERROR_ID( "HidGamepad.OpenFailed", "HID 패드를 찾았지만 쓰지 못합니다: %#", pReason );
        _bOpenFailureLogged = SW_TRUE;
    }

    bool HidGamepad::openPath( const wchar_t* pPath )
    {
        const HidGamepadInternal::API& api    = HidGamepadInternal::getAPI();
        const HANDLE                   device = CreateFileW( pPath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr );
        if ( device == INVALID_HANDLE_VALUE )
            return false; // 키보드처럼 다른 프로세스가 배타로 쥔 HID 는 열리지 않는다

        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof( attributes );

        optional<SonyPadModel> sonyModel;
        bool                   bSwitch = false;
        if ( api._pfnGetAttributes( device, &attributes ) != FALSE )
        {
            if ( attributes.VendorID == SonyPadProtocol::kVendorID )
                sonyModel = SonyPadProtocol::findModel( attributes.ProductID );
            bSwitch = attributes.VendorID == SwitchPadProtocol::kVendorID && attributes.ProductID == SwitchPadProtocol::kProductID;
        }

        PHIDP_PREPARSED_DATA pReportData = nullptr;
        const bool           bKnownPad   = sonyModel.has_value() || bSwitch;
        if ( bKnownPad == false || api._pfnGetPreparsedData( device, &pReportData ) == FALSE )
        {
            CloseHandle( device );
            return false;
        }
        HIDP_CAPS  caps{};
        const bool bCaps = api._pfnGetCaps( pReportData, &caps ) == HIDP_STATUS_SUCCESS;
        api._pfnFreePreparsedData( pReportData );
        if ( bCaps == false )
        {
            logOpenFailureOnce( "HidP_GetCaps 실패" );
            CloseHandle( device );
            return false;
        }

        if ( sonyModel.has_value() )
        {
            _kind             = Kind::Sony;
            _sony             = SonyPadProtocol{};
            _sony._model      = *sonyModel;
            _sony._bBluetooth = caps.InputReportByteLength > SonyPadProtocol::kUsbReportSize;
            // 보정 보고를 읽으면 블루투스 패드가 모션이 든 전체 보고로 바꾼다(hid-playstation)
            vector<uint8> feature( caps.FeatureReportByteLength, 0 );
            bool          bScaleRead = false;
            if ( feature.size() >= _sony.getCalibrationReportSize() )
            {
                feature[0] = _sony.getCalibrationReportID();
                bScaleRead = api._pfnGetFeature( device, feature.data(), static_cast<ULONG>( feature.size() ) ) != FALSE &&
                             _sony.parseCalibration( span<const uint8>{ feature.data(), feature.size() } );
            }
            if ( bScaleRead == false )
            {
                logOpenFailureOnce( "보정 보고를 읽지 못했습니다" );
                CloseHandle( device );
                return false;
            }
        }
        else
        {
            _kind = Kind::Switch;
            _switch.reset();
        }

        _readEvent  = CreateEventW( nullptr, TRUE, FALSE, nullptr );
        _writeEvent = CreateEventW( nullptr, TRUE, FALSE, nullptr );
        _device     = device;
        _state      = HidPadState{};
        _buffer.assign( caps.InputReportByteLength, 0 );
        _writeBuffer.assign( caps.OutputReportByteLength, 0 );
        const bool bEvents = _readEvent != nullptr && _writeEvent != nullptr;
        if ( bEvents == false || requestRead() == false )
        {
            close();
            return false;
        }
        return true;
    }

    void HidGamepad::close()
    {
        if ( _device != INVALID_HANDLE_VALUE )
        {
            if ( _bReadPending == SW_TRUE )
                HidGamepadInternal::cancelPending( _device, _overlapped );
            if ( _bWritePending == SW_TRUE )
                HidGamepadInternal::cancelPending( _device, _writeOverlapped );
            _bReadPending  = SW_FALSE;
            _bWritePending = SW_FALSE;
            CloseHandle( _device );
            _device = INVALID_HANDLE_VALUE;
        }
        if ( _readEvent != nullptr )
        {
            CloseHandle( _readEvent );
            _readEvent = nullptr;
        }
        if ( _writeEvent != nullptr )
        {
            CloseHandle( _writeEvent );
            _writeEvent = nullptr;
        }
    }

    bool HidGamepad::requestRead()
    {
        ResetEvent( _readEvent );
        _overlapped        = OVERLAPPED{};
        _overlapped.hEvent = _readEvent;
        if ( ReadFile( _device, _buffer.data(), static_cast<DWORD>( _buffer.size() ), nullptr, &_overlapped ) == FALSE && GetLastError() != ERROR_IO_PENDING )
            return false;
        _bReadPending = SW_TRUE;
        return true;
    }

    bool HidGamepad::writeCommand( float32 deltaTime )
    {
        if ( _bWritePending == SW_TRUE )
        {
            DWORD byteCount = 0;
            if ( GetOverlappedResult( _device, &_writeOverlapped, &byteCount, FALSE ) == FALSE )
                return GetLastError() == ERROR_IO_INCOMPLETE;
            _bWritePending = SW_FALSE;
        }

        uint8        arrCommand[SwitchPadProtocol::kMaxCommandSize];
        const uint32 size = _switch.takeCommand( deltaTime, span<uint8>{ arrCommand, SwitchPadProtocol::kMaxCommandSize } );
        if ( size == 0 )
            return true;
        if ( _writeBuffer.size() < size )
            return false;
        // HID 쓰기는 장치의 출력 보고 길이 그대로여야 한다
        for ( uint32 index = 0; index < _writeBuffer.size(); ++index )
        {
            _writeBuffer[index] = index < size ? arrCommand[index] : 0;
        }
        ResetEvent( _writeEvent );
        _writeOverlapped        = OVERLAPPED{};
        _writeOverlapped.hEvent = _writeEvent;
        if ( WriteFile( _device, _writeBuffer.data(), static_cast<DWORD>( _writeBuffer.size() ), nullptr, &_writeOverlapped ) == FALSE && GetLastError() != ERROR_IO_PENDING )
            return false;
        _bWritePending = SW_TRUE;
        return true;
    }

    bool HidGamepad::read( float32 deltaTime, HidPadState& outState )
    {
        if ( isOpen() == false )
            return false;

        float3 rateSum{};
        uint32 reportCount = 0;
        for ( uint32 index = 0; index < HidGamepadInternal::kMaxReportsPerRead; ++index )
        {
            DWORD byteCount = 0;
            if ( GetOverlappedResult( _device, &_overlapped, &byteCount, FALSE ) == FALSE )
            {
                if ( GetLastError() == ERROR_IO_INCOMPLETE )
                    break;
                _bReadPending = SW_FALSE;
                return false;
            }
            _bReadPending = SW_FALSE;
            const span<const uint8> report{ _buffer.data(), byteCount };
            const bool              bState = _kind == Kind::Sony ? _sony.parseInput( report, _state ) : _switch.parseInput( report, _state );
            if ( bState )
            {
                rateSum._x += _state._sensorGyro._x;
                rateSum._y += _state._sensorGyro._y;
                rateSum._z += _state._sensorGyro._z;
                ++reportCount;
            }
            if ( requestRead() == false )
                return false;
        }

        if ( _kind == Kind::Switch )
        {
            if ( writeCommand( deltaTime ) == false )
                return false;
            if ( _switch.hasFailed() )
            {
                logOpenFailureOnce( "Switch 패드가 초기화에 답하지 않습니다" );
                return false;
            }
        }

        outState = _state;
        if ( reportCount > 0 )
        {
            const float32 inverse = 1.0f / static_cast<float32>( reportCount );
            outState._sensorGyro  = float3{ rateSum._x * inverse, rateSum._y * inverse, rateSum._z * inverse };
        }
        return true;
    }
} // namespace sw
