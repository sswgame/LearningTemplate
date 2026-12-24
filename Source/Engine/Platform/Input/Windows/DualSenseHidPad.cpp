#include "pch.h"

#include "Engine/Platform/Input/Windows/DualSenseHidPad.h"

#include "Core/Log/Logger.h"
#include "Core/Module/DynamicLibrary.h"

// windows.h(PlatformOSHeaders) 뒤에 와야 한다
#include <hidsdi.h>
#include <setupapi.h>

namespace sw
{
    namespace
    {
        struct DualSenseHidPadInternal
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
        };
    } // namespace

    DualSenseHidPad::DualSenseHidPad()
        : _device{ INVALID_HANDLE_VALUE }
        , _readEvent{ nullptr }
        , _overlapped{}
        , _buffer{}
        , _calibration{}
        , _state{}
        , _bBluetooth{ SW_FALSE }
        , _bReadPending{ SW_FALSE }
        , _bOpenFailureLogged{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    DualSenseHidPad::~DualSenseHidPad()
    {
        close();
    }

    bool DualSenseHidPad::open()
    {
        const DualSenseHidPadInternal::API& api = DualSenseHidPadInternal::getAPI();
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

    bool DualSenseHidPad::openPath( const wchar_t* pPath )
    {
        const DualSenseHidPadInternal::API& api    = DualSenseHidPadInternal::getAPI();
        const HANDLE                        device = CreateFileW( pPath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr );
        if ( device == INVALID_HANDLE_VALUE )
            return false; // 키보드처럼 다른 프로세스가 배타로 쥔 HID 는 열리지 않는다

        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof( attributes );

        const bool bDualSense = api._pfnGetAttributes( device, &attributes ) != FALSE && attributes.VendorID == DualSenseCalibration::kVendorID &&
                                ( attributes.ProductID == DualSenseCalibration::kProductID || attributes.ProductID == DualSenseCalibration::kEdgeID );

        PHIDP_PREPARSED_DATA pReportData = nullptr;
        if ( bDualSense == false || api._pfnGetPreparsedData( device, &pReportData ) == FALSE )
        {
            CloseHandle( device );
            return false;
        }
        HIDP_CAPS  caps{};
        const bool bCaps = api._pfnGetCaps( pReportData, &caps ) == HIDP_STATUS_SUCCESS;
        api._pfnFreePreparsedData( pReportData );

        // 보정 보고를 읽으면 블루투스 패드가 모션이 든 0x31 보고로 바꾼다(hid-playstation)
        vector<uint8> feature( bCaps ? caps.FeatureReportByteLength : 0, 0 );
        bool          bScaleRead = false;
        if ( feature.size() >= DualSenseCalibration::kReportSize )
        {
            feature[0] = DualSenseCalibration::kReportID;
            bScaleRead = api._pfnGetFeature( device, feature.data(), static_cast<ULONG>( feature.size() ) ) != FALSE &&
                         DualSenseCalibration::parse( span<const uint8>{ feature.data(), feature.size() }, _calibration );
        }
        const HANDLE readEvent = bScaleRead ? CreateEventW( nullptr, TRUE, FALSE, nullptr ) : nullptr;
        if ( readEvent == nullptr )
        {
            if ( _bOpenFailureLogged == SW_FALSE )
                SW_LOG_ERROR_ID( "DualSenseHidPad.OpenFailed", "DualSense 를 찾았지만 보정 보고를 읽지 못해 쓰지 않습니다" );
            _bOpenFailureLogged = SW_TRUE;
            CloseHandle( device );
            return false;
        }

        _device     = device;
        _readEvent  = readEvent;
        _bBluetooth = caps.InputReportByteLength > DualSenseCalibration::kUsbReportSize ? SW_TRUE : SW_FALSE;
        _state      = DualSenseState{};
        _buffer.assign( caps.InputReportByteLength, 0 );
        if ( requestRead() == false )
        {
            close();
            return false;
        }
        return true;
    }

    void DualSenseHidPad::close()
    {
        if ( _device != INVALID_HANDLE_VALUE )
        {
            if ( _bReadPending == SW_TRUE )
            {
                // 걸어 둔 읽기가 버퍼를 놓을 때까지 기다린 뒤 닫는다
                CancelIoEx( _device, &_overlapped );
                DWORD byteCount = 0;
                GetOverlappedResult( _device, &_overlapped, &byteCount, TRUE );
                _bReadPending = SW_FALSE;
            }
            CloseHandle( _device );
            _device = INVALID_HANDLE_VALUE;
        }
        if ( _readEvent != nullptr )
        {
            CloseHandle( _readEvent );
            _readEvent = nullptr;
        }
    }

    bool DualSenseHidPad::requestRead()
    {
        ResetEvent( _readEvent );
        _overlapped        = OVERLAPPED{};
        _overlapped.hEvent = _readEvent;
        if ( ReadFile( _device, _buffer.data(), static_cast<DWORD>( _buffer.size() ), nullptr, &_overlapped ) == FALSE && GetLastError() != ERROR_IO_PENDING )
            return false;
        _bReadPending = SW_TRUE;
        return true;
    }

    bool DualSenseHidPad::read( DualSenseState& outState )
    {
        if ( isOpen() == false )
            return false;

        float3 rateSum{};
        uint32 reportCount = 0;
        for ( uint32 index = 0; index < DualSenseHidPadInternal::kMaxReportsPerRead; ++index )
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
            if ( _calibration.parseInput( span<const uint8>{ _buffer.data(), byteCount }, _bBluetooth == SW_TRUE, _state ) )
            {
                rateSum._x += _state._sensorGyro._x;
                rateSum._y += _state._sensorGyro._y;
                rateSum._z += _state._sensorGyro._z;
                ++reportCount;
            }
            if ( requestRead() == false )
                return false;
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
