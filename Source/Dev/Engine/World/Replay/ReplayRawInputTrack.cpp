#include "pch.h"

#include "Dev/Engine/World/Replay/ReplayRawInputTrack.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"
#include "Engine/World/Replay/ReplayFile.h"

namespace sw
{
    namespace
    {
        struct ReplayRawInputTrackInternal
        {
            static_assert( std::is_trivially_copyable_v<RawInputEvent>, "the raw input chunk writes RawInputEvent as bytes" );
            static_assert( std::is_standard_layout_v<RawInputEvent>, "offsetof below needs a standard layout" );
            /** @brief 덩이 하나의 최소 바이트(프레임 시간 + 이벤트 수)입니다. */
            static constexpr size_t kMinChunkBytes = sizeof( float32 ) + sizeof( uint32 );

            /** @brief 지금 배치의 크기 · 칸 자리(@p _current)와 녹화된 값(@p _recorded)입니다. */
            struct LayoutField
            {
                size_t _current;
                size_t _recorded;
            };
            using KeyData     = decltype( RawInputEvent::_payload._keyData );
            using MouseData   = decltype( RawInputEvent::_payload._mouseData );
            using GamepadData = decltype( RawInputEvent::_payload._gamepadData );
            using TouchData   = decltype( RawInputEvent::_payload._touchData );
            // 덩이는 RawInputEvent 를 바이트 그대로 싣는다. 크기나 칸 자리가 바뀌면 컴파일을 멈춘다. 파일 바이트가 바뀌는 것을 확인하고 기록 값을 고친다(다른 빌드의 녹화는 `ReplayFile` 의 빌드 id 가 거절한다).
            static constexpr LayoutField kArrRecordedLayout[] = {
                { sizeof( RawInputEvent ), 56 },
                { sizeof( RawInputEvent::_payload ), 32 },
                { offsetof( RawInputEvent, _type ), 0 },
                { offsetof( RawInputEvent, _deviceKind ), 1 },
                { offsetof( RawInputEvent, _deviceIndex ), 2 },
                { offsetof( RawInputEvent, _frameFraction ), 8 },
                { offsetof( RawInputEvent, _timeMicroseconds ), 16 },
                { offsetof( RawInputEvent, _payload ), 24 },
                { offsetof( KeyData, _nativeVirtualKey ), 2 },
                { offsetof( MouseData, _rawDelta ), 8 },
                { offsetof( MouseData, _wheelDelta ), 16 },
                { offsetof( MouseData, _button ), 20 },
                { offsetof( GamepadData, _axisIndex ), 2 },
                { offsetof( GamepadData, _axisValue ), 4 },
                { offsetof( TouchData, _pointerIndex ), 8 },
            };

            static constexpr bool matchesRecordedLayout()
            {
                for ( const LayoutField& field : kArrRecordedLayout )
                {
                    if ( field._current != field._recorded )
                        return false;
                }
                return true;
            }

            /**
             * @brief 파일에서 바이트 그대로 읽은 이벤트를 장치에 넣어도 되는지 봅니다.
             * @details 실수 칸의 NaN · 무한대는 장치 상태(패드 축 · 휠 · 원시 이동)를 거쳐 게임플레이로 번진다. 글 칸에 NUL 이 없으면 녹화기(`makeTextInput`)가 쓴 것이 아니다.
             */
            static bool isPlayableEvent( const RawInputEvent& event )
            {
                if ( MathUtil::isFinite( event._frameFraction ) == false )
                    return false;
                switch ( event._type )
                {
                    case RawInputEventKind::MouseWheel:
                    case RawInputEventKind::MouseWheelHorizontal:
                        return MathUtil::isFinite( event._payload._mouseData._wheelDelta );
                    case RawInputEventKind::MouseRawDelta:
                        return MathUtil::isFinite( event._payload._mouseData._rawDelta._x ) && MathUtil::isFinite( event._payload._mouseData._rawDelta._y );
                    case RawInputEventKind::GamepadAxis:
                        return MathUtil::isFinite( event._payload._gamepadData._axisValue );
                    case RawInputEventKind::TextInput:
                    case RawInputEventKind::TextComposition:
                        return event.getText().size() <= RawInputEvent::kMaxTextBytes;
                    // 실수 · 글 칸이 없는 종류다. 정수 칸(키 · 버튼 · 패드 · 손가락 번호)은 장치가 범위를 본다. 새 종류는 여기서 컴파일이 멈춘다(`default` 없음).
                    case RawInputEventKind::None:
                    case RawInputEventKind::KeyDown:
                    case RawInputEventKind::KeyUp:
                    case RawInputEventKind::MouseMove:
                    case RawInputEventKind::MouseButtonDown:
                    case RawInputEventKind::MouseButtonUp:
                    case RawInputEventKind::MouseDoubleClick:
                    case RawInputEventKind::GamepadButtonDown:
                    case RawInputEventKind::GamepadButtonUp:
                    case RawInputEventKind::GamepadConnectionChanged:
                    case RawInputEventKind::FocusGained:
                    case RawInputEventKind::FocusLost:
                    case RawInputEventKind::PointerEntered:
                    case RawInputEventKind::PointerLeft:
                    case RawInputEventKind::TouchDown:
                    case RawInputEventKind::TouchMove:
                    case RawInputEventKind::TouchUp:
                        return true;
                }
                return false; // 파일의 종류 바이트가 열거 밖이다
            }
        };
        static_assert( ReplayRawInputTrackInternal::matchesRecordedLayout(), "raw input chunk layout changed: bump the ReplayFile version" );
    } // namespace

    ReplayRawInputTrack::ReplayRawInputTrack()
        : _listFrame{}
        , _startFrameIndex{ 0 }
        , _maxFrameCount{ 0 }
        , _bRecording{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ReplayRawInputTrack::startRecording( uint32 maxFrameCount )
    {
        if ( maxFrameCount == 0 || maxFrameCount > kMaxFrameCount )
        {
            SW_LOG_ERROR_ID( "Replay.RawInputFrameLimit", "Raw input recording needs a frame limit of 1 .. %# (got %#) - not started", kMaxFrameCount, maxFrameCount );
            return;
        }
        _listFrame.clear();
        _startFrameIndex = 0;
        _maxFrameCount   = maxFrameCount;
        _bRecording      = SW_TRUE;
    }

    void ReplayRawInputTrack::recordFrame( RealSeconds deltaTime, const vector<RawInputEvent>& listEvent )
    {
        if ( _bRecording == SW_FALSE )
            return;

        ReplayRawInputFrame frame{};
        frame._deltaTime    = deltaTime.count();
        frame._listRawEvent = listEvent;
        // 녹화한 이벤트는 재생할 때 다시 가상 이벤트로 표시된다. 파일에는 원래 출처를 남기지 않는다.
        for ( RawInputEvent& event : frame._listRawEvent )
        {
            event._bSynthetic = SW_FALSE;
        }
        _listFrame.push_back( std::move( frame ) );
        if ( _listFrame.size() >= _maxFrameCount )
            stopRecording();
    }

    void ReplayRawInputTrack::stopRecording()
    {
        if ( _bRecording == SW_FALSE )
            return;

        _bRecording = SW_FALSE;
        SW_LOG_INFO_ID( "Replay.RawInputRecorded", "Raw input recording stopped (%# frames)", static_cast<int32>( _listFrame.size() ) );
    }

    void ReplayRawInputTrack::emitFrame( uint32 frameIndex, vector<RawInputEvent>& outListEvent )
    {
        const uint32 recordedIndex = frameIndex + _startFrameIndex;
        if ( recordedIndex >= _listFrame.size() )
            return;
        const vector<RawInputEvent>& listEvent = _listFrame[recordedIndex]._listRawEvent;
        outListEvent.insert( outListEvent.end(), listEvent.begin(), listEvent.end() );
    }

    void ReplayRawInputTrack::seekTo( InputSubsystem& input, uint32 frameIndex )
    {
        const uint32 endIndex = MathUtil::min( frameIndex, getFrameCount() );
        // 원시 이벤트는 누름과 뗌처럼 방향이 있는 전이라 목표 프레임만 다시 넣으면 상태가 틀린다. 처음부터 그 프레임 직전까지 다시 재생한다.
        SW_ASSERT( input.isVirtualInputAttached( *this ) == false ); // 시작 프레임을 바꾸므로 재생 중이면 붙임을 먼저 푼다
        VirtualInputScript prefix;
        vector<float32>    listDeltaSecond;
        listDeltaSecond.reserve( endIndex );
        for ( uint32 index = 0; index < endIndex; ++index )
        {
            for ( const RawInputEvent& event : _listFrame[index]._listRawEvent )
            {
                prefix.addEvent( index, event );
            }
            listDeltaSecond.push_back( _listFrame[index]._deltaTime );
        }
        input.runVirtualFrames( prefix, listDeltaSecond );
        _startFrameIndex = endIndex;
    }

    void ReplayRawInputTrack::writeChunks( ReplayFile& outFile ) const
    {
        for ( uint32 frameIndex = 0; frameIndex < getFrameCount(); ++frameIndex )
        {
            const ReplayRawInputFrame& frame = _listFrame[frameIndex];
            vector<uint8>              bytes;
            bytes.reserve( ReplayRawInputTrackInternal::kMinChunkBytes + frame._listRawEvent.size() * sizeof( RawInputEvent ) );
            ByteOrderCodec::appendFloat32( bytes, frame._deltaTime );
            ByteOrderCodec::appendUint32( bytes, static_cast<uint32>( frame._listRawEvent.size() ) );
            const uint8* const pEventBytes = reinterpret_cast<const uint8*>( frame._listRawEvent.data() );
            bytes.insert( bytes.end(), pEventBytes, pEventBytes + frame._listRawEvent.size() * sizeof( RawInputEvent ) );
            outFile.addChunk( ReplayTrack::RawInput, frameIndex, std::move( bytes ) );
        }
    }

    bool ReplayRawInputTrack::readChunks( const ReplayFile& file, string_view sourceName )
    {
        vector<ReplayRawInputFrame> listFrame;
        for ( const ReplayChunk& chunk : file.getChunks() )
        {
            if ( chunk._track != ReplayTrack::RawInput )
                continue;
            // 프레임 번호는 목록 위치다. 빠지거나 뒤바뀐 덩이는 엉뚱한 프레임에 입력을 낸다.
            ByteReader          reader{ chunk._bytes.data(), chunk._bytes.size() };
            ReplayRawInputFrame frame{};
            frame._deltaTime        = reader.readFloat32();
            const uint32 eventCount = reader.readUint32();
            const bool   bRead      = chunk._tick == listFrame.size() && reader.hasFailed() == false && frame._deltaTime >= 0.0f &&
                                      reader.readPodList( frame._listRawEvent, eventCount ) && reader.getRemainingByteCount() == 0 &&
                                      VectorUtil::allOf( frame._listRawEvent, &ReplayRawInputTrackInternal::isPlayableEvent );
            if ( bRead == false )
            {
                SW_LOG_ERROR_ID( "Replay.RawInputChunkBroken", "Replay '%#': raw input chunk of frame %# is broken (expected frame %#)", sourceName, chunk._tick, static_cast<uint32>( listFrame.size() ) );
                return false;
            }
            listFrame.push_back( std::move( frame ) );
        }
        _listFrame       = std::move( listFrame );
        _startFrameIndex = 0;
        _bRecording      = SW_FALSE;
        return true;
    }

    bool ReplayRawInputTrack::saveToFile( const AbsolutePath& absPath ) const
    {
        const optional<uint64> buildID = ModuleRegistrationHostSubsystem::findThisBuildID();
        if ( buildID.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Replay.NoBuildID", "Replay '%#' is not written: this build has no build id to stamp it with", absPath.str() );
            return false;
        }
        // 파일 쓰기 · 읽기는 `ReplayFile` 의 한 길로 간다. 따로 쓰면 크기 상한을 지나쳐 쓴 파일을 `readFile` 이 거절한다.
        ReplayFile file{ *buildID };
        writeChunks( file );
        const expected<void> written = file.writeFile( absPath );
        if ( written.has_value() == false )
            SW_LOG_ERROR_ID( "Replay.RawInputNotWritten", "Replay '%#' is not written: %#", absPath.str(), written.error() );
        return written.has_value();
    }

    bool ReplayRawInputTrack::loadFromFile( const DiskPath& filePath )
    {
        // 버그 리포트 · 입력 맵 에셋은 바깥 입력이다. 크기를 재기 전에 통째로 읽지 않는다(`ReplayFile::kMaxFileBytes`).
        ReplayFile file;
        if ( file.readFile( filePath, nullopt ) == false ) // 빌드 id 를 대조하지 않는다
            return false;
        const optional<uint64> buildID = ModuleRegistrationHostSubsystem::findThisBuildID();
        if ( buildID.has_value() == false || *buildID != file.getBuildID() )
            SW_LOG_WARNING_ID( "Replay.RawInputOtherBuild", "Replay '%#' was recorded by another build - the raw input plays, the game may answer it differently", filePath.str() );
        return readChunks( file, filePath.str() );
    }

    void ReplayRawInputTrack::clear()
    {
        _listFrame.clear();
        _startFrameIndex = 0;
        _maxFrameCount   = 0;
        _bRecording      = SW_FALSE;
    }

    float32 ReplayRawInputTrack::getTotalDuration() const
    {
        float32 totalSec = 0.0f;
        for ( const ReplayRawInputFrame& frame : _listFrame )
        {
            totalSec += frame._deltaTime;
        }
        return totalSec;
    }
} // namespace sw
