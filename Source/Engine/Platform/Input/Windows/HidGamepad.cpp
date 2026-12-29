#include "pch.h"

#include "Engine/Platform/Input/Windows/HidGamepad.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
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
            static constexpr DWORD  kResetWriteTimeout = 50; ///< 닫기 전 끄는 보고가 나가기를 기다리는 시간(ms). 느린 블루투스는 넘기면 취소한다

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

    bool PadClaimTracker::startScan( uint32 slotIndex )
    {
        if ( _seekingSlot.has_value() && *_seekingSlot < slotIndex )
            return false;
        _seekingSlot = slotIndex;
        VectorUtil::removeIf( _listRejected, []( Rejected& rejected )
        {
            --rejected._remainingScanCount;
            return rejected._remainingScanCount == 0;
        } );
        return true;
    }

    void PadClaimTracker::stopSeeking( uint32 slotIndex )
    {
        if ( _seekingSlot.has_value() && *_seekingSlot == slotIndex )
            _seekingSlot.reset();
    }

    optional<uint32> PadClaimTracker::claimXInputUser( uint32 connectedUserMask )
    {
        const uint32 freeMask = connectedUserMask & ~_claimedXInputUserMask;
        for ( uint32 userIndex = 0; userIndex < kMaxGamepadSlot; ++userIndex )
        {
            const uint32 userBit = 1u << userIndex;
            if ( ( freeMask & userBit ) == 0 )
                continue;
            _claimedXInputUserMask |= userBit;
            return userIndex;
        }
        return nullopt;
    }

    void PadClaimTracker::restartSeeking( uint32 slotIndex )
    {
        if ( _seekingSlot.has_value() == false || *_seekingSlot > slotIndex )
            _seekingSlot = slotIndex;
    }

    void PadClaimTracker::releaseXInputUser( uint32 slotIndex, uint32 userIndex )
    {
        _claimedXInputUserMask &= ~( 1u << userIndex );
        restartSeeking( slotIndex );
    }

    bool PadClaimTracker::isAvailable( const wstring& path ) const
    {
        const bool bRejected = VectorUtil::findBy<&Rejected::_path>( _listRejected, path ) != nullptr;
        return bRejected == false && VectorUtil::contains( _listClaimedPath, path ) == false;
    }

    void PadClaimTracker::addClaim( const wstring& path )
    {
        VectorUtil::addUnique( _listClaimedPath, path );
    }

    void PadClaimTracker::removeClaim( uint32 slotIndex, const wstring& path )
    {
        VectorUtil::removeValue( _listClaimedPath, path );
        restartSeeking( slotIndex );
    }

    void PadClaimTracker::addRejected( const wstring& path )
    {
        VectorUtil::upsertBy<&Rejected::_path>( _listRejected, Rejected{ path, kRejectedScanCount } );
    }

    HidGamepad::HidGamepad( uint32 slotIndex, shared_ptr<PadClaimTracker> pClaimTracker )
        : _pClaimTracker{ std::move( pClaimTracker ) }
        , _arrChannel{}
        , _sony{}
        , _slotIndex{ slotIndex }
        , _channelCount{ 0 }
        , _type{ Type::Sony }
        , _bSonyState{ SW_FALSE }
        , _bOpenFailureLogged{ SW_FALSE }
        , _bLost{ SW_FALSE }
    {
        SW_ASSERT( _pClaimTracker != nullptr );
    }

    HidGamepad::~HidGamepad()
    {
        close();
    }

    bool HidGamepad::isReady() const
    {
        if ( _type == Type::Sony )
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
        const bool bJoyCon = _type == Type::Switch && _arrChannel[0]._switch.getType() != SwitchPadType::Pro;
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
        const HidGamepadInternal::API& api = HidGamepadInternal::getAPI();
        const wstring                  path{ pPath };
        if ( _pClaimTracker->isAvailable( path ) == false )
            return; // 다른 칸이 쥔 패드이거나 답하지 않아 건너뛰는 장치다
        ScopedWindowsHandle device{ CreateFileW( pPath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr ) };
        if ( device.isValid() == false )
            return; // 키보드처럼 다른 프로세스가 배타로 쥔 HID 는 열리지 않는다

        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof( attributes );

        optional<SonyPadModel>  sonyModel;
        optional<SwitchPadType> switchType;
        if ( api._pfnGetAttributes( device.get(), &attributes ) != FALSE )
        {
            if ( attributes.VendorID == SonyPadProtocol::kVendorID )
                sonyModel = SonyPadProtocol::findModel( attributes.ProductID );
            if ( attributes.VendorID == SwitchPadProtocol::kVendorID )
                switchType = SwitchPadProtocol::findType( attributes.ProductID );
        }
        bool bWanted = sonyModel.has_value() || switchType.has_value();
        if ( _channelCount > 0 )
            bWanted = switchType.has_value() && SwitchPadProtocol::canPair( _arrChannel[0]._switch.getType(), *switchType );

        PHIDP_PREPARSED_DATA pReportData = nullptr;
        if ( bWanted == false || api._pfnGetPreparsedData( device.get(), &pReportData ) == FALSE )
            return;
        HIDP_CAPS  caps{};
        const bool bCaps = api._pfnGetCaps( pReportData, &caps ) == HIDP_STATUS_SUCCESS;
        api._pfnFreePreparsedData( pReportData );
        if ( bCaps == false )
        {
            logOpenFailureOnce( "HidP_GetCaps 실패" );
            return;
        }

        if ( sonyModel.has_value() )
        {
            _sony             = SonyPadProtocol{};
            _sony._model      = *sonyModel;
            _sony._bBluetooth = caps.InputReportByteLength > SonyPadProtocol::kUsbReportSize;
            _sony._bDongle    = attributes.ProductID == SonyPadProtocol::kDualShock4DongleProductID;
            vector<uint8>           feature( caps.FeatureReportByteLength, 0 );
            const span<const uint8> featureReport{ feature.data(), feature.size() }; // `readFeature` 는 길이를 바꾸지 않고 채운다
            const auto              readFeature = [&api, &feature, &device]( uint8 reportID )
            {
                if ( feature.empty() )
                    return false;
                feature[0] = reportID;
                return api._pfnGetFeature( device.get(), feature.data(), static_cast<ULONG>( feature.size() ) ) != FALSE;
            };
            // 패드가 없는 동글은 늘 열거되므로 조용히 지나간다
            const bool bEmptyDongle = _sony._bDongle && ( readFeature( SonyPadProtocol::kPairingReportID ) == false ||
                                                          SonyPadProtocol::hasPairedSerial( featureReport ) == false );
            if ( bEmptyDongle )
                return;
            // 보정 보고를 읽으면 블루투스 패드가 모션이 든 전체 보고로 바꾼다(hid-playstation)
            const bool bScaleRead = feature.size() >= _sony.getCalibrationReportSize() && readFeature( _sony.getCalibrationReportID() ) &&
                                    _sony.parseCalibration( featureReport );
            if ( bScaleRead == false )
            {
                logOpenFailureOnce( "보정 보고를 읽지 못했습니다" );
                return;
            }
            // DualSense 의 진동 방식은 펌웨어 판이 정한다. 못 읽으면 빈 보고를 넘겨 모든 판이 받는 옛 방식을 쓴다
            const bool bVersionSized = *sonyModel == SonyPadModel::DualSense && feature.size() >= SonyPadProtocol::kVersionReportSize;
            const bool bVersionRead  = bVersionSized && readFeature( SonyPadProtocol::kVersionReportID );
            _sony._bVibrationV2      = SonyPadProtocol::usesVibrationV2( attributes.ProductID, bVersionRead ? featureReport : span<const uint8>{} );
        }

        Channel& channel    = _arrChannel[_channelCount];
        channel._device     = std::move( device );
        channel._readEvent  = ScopedWindowsHandle{ CreateEventW( nullptr, TRUE, FALSE, nullptr ) };
        channel._writeEvent = ScopedWindowsHandle{ CreateEventW( nullptr, TRUE, FALSE, nullptr ) };
        channel._state      = HidPadState{};
        channel._buffer.assign( caps.InputReportByteLength, 0 );
        channel._writeBuffer.assign( caps.OutputReportByteLength, 0 );
        if ( switchType.has_value() )
            channel._switch.reset( *switchType );
        const bool bEvents = channel._readEvent.isValid() && channel._writeEvent.isValid();
        if ( bEvents == false || requestRead( channel ) == false )
        {
            closeChannel( channel );
            return;
        }
        channel._path = path;
        _pClaimTracker->addClaim( path );
        _type = sonyModel.has_value() ? Type::Sony : Type::Switch;
        ++_channelCount;
    }

    void HidGamepad::closeChannel( Channel& channel )
    {
        if ( channel._device.isValid() )
        {
            if ( channel._bReadPending )
                HidGamepadInternal::cancelPending( channel._device.get(), channel._overlapped );
            if ( channel._bWritePending )
                HidGamepadInternal::cancelPending( channel._device.get(), channel._writeOverlapped );
            channel._bReadPending  = false;
            channel._bWritePending = false;
        }
        if ( channel._path.empty() == false )
            _pClaimTracker->removeClaim( _slotIndex, channel._path );
        channel._path.clear();
        channel._device.reset();
        channel._readEvent.reset();
        channel._writeEvent.reset();
    }

    void HidGamepad::writeResetReport( Channel& channel )
    {
        uint8        arrReport[SonyPadProtocol::kMaxOutputReportSize];
        const uint32 size = _sony.takeResetReport( span<uint8>{ arrReport, SonyPadProtocol::kMaxOutputReportSize } );
        if ( size == 0 )
            return;
        if ( channel._bWritePending )
            HidGamepadInternal::cancelPending( channel._device.get(), channel._writeOverlapped );
        channel._bWritePending = false;
        // 끄는 보고가 나가야 닫는다. 시한을 넘긴 쓰기는 `closeChannel` 이 취소한다
        if ( startWrite( channel, span<const uint8>{ arrReport, size } ) )
            WaitForSingleObject( channel._writeEvent.get(), HidGamepadInternal::kResetWriteTimeout );
    }

    void HidGamepad::close()
    {
        // 뽑힌 장치에는 쓸 수 없다 — 살아 있는 Sony 패드만 진동 · 방아쇠 효과를 끄고 닫는다
        const bool bSendReset = _type == Type::Sony && _channelCount > 0 && _bLost == SW_FALSE;
        if ( bSendReset )
            writeResetReport( _arrChannel[0] );
        for ( Channel& channel : _arrChannel )
        {
            closeChannel( channel );
        }
        _channelCount = 0;
        _bSonyState   = SW_FALSE;
        _bLost        = SW_FALSE;
    }

    bool HidGamepad::requestRead( Channel& channel )
    {
        ResetEvent( channel._readEvent.get() );
        channel._overlapped        = OVERLAPPED{};
        channel._overlapped.hEvent = channel._readEvent.get();
        if ( ReadFile( channel._device.get(), channel._buffer.data(), static_cast<DWORD>( channel._buffer.size() ), nullptr, &channel._overlapped ) == FALSE &&
             GetLastError() != ERROR_IO_PENDING )
            return false;
        channel._bReadPending = true;
        return true;
    }

    bool HidGamepad::startWrite( Channel& channel, span<const uint8> bytes )
    {
        if ( channel._writeBuffer.size() < bytes.size() )
            return false;
        // HID 쓰기는 장치의 출력 보고 길이 그대로여야 한다
        for ( size_t index = 0; index < channel._writeBuffer.size(); ++index )
        {
            channel._writeBuffer[index] = index < bytes.size() ? bytes[index] : uint8{ 0 };
        }
        ResetEvent( channel._writeEvent.get() );
        channel._writeOverlapped        = OVERLAPPED{};
        channel._writeOverlapped.hEvent = channel._writeEvent.get();
        if ( WriteFile( channel._device.get(), channel._writeBuffer.data(), static_cast<DWORD>( channel._writeBuffer.size() ), nullptr, &channel._writeOverlapped ) == FALSE &&
             GetLastError() != ERROR_IO_PENDING )
            return false;
        channel._bWritePending = true;
        return true;
    }

    bool HidGamepad::writeCommand( Channel& channel, float32 deltaTime )
    {
        if ( channel._bWritePending )
        {
            DWORD byteCount = 0;
            if ( GetOverlappedResult( channel._device.get(), &channel._writeOverlapped, &byteCount, FALSE ) == FALSE )
                return GetLastError() == ERROR_IO_INCOMPLETE;
            channel._bWritePending = false;
        }

        static_assert( SonyPadProtocol::kMaxOutputReportSize >= SwitchPadProtocol::kMaxCommandSize, "명령 버퍼 하나가 두 프로토콜의 출력 보고를 받는다" );
        uint8             arrCommand[SonyPadProtocol::kMaxOutputReportSize];
        const span<uint8> command{ arrCommand, SonyPadProtocol::kMaxOutputReportSize };
        const uint32      size = _type == Type::Sony ? _sony.takeOutputReport( command ) : channel._switch.takeCommand( deltaTime, command );
        if ( size == 0 || startWrite( channel, span<const uint8>{ arrCommand, size } ) )
            return true;
        if ( _type == Type::Sony )
        {
            // 진동 · 방아쇠를 못 내도 입력은 이어 읽는다. 뽑힌 패드라면 다음 읽기가 알린다
            SW_LOG_WARNING_ONCE_ID( "HidGamepad.OutputFailed", "HID 패드에 진동 · 방아쇠 보고를 쓰지 못했습니다(오류 %#)", static_cast<uint32>( GetLastError() ) );
            return true;
        }
        // 블루투스 Switch 패드에는 USB 명령(0x80)의 출력 보고가 없다 — 답이 없는 것으로 두고 초기화가 넘어가게 한다
        constexpr uint8 kUsbCommandReportID = 0x80;
        return arrCommand[0] == kUsbCommandReportID;
    }

    bool HidGamepad::readChannel( Channel& channel, float32 deltaTime, HidPadState& outState )
    {
        float3 rateSum{};
        uint32 reportCount = 0;
        for ( uint32 index = 0; index < HidGamepadInternal::kMaxReportsPerRead; ++index )
        {
            DWORD byteCount = 0;
            if ( GetOverlappedResult( channel._device.get(), &channel._overlapped, &byteCount, FALSE ) == FALSE )
            {
                if ( GetLastError() == ERROR_IO_INCOMPLETE )
                    break;
                channel._bReadPending = false;
                return false;
            }
            channel._bReadPending = false;
            const span<const uint8> report{ channel._buffer.data(), byteCount };
            if ( _type == Type::Sony && _sony.isPadAbsent( report ) )
                return false;
            const bool bState = _type == Type::Sony ? _sony.parseInput( report, channel._state ) : channel._switch.parseInput( report, channel._state );
            if ( bState )
            {
                rateSum._x += channel._state._sensorGyro._x;
                rateSum._y += channel._state._sensorGyro._y;
                rateSum._z += channel._state._sensorGyro._z;
                ++reportCount;
                _bSonyState = _type == Type::Sony ? SW_TRUE : SW_FALSE;
            }
            if ( requestRead( channel ) == false )
                return false;
        }

        if ( writeCommand( channel, deltaTime ) == false )
            return false;
        if ( _type == Type::Switch && channel._switch.hasFailed() )
        {
            // 다음 훑기가 이 장치를 건너뛰어야 뒤에 있는 패드와 그립의 다른 칸이 열린다
            _pClaimTracker->addRejected( channel._path );
            // 충전 그립의 답 없는 칸은 Joy-Con 이 빠진 자리라 오류가 아니다
            if ( channel._switch.getType() != SwitchPadType::ChargingGrip )
                logOpenFailureOnce( "Switch 패드가 초기화에 답하지 않습니다" );
            return false;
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
            {
                _bLost = SW_TRUE;
                return false;
            }
        }
        if ( _channelCount < kMaxChannelCount )
        {
            outState = arrState[0];
            return true;
        }
        const uint32 leftIndex = _arrChannel[0]._switch.getType() == SwitchPadType::JoyConLeft ? 0 : 1;
        outState               = SwitchPadProtocol::mergeJoyConStates( arrState[leftIndex], arrState[1 - leftIndex] );
        return true;
    }

    void HidGamepad::flushOutput( float32 deltaTime )
    {
        // 초기화 중인 Switch 는 답을 읽어야 단계가 넘어간다. 읽지 않으면서 명령만 보내면 답이 없는 것으로 세어 실패한다
        if ( isReady() == false )
            return;
        for ( uint32 index = 0; index < _channelCount; ++index )
        {
            (void)writeCommand( _arrChannel[index], deltaTime ); // 뽑힌 패드라면 다음 읽기가 알린다
        }
    }

    bool HidGamepad::setVibration( float32 lowFrequency, float32 highFrequency )
    {
        if ( _type == Type::Sony )
        {
            _sony.setVibration( lowFrequency, highFrequency );
            return true;
        }
        for ( uint32 index = 0; index < _channelCount; ++index )
        {
            SwitchPadProtocol& protocol = _arrChannel[index]._switch;
            // 좌우 한 쌍이면 왼쪽은 저주파, 오른쪽은 고주파만 낸다(SDL)
            const bool bPair = _channelCount == kMaxChannelCount;
            const bool bLeft = protocol.getType() == SwitchPadType::JoyConLeft;
            protocol.setVibration( bPair && bLeft == false ? 0.0f : lowFrequency, bPair && bLeft ? 0.0f : highFrequency );
        }
        return true;
    }

    bool HidGamepad::setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect )
    {
        const bool bSony = isOpen() && _type == Type::Sony;
        return bSony && _sony.setTriggerEffect( trigger, effect );
    }
} // namespace sw
