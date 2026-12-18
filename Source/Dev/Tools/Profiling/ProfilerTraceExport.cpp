#include "pch.h"

#include "Dev/Tools/Profiling/ProfilerTraceExport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

#if !defined( SW_SHIPPING )

    #include "Core/Container/unordered_map.h"
    #include "Core/Encoding/HexUtil.h"
    #include "Core/File/FileUtil.h"
    #include "Core/File/ProcessRoots.h"
    #include "Core/Memory/Memory.h"
    #include "Core/Process/Process.h"
    #include "Core/Serialization/JSONWriter.h"
    #include "Core/Time/IClock.h"
    #include "Core/Time/MonotonicClock.h"
    #include "Core/Time/WallClock.h"

    #include "Engine/Content/AssetPaths.h"
    #include "Engine/Serialization/JSON/JSONDocument.h"

namespace sw
{
    namespace
    {
        /** @brief 시각은 나노초를 마이크로초(소수 셋째 자리까지)로 쓴다 — `valueFixedPoint( nanos, 이것 )`, 실수를 거치지 않는다. */
        constexpr uint32 kTraceMicrosecondDigits = 3;

        /** @brief 이름 메타 이벤트 `{"name":…,"ph":"M","pid":…,"tid":…,"args":{"name":…}}` 하나를 씁니다(프로세스 · 스레드 줄 이름). */
        void writeTraceNameEvent( JSONWriter& writer, string_view eventName, int64 pid, uint64 tid, string_view displayName )
        {
            writer.beginObject();
            writer.key( "name" );
            writer.valueString( eventName );
            writer.key( "ph" );
            writer.valueString( "M" );
            writer.key( "pid" );
            writer.valueInt( pid );
            writer.key( "tid" );
            writer.valueUint( tid );
            writer.key( "args" );
            writer.beginObject();
            writer.key( "name" );
            writer.valueString( displayName );
            writer.endObject();
            writer.endObject();
        }

        /** @brief 전역 인스턴트 이벤트 `{"name":…,"cat":…,"ph":"i","s":"g","pid":…,"tid":0,"ts":…}` 하나를 씁니다(프레임 · 표식 · 잘림). */
        void writeTraceInstantEvent( JSONWriter& writer, string_view eventName, string_view category, int64 pid, uint64 nanos )
        {
            writer.beginObject();
            writer.key( "name" );
            writer.valueString( eventName );
            writer.key( "cat" );
            writer.valueString( category );
            writer.key( "ph" );
            writer.valueString( "i" );
            writer.key( "s" );
            writer.valueString( "g" );
            writer.key( "pid" );
            writer.valueInt( pid );
            writer.key( "tid" );
            writer.valueUint( 0 );
            writer.key( "ts" );
            writer.valueFixedPoint( nanos, kTraceMicrosecondDigits );
            writer.endObject();
        }

        /** @brief `0x` 와 대문자 16 진 숫자(적어도 @p minDigits 자리)입니다. */
        string makeHexText( uint64 value, uint32 minDigits )
        {
            string text = "0x";
            HexUtil::appendUint64Minimal( text, value, minDigits, HexCase::Upper );
            return text;
        }

        /** @brief 지금 이 프로세스의 머리말(이름 · 호스트 · pid · 시계 쌍)입니다. */
        ProfilerTraceMeta makeCurrentMeta( string_view processName )
        {
            ProfilerTraceMeta meta;
            meta._processName          = string( processName );
            meta._hostName             = Process::getHostName();
            meta._processID            = Process::getCurrentProcessID();
            meta._wallUnixMilliseconds = WallClock::nowUnixMilliseconds().count();
            meta._monotonicNanoseconds = static_cast<uint64>( MonotonicClock::now().count() );
            return meta;
        }

        /** @brief 프로파일러 슬롯 번호 → 구간 이름 표입니다. */
        vector<string> collectSlotNames( const FrameProfilerSubsystem& profiler )
        {
            vector<string> listSlotName;
            const uint32   scopeCount = profiler.getScopeCount();
            listSlotName.resize( scopeCount );
            for ( uint32 slot = 0; slot < scopeCount; ++slot )
            {
                const utf8* pName = profiler.findScopeName( slot );
                if ( pName != nullptr )
                    listSlotName[slot] = pName;
            }
            return listSlotName;
        }

        /** @brief 기본 저장 경로 `<실행 산출물>/Traces/<접두어>_<유닉스 밀리초>.trace.json` 입니다(`ProcessRoots::_saved`). */
        AbsolutePath makeDefaultTracePath( string_view prefix, int64 wallUnixMilliseconds )
        {
            StringBuilder<constant::buffer::kMax256> fileName; // 접두어는 부르는 쪽 글이라 길이를 모른다. 잘린 경로에 쓰지 않게 힙으로 늘린다
            fileName.appendFormat( "%#_%#%#", prefix, wallUnixMilliseconds, ProfilerTraceExport::kFileExtension );
            return ProcessRoots::get()._saved.join( "Traces" ).join( fileName.view() );
        }

        /** @brief 합치기에서 파일 하나의 정보입니다. */
        struct MergeSource
        {
            JSONDocument _document;
            JSONValue    _listEvent;
            string       _label;
            string       _hostName;
            string       _alignment;
            int64        _monotonicEpochNanos{ 0 }; ///< 단조 시계 0 의 벽시계 시각(유닉스 나노초) — 파일끼리의 차가 옮길 양이다
            int64        _shiftNanos{ 0 };
            int64        _sourcePID{ 0 };
            int64        _outputPID{ 0 };
            bool         _bHasClock{ false };
        };

        /** @brief 트레이스를 읽을 때 들고 가는 상태입니다 — 스레드 키(pid, tid) 목록과 프로세스 이름 목록. 스레드 번호는 `ProfilerLoadedTrace::_listThread` 와 같은 순서다. */
        class TraceParseState
        {
        public:
            /** @brief (pid, tid) 의 스레드 번호를 찾고, 없으면 `tid N` 이름으로 새로 더합니다. */
            size_t findThread( ProfilerLoadedTrace& inoutTrace, int64 pid, int64 tid )
            {
                for ( size_t index = 0; index < _listKey.size(); ++index )
                {
                    if ( _listKey[index]._pid == pid && _listKey[index]._tid == tid )
                        return index;
                }
                _listKey.push_back( { pid, tid } );
                ProfilerTimelineThread                   thread;
                StringBuilder<constant::buffer::kMax256> nameBuilder;
                nameBuilder.appendFormat( "tid %#", tid );
                thread._name = string( nameBuilder.view() );
                inoutTrace._listThread.push_back( thread );
                return _listKey.size() - 1;
            }

            /**
             * @brief 구간 이름의 슬롯 번호를 찾고, 없으면 이름 표(`ProfilerLoadedTrace::_listSlotName`)에 더합니다.
             * @details 구간마다 부른다. 이름 표를 차례로 훑으면 구간 수 × 이름 수라 큰 트레이스(구간 수백만)를 여는 데 초 단위가 걸린다 — 이름 → 번호 표로 찾는다.
             */
            uint32 getOrCreateSlot( ProfilerLoadedTrace& inoutTrace, string name )
            {
                const auto it = _mapSlotIndex.find( name );
                if ( it != _mapSlotIndex.end() )
                    return it->second;
                const uint32 slot = static_cast<uint32>( inoutTrace._listSlotName.size() );
                inoutTrace._listSlotName.push_back( name );
                _mapSlotIndex.emplace( std::move( name ), slot );
                return slot;
            }

            /** @brief 프로세스 이름 사건(`process_name`) 하나를 적어 둡니다. 합친 파일이면 스레드 줄 앞에 붙인다(`prefixProcessNames`). */
            void addProcessName( int64 pid, string name ) { _listProcessName.push_back( { pid, std::move( name ) } ); }

            /** @brief 여러 프로세스를 합친 파일이면 같은 스레드 이름("Game Thread")이 프로세스마다 있으니 줄 이름 앞에 프로세스를 붙입니다. */
            void prefixProcessNames( ProfilerLoadedTrace& inoutTrace ) const
            {
                bool bMultiProcess = false;
                for ( const ThreadKey& key : _listKey )
                {
                    bMultiProcess = bMultiProcess || key._pid != _listKey[0]._pid;
                }
                if ( bMultiProcess == false )
                    return;
                for ( size_t index = 0; index < _listKey.size(); ++index )
                {
                    StringBuilder<constant::buffer::kMax256> processNameBuilder;
                    processNameBuilder.appendFormat( "pid %#", _listKey[index]._pid );
                    string processName{ processNameBuilder.view() };
                    for ( const ProcessName& entry : _listProcessName )
                    {
                        if ( entry._pid == _listKey[index]._pid )
                            processName = entry._name;
                    }
                    StringBuilder<constant::buffer::kMax256> threadName;
                    threadName.appendFormat( "%# / %#", processName, inoutTrace._listThread[index]._name );
                    inoutTrace._listThread[index]._name = string( threadName.view() );
                }
            }

        private:
            struct ThreadKey
            {
                int64 _pid;
                int64 _tid;
            };
            struct ProcessName
            {
                int64  _pid;
                string _name;
            };
            vector<ThreadKey>             _listKey;
            vector<ProcessName>           _listProcessName; ///< 합친 파일이면 스레드 줄 앞에 프로세스 이름을 붙인다
            unordered_map<string, uint32> _mapSlotIndex;    ///< 구간 이름 → `_listSlotName` 번호
        };

        struct ProfilerTraceExportInternal
        {
            /** @brief 느린 틱 저장 사이의 최소 간격입니다. 저장 자체가 틱을 늦추므로 연달아 잡지 않습니다. */
            static constexpr Duration kSlowFrameCooldown = Duration::fromSeconds( 30 );

            /** @brief 머리말(`otherData`) 칸을 읽습니다. 칸은 모두 선택이다(다른 도구가 쓴 파일). 없으면 머리말의 초기값이고, 타입이 다르면 오류입니다. */
            [[nodiscard]] static expected<void> readMeta( const JSONValue& root, ProfilerTraceMeta& outMeta )
            {
                const JSONValue other = root.isObject() ? root.get( "otherData" ) : JSONValue{};
                if ( other.isObject() == false )
                    return {};
                outMeta._processName = other.get( "processName" ).asString();
                outMeta._hostName    = other.get( "hostName" ).asString();
                const bool bMetaRead = other.readMember( "processID", Requirement::Optional, outMeta._processID ) && other.readMember( "wallUnixMilliseconds", Requirement::Optional, outMeta._wallUnixMilliseconds ) &&
                                       other.readMember( "monotonicNanoseconds", Requirement::Optional, outMeta._monotonicNanoseconds ) && other.readMember( "truncated", Requirement::Optional, outMeta._bTruncated );
                if ( bMetaRead == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "otherData has a value of the wrong type" } );
                return {};
            }

            /**
             * @brief 파일의 마이크로초(실수) 시각 · 길이를 나노초로 읽습니다.
             * @return 음수이거나 int64 나노초를 넘으면 false 다. 그대로 정수로 바꾸면 정의되지 않은 값이 된다.
             */
            [[nodiscard]] static bool tryReadMicroseconds( float64 micro, uint64& outNanos )
            {
                Duration   duration;
                const bool bInRange = Duration::fromKeyUnit( micro, constant::time::kNanosecondsPerMicrosecond, duration ) && Duration::zero() <= duration;
                if ( bInRange == false )
                    return false;
                outNanos = static_cast<uint64>( duration.toNanoseconds() );
                return true;
            }

            /**
             * @brief `traceEvents` 를 읽어 구간(ph=X) · 스레드 이름 · 프로세스 이름 · 프레임 표시(ph=i)를 @p inoutTrace 에 담습니다.
             * @return 구간이 하나도 없거나 칸이 틀리면 그 이유입니다(대상은 사건 번호).
             */
            [[nodiscard]] static expected<void> readEvents( const JSONValue& events, TraceParseState& inoutState, ProfilerLoadedTrace& inoutTrace )
            {
                size_t eventCount = 0;
                for ( size_t index = 0; index < events.size(); ++index )
                {
                    const JSONValue event = events.at( index );
                    const string    phase = event.get( "ph" ).asString();
                    // pid · tid 는 없으면 0 번 프로세스 · 스레드다(Trace Event 사양). 정수가 아니면 파일을 거절한다.
                    int64 pid{ 0 };
                    int64 tid{ 0 };
                    if ( event.readMember( "pid", Requirement::Optional, pid ) == false || event.readMember( "tid", Requirement::Optional, tid ) == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "an event has a pid or tid that is not an integer", to_string( index ) } );
                    if ( phase == "X" )
                    {
                        float64 begin    = 0.0;
                        float64 duration = 0.0;
                        if ( event.readMember( "ts", Requirement::Required, begin ) == false || event.readMember( "dur", Requirement::Required, duration ) == false )
                            return unexpected( Error{ ErrorKind::InvalidArgument, "a complete event needs numeric ts and dur", to_string( index ) } );
                        ProfilerTimelineEvent loaded;
                        uint64                durationNanos = 0;
                        if ( tryReadMicroseconds( begin, loaded._beginNanos ) == false || tryReadMicroseconds( duration, durationNanos ) == false )
                            return unexpected( Error{ ErrorKind::InvalidArgument, "a complete event has a negative or too large ts or dur", to_string( index ) } );
                        loaded._endNanos = loaded._beginNanos + durationNanos; // 둘 다 int64 안이라 합이 uint64 를 넘지 않는다
                        loaded._slot     = inoutState.getOrCreateSlot( inoutTrace, event.get( "name" ).asString() );
                        inoutTrace._listThread[inoutState.findThread( inoutTrace, pid, tid )]._listEvent.push_back( loaded );
                        ++eventCount;
                    }
                    else if ( phase == "M" && event.get( "name" ).asString() == "thread_name" )
                    {
                        inoutTrace._listThread[inoutState.findThread( inoutTrace, pid, tid )]._name = event.get( "args" ).get( "name" ).asString();
                    }
                    else if ( phase == "M" && event.get( "name" ).asString() == "process_name" )
                    {
                        inoutState.addProcessName( pid, event.get( "args" ).get( "name" ).asString() );
                    }
                    else if ( phase == "i" && event.get( "name" ).asString() == "Frame" )
                    {
                        float64 frameBegin      = 0.0;
                        uint64  frameBeginNanos = 0;
                        if ( event.readMember( "ts", Requirement::Required, frameBegin ) == false || tryReadMicroseconds( frameBegin, frameBeginNanos ) == false )
                            return unexpected( Error{ ErrorKind::InvalidArgument, "a frame marker needs a numeric ts in range", to_string( index ) } );
                        inoutTrace._listFrameBegin.push_back( frameBeginNanos );
                    }
                }
                if ( eventCount == 0 )
                    return unexpected( Error{ ErrorKind::NotFound, "no complete events (ph=X) in the file" } );
                return {};
            }

            /** @brief 스레드마다 구간을 시작 시각 순으로 세우고 깊이(아직 안 끝난 바깥 구간 수)를 정하며, 전체 시작 · 끝 시각을 채웁니다. */
            static void assignDepthsAndRange( ProfilerLoadedTrace& inoutTrace )
            {
                bool bFirst = true;
                for ( ProfilerTimelineThread& thread : inoutTrace._listThread )
                {
                    VectorUtil::sort<SortStability::Stable>( thread._listEvent, []( const ProfilerTimelineEvent& left, const ProfilerTimelineEvent& right )
                    { return left._beginNanos < right._beginNanos; } );
                    vector<uint64> listOpenEnd;
                    for ( ProfilerTimelineEvent& event : thread._listEvent )
                    {
                        while ( listOpenEnd.empty() == false && listOpenEnd.back() <= event._beginNanos )
                        {
                            listOpenEnd.pop_back();
                        }
                        event._depth = static_cast<uint16>( listOpenEnd.size() );
                        listOpenEnd.push_back( event._endNanos );
                        inoutTrace._beginNanos = ( bFirst || event._beginNanos < inoutTrace._beginNanos ) ? event._beginNanos : inoutTrace._beginNanos;
                        inoutTrace._endNanos   = ( bFirst || event._endNanos > inoutTrace._endNanos ) ? event._endNanos : inoutTrace._endNanos;
                        bFirst                 = false;
                    }
                }
            }

            /** @brief 마이크로초(실수) 시각에 나노초 이동을 더해 나노초 정수로 돌려줍니다(음수는 0). */
            static uint64 shiftMicroseconds( float64 micro, int64 shiftNanos )
            {
                const float64 nanos = micro * constant::time::kNanosecondsPerMicrosecond + static_cast<float64>( shiftNanos );
                return nanos <= 0.0 ? 0 : MathUtil::roundToInt<uint64>( nanos );
            }

            /** @brief 합칠 파일 하나를 읽습니다 — 이벤트 배열, 시계 머리말, 표시 이름, 원래 pid. 틀리면 그 이유입니다(대상은 파서의 오류 글). */
            [[nodiscard]] static expected<void> readMergeSource( const ProfilerTraceMergeInput& input, size_t index, MergeSource& outSource )
            {
                if ( outSource._document.parse( input._json ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "is not valid JSON", outSource._document.getLastError() } );
                const JSONValue root = outSource._document.getRoot();
                outSource._listEvent = root.isArray() ? root : root.get( "traceEvents" );
                if ( outSource._listEvent.isArray() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "has no traceEvents array" } );
                const JSONValue other         = root.isObject() ? root.get( "otherData" ) : JSONValue{};
                const bool      bHasClockData = other.isObject() && other.has( "wallUnixMilliseconds" ) && other.has( "monotonicNanoseconds" );
                if ( bHasClockData )
                {
                    int64      wallMilliseconds     = 0;
                    int64      monotonicNanoseconds = 0;
                    const bool bClockRead           = other.readMember( "wallUnixMilliseconds", Requirement::Required, wallMilliseconds ) &&
                                            other.readMember( "monotonicNanoseconds", Requirement::Required, monotonicNanoseconds );
                    if ( bClockRead == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "has a clock header that is not integers" } );
                    // 단조 시계는 부팅부터라 벽시계(1970 부터)보다 작다. 범위를 보면 두 파일의 기점 차가 int64 안에 들어 곱 · 차가 넘치지 않는다.
                    Duration   wall;
                    const bool bClockInRange = Duration::fromKeyUnit( wallMilliseconds, constant::time::kNanosecondsPerMillisecond, wall ) && 0 <= monotonicNanoseconds &&
                                               monotonicNanoseconds <= wall.toNanoseconds();
                    if ( bClockInRange == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "has a clock header out of range" } );
                    outSource._bHasClock           = true;
                    outSource._hostName            = other.get( "hostName" ).asString();
                    outSource._monotonicEpochNanos = wall.toNanoseconds() - monotonicNanoseconds;
                }
                outSource._label = input._label;
                if ( outSource._label.empty() && other.isObject() )
                    outSource._label = other.get( "processName" ).asString();
                if ( outSource._label.empty() )
                {
                    StringBuilder<constant::buffer::kMax256> labelBuilder;
                    labelBuilder.appendFormat( "trace %#", index );
                    outSource._label = string( labelBuilder.view() );
                }
                // 옮겨 쓸 시각이 범위 안인지 먼저 본다(`shiftMicroseconds` 가 정수로 바꾼다).
                for ( size_t eventIndex = 0; eventIndex < outSource._listEvent.size(); ++eventIndex )
                {
                    const JSONValue         ts    = outSource._listEvent.at( eventIndex ).get( "ts" );
                    const optional<float64> micro = ts.isNumber() ? ts.read<float64>() : nullopt;
                    uint64                  nanos = 0;
                    if ( micro.has_value() && tryReadMicroseconds( *micro, nanos ) == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "has a negative or too large ts", to_string( eventIndex ) } );
                }
                for ( size_t eventIndex = 0; eventIndex < outSource._listEvent.size(); ++eventIndex )
                {
                    const JSONValue pid = outSource._listEvent.at( eventIndex ).get( "pid" );
                    if ( pid.isNumber() )
                    {
                        const optional<int64> sourcePID = pid.read<int64>();
                        if ( sourcePID.has_value() == false )
                            return unexpected( Error{ ErrorKind::InvalidArgument, "has a pid that is not an integer" } );
                        outSource._sourcePID = *sourcePID;
                        break;
                    }
                }
                return {};
            }

            /** @brief 시간을 맞춥니다 — 첫 파일이 기준이다. 같은 기계는 단조 시계가 같으니 그대로, 다른 기계는 벽시계 − 단조 시계 차이만큼 옮긴다. */
            static void alignSources( vector<unique_ptr<MergeSource>>& inoutListSource )
            {
                const MergeSource& reference = *inoutListSource[0];
                for ( unique_ptr<MergeSource>& pSource : inoutListSource )
                {
                    if ( pSource.get() == &reference )
                    {
                        pSource->_alignment = "reference";
                    }
                    else if ( pSource->_bHasClock == false || reference._bHasClock == false )
                    {
                        pSource->_alignment = "unaligned (no clock header)";
                    }
                    else if ( pSource->_hostName.empty() == false && pSource->_hostName == reference._hostName )
                    {
                        pSource->_alignment = "same host (exact)";
                    }
                    else
                    {
                        pSource->_shiftNanos = pSource->_monotonicEpochNanos - reference._monotonicEpochNanos;
                        pSource->_alignment  = "wall clock (off by the clock difference between hosts)";
                    }
                }
            }

            /** @brief 줄 묶음 번호를 정합니다 — 원래 pid 를 쓰되 앞 파일과 겹치면 새 번호. */
            static void assignOutputPIDs( vector<unique_ptr<MergeSource>>& inoutListSource )
            {
                int64 maxPID = 0;
                for ( const unique_ptr<MergeSource>& pSource : inoutListSource )
                {
                    maxPID = pSource->_sourcePID > maxPID ? pSource->_sourcePID : maxPID;
                }
                for ( size_t index = 0; index < inoutListSource.size(); ++index )
                {
                    MergeSource& source = *inoutListSource[index];
                    source._outputPID   = source._sourcePID;
                    for ( size_t previous = 0; previous < index; ++previous )
                    {
                        if ( inoutListSource[previous]->_outputPID == source._outputPID )
                        {
                            source._outputPID = ++maxPID;
                            break;
                        }
                    }
                }
            }

            /** @brief 합친 파일의 머리(`otherData`)를 쓰고 `traceEvents` 배열을 엽니다. */
            static void writeMergedHeader( JSONWriter& writer, const vector<unique_ptr<MergeSource>>& listSource )
            {
                writer.beginObject();
                writer.key( "displayTimeUnit" );
                writer.valueString( "ms" );
                writer.key( "otherData" );
                writer.beginObject();
                writer.key( "processName" );
                writer.valueString( "merged" );
                writer.key( "merged" );
                writer.valueBool( true );
                writer.key( "sources" );
                writer.beginArray();
                for ( const unique_ptr<MergeSource>& pSource : listSource )
                {
                    writer.beginObject();
                    writer.key( "label" );
                    writer.valueString( pSource->_label );
                    writer.key( "hostName" );
                    writer.valueString( pSource->_hostName );
                    writer.key( "processID" );
                    writer.valueInt( pSource->_outputPID );
                    writer.key( "shiftNanoseconds" );
                    writer.valueInt( pSource->_shiftNanos );
                    writer.key( "alignment" );
                    writer.valueString( pSource->_alignment );
                    writer.endObject();
                }
                writer.endArray();
                writer.endObject();
                writer.key( "traceEvents" );
                writer.beginArray();
            }

            /** @brief 파일마다 프로세스 이름 줄을 쓰고 이벤트를 pid · 시각을 옮겨 씁니다. 쓴 이벤트 수를 반환합니다. */
            static size_t writeMergedEvents( JSONWriter& writer, const vector<unique_ptr<MergeSource>>& listSource )
            {
                size_t eventCount = 0;
                for ( size_t sourceIndex = 0; sourceIndex < listSource.size(); ++sourceIndex )
                {
                    const MergeSource&                       source = *listSource[sourceIndex];
                    StringBuilder<constant::buffer::kMax256> label;
                    label.append( source._label );
                    if ( source._hostName.empty() == false )
                        label.appendFormat( " @ %#", source._hostName );
                    label.appendFormat( " [%#]", source._alignment );
                    writeTraceNameEvent( writer, "process_name", source._outputPID, 0, label.view() );
                    writer.beginObject();
                    writer.key( "name" );
                    writer.valueString( "process_sort_index" );
                    writer.key( "ph" );
                    writer.valueString( "M" );
                    writer.key( "pid" );
                    writer.valueInt( source._outputPID );
                    writer.key( "tid" );
                    writer.valueUint( 0 );
                    writer.key( "args" );
                    writer.beginObject();
                    writer.key( "sort_index" );
                    writer.valueUint( sourceIndex );
                    writer.endObject();
                    writer.endObject();

                    for ( size_t eventIndex = 0; eventIndex < source._listEvent.size(); ++eventIndex )
                    {
                        const JSONValue event = source._listEvent.at( eventIndex );
                        if ( event.isObject() == false )
                            continue;
                        if ( event.get( "ph" ).asString() == "M" && event.get( "name" ).asString() == "process_name" )
                            continue; // 위에서 맞춘 방법을 담은 이름으로 바꿨다
                        writer.beginObject();
                        for ( const string& member : event.getMemberNames() )
                        {
                            writer.key( member );
                            const JSONValue         value      = event.get( member );
                            const bool              bTimestamp = member == "ts" && value.isNumber();
                            const optional<float64> ts         = bTimestamp ? value.read<float64>() : nullopt;
                            if ( member == "pid" )
                                writer.valueInt( source._outputPID );
                            else if ( ts.has_value() )
                                writer.valueFixedPoint( shiftMicroseconds( *ts, source._shiftNanos ), kTraceMicrosecondDigits );
                            else
                                writer.valueJSON( value );
                        }
                        writer.endObject();
                        ++eventCount;
                    }
                }
                return eventCount;
            }

            /** @brief 파일 머리(표시 단위 · 출처 정보)를 쓰고 `traceEvents` 배열을 연 뒤 프로세스 이름 이벤트를 둡니다. */
            static void writeHeader( JSONWriter& writer, const ProfilerTraceMeta& meta, int64 pid )
            {
                writer.beginObject();
                writer.key( "displayTimeUnit" );
                writer.valueString( "ms" );
                writer.key( "otherData" );
                writer.beginObject();
                writer.key( "processName" );
                writer.valueString( meta._processName );
                writer.key( "hostName" );
                writer.valueString( meta._hostName );
                writer.key( "processID" );
                writer.valueInt( pid );
                writer.key( "wallUnixMilliseconds" );
                writer.valueInt( meta._wallUnixMilliseconds );
                writer.key( "monotonicNanoseconds" );
                writer.valueUint( meta._monotonicNanoseconds );
                writer.key( "truncated" );
                writer.valueBool( meta._bTruncated );
                writer.endObject();
                writer.key( "traceEvents" );
                writer.beginArray();

                writeTraceNameEvent( writer, "process_name", pid, 0, meta._processName );
            }

            /** @brief 스레드마다 이름 이벤트와 구간 이벤트(`ph:X`)를 씁니다. 스레드 번호는 1 부터입니다. */
            static void writeThreadEvents( JSONWriter& writer, const vector<ProfilerTimelineThread>& listThread, const vector<string>& listSlotName, int64 pid )
            {
                for ( size_t threadIndex = 0; threadIndex < listThread.size(); ++threadIndex )
                {
                    const ProfilerTimelineThread& thread = listThread[threadIndex];
                    const uint64                  tid    = threadIndex + 1;
                    writeTraceNameEvent( writer, "thread_name", pid, tid, thread._name );
                    for ( const ProfilerTimelineEvent& event : thread._listEvent )
                    {
                        const uint64 duration   = event.getDurationNanos();
                        const bool   bSlotNamed = event._slot < listSlotName.size() && listSlotName[event._slot].empty() == false;
                        writer.beginObject();
                        writer.key( "name" );
                        if ( bSlotNamed )
                        {
                            writer.valueString( listSlotName[event._slot] );
                        }
                        else
                        {
                            StringBuilder<constant::buffer::kMax256> textBuilder;
                            textBuilder.appendFormat( "slot %#", event._slot );
                            writer.valueString( textBuilder.view() );
                        }
                        writer.key( "cat" );
                        writer.valueString( "cpu" );
                        writer.key( "ph" );
                        writer.valueString( "X" );
                        writer.key( "pid" );
                        writer.valueInt( pid );
                        writer.key( "tid" );
                        writer.valueUint( tid );
                        writer.key( "ts" );
                        writer.valueFixedPoint( event._beginNanos, kTraceMicrosecondDigits );
                        writer.key( "dur" );
                        writer.valueFixedPoint( duration, kTraceMicrosecondDigits );
                        writer.endObject();
                    }
                }
            }

            /** @brief 예산을 넘어 뒤가 잘렸다 — 뷰어에서도 보이게 전역 표식을 마지막 시각에 둡니다. */
            static void writeTruncatedMarker( JSONWriter& writer, const vector<ProfilerTimelineThread>& listThread, int64 pid )
            {
                uint64 lastNanos = 0;
                for ( const ProfilerTimelineThread& thread : listThread )
                {
                    for ( const ProfilerTimelineEvent& event : thread._listEvent )
                    {
                        lastNanos = event._endNanos > lastNanos ? event._endNanos : lastNanos;
                    }
                }
                writeTraceInstantEvent( writer, "TRUNCATED (event budget reached)", "trace", pid, lastNanos );
            }

            /**
             * @brief 흐름은 스레드 줄 뒤의 한 줄("Net messages")에 모읍니다. 흐름 이벤트는 감싸는 구간에 묶여야 뷰어가 그리므로(`bp:e`) 사건마다 1 us 구간을 함께 둡니다.
             * @details id 는 16 진 글입니다 — 53 비트 안이지만 글로 두면 뷰어 · 합치기가 수로 바꾸지 않는다.
             */
            static void writeFlowEvents( JSONWriter& writer, const vector<NetFlowEvent>& listFlow, uint64 tid, int64 pid )
            {
                writeTraceNameEvent( writer, "thread_name", pid, tid, "Net messages" );
                for ( const NetFlowEvent& flow : listFlow )
                {
                    writer.beginObject();
                    writer.key( "name" );
                    fixed_string<constant::buffer::kMax64> flowName;
                    flowName.assignFormatTruncated( "%#%#", flow._direction == NetFlowDirection::Receive ? "recv " : "send ", makeHexText( flow._kind, 2 ) );
                    writer.valueString( flowName.view() );
                    writer.key( "cat" );
                    writer.valueString( "net" );
                    writer.key( "ph" );
                    writer.valueString( "X" );
                    writer.key( "pid" );
                    writer.valueInt( pid );
                    writer.key( "tid" );
                    writer.valueUint( tid );
                    writer.key( "ts" );
                    writer.valueFixedPoint( flow._nanos, kTraceMicrosecondDigits );
                    writer.key( "dur" );
                    writer.valueUint( 1 );
                    writer.endObject();

                    writer.beginObject();
                    writer.key( "name" );
                    writer.valueString( "net" );
                    writer.key( "cat" );
                    writer.valueString( "net" );
                    writer.key( "ph" );
                    writer.valueString( flow._direction == NetFlowDirection::Receive ? "f" : "s" );
                    if ( flow._direction == NetFlowDirection::Receive )
                    {
                        writer.key( "bp" );
                        writer.valueString( "e" );
                    }
                    writer.key( "id" );
                    writer.valueString( makeHexText( flow._id, 1 ) );
                    writer.key( "pid" );
                    writer.valueInt( pid );
                    writer.key( "tid" );
                    writer.valueUint( tid );
                    writer.key( "ts" );
                    writer.valueFixedPoint( flow._nanos, kTraceMicrosecondDigits );
                    writer.endObject();
                }
            }
        };

        /** @brief @p first 부터의 인자를 읽습니다. 숫자만으로 된 낱말은 @p inoutNumber, 나머지는 절대 경로 @p outPath 입니다(`record` · `save` 가 같은 규칙). */
        [[nodiscard]] expected<void, DevCommandFailure> readNumberOrPathArguments( const vector<string>& listArgument, size_t first, uint32& inoutNumber, AbsolutePath& outPath )
        {
            for ( size_t index = first; index < listArgument.size(); ++index )
            {
                const string& argument = listArgument[index];
                int32         number{ 0 };
                if ( argument.find_first_not_of( "0123456789" ) == string::npos && StringUtil::parseInt( argument, number ) )
                {
                    inoutNumber = static_cast<uint32>( number );
                    continue;
                }
                expected<AbsolutePath, DevCommandFailure> read = DevCommandRegistrySubsystem::readDiskPathArgument( argument );
                if ( read.has_value() == false )
                    return unexpected<DevCommandFailure>( read.error() );
                outPath = std::move( *read );
            }
            return {};
        }

        /** @brief `profile.trace save [<경로>] [<프레임 수>]` — 최근 프레임의 타임라인을 트레이스 파일로 저장합니다. */
        DevCommandResult runTrace( const vector<string>& listArgument )
        {
            if ( engine::isEveryEngineSubsystemBound() == false )
                return DevCommandFailure::make( "profile.trace: engine services are not bound" );
            bool       bOn{ false };
            const auto word = ProfilerTraceExport::parseCommandWord( listArgument[0], bOn );
            if ( word == ProfilerTraceExport::CommandWord::Unknown )
                return DevCommandFailure::invalidArguments(); // 사용법 글은 등록 줄 하나에만 둔다
            if ( word == ProfilerTraceExport::CommandWord::Merge )
            {
                // 프로세스마다 저장한 파일(서버 · 클라이언트)을 한 타임라인으로 — 첫 입력이 시간 기준이다.
                if ( listArgument.size() < 4 )
                    return DevCommandFailure::make( "usage: profile.trace merge <out> <in1> <in2> [...]" );
                // 파일 인자는 모두 절대 경로다(`DevCommandRegistrySubsystem::readDiskPathArgument` - 작업 폴더 상대 경로를 받지 않는다).
                const expected<AbsolutePath, DevCommandFailure> outputPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[1] );
                if ( outputPath.has_value() == false )
                    return DevCommandFailure::make( outputPath.error()._reason );
                vector<AbsolutePath> listInputPath;
                for ( size_t index = 2; index < listArgument.size(); ++index )
                {
                    expected<AbsolutePath, DevCommandFailure> inputPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[index] );
                    if ( inputPath.has_value() == false )
                        return DevCommandFailure::make( inputPath.error()._reason );
                    listInputPath.push_back( std::move( *inputPath ) );
                }
                return ProfilerTraceExport::mergeTraceFiles( listInputPath, *outputPath );
            }
            if ( word == ProfilerTraceExport::CommandWord::Switch )
            {
                // 링 버퍼 기록을 켜고 끈다(에디터 Timeline 탭의 Record 와 같다) — bugreport 이 최근 프레임을 trace.trace.json 으로 같이 담는다.
                FrameProfilerSubsystem& profiler = engine::getSubsystem<FrameProfilerSubsystem>();
                profiler.getCommandRequests()._timeline.set( bOn );
                if ( bOn )
                    profiler.getTimeline().clear();
                profiler.getTimeline().setRecording( bOn );
                return DevCommandReply::ok( bOn ? "timeline recording on" : "timeline recording off" );
            }
            if ( word == ProfilerTraceExport::CommandWord::Record )
            {
                if ( listArgument.size() < 2 )
                    return DevCommandFailure::make( "usage: profile.trace record <seconds> [<path>] [<eventBudgetPerThread>]" );
                AbsolutePath                            recordPath;
                uint32                                  budget       = 0;
                const expected<void, DevCommandFailure> recordedRead = readNumberOrPathArguments( listArgument, 2, budget, recordPath );
                if ( recordedRead.has_value() == false )
                    return unexpected<DevCommandFailure>( recordedRead.error() );
                float64    seconds{ 0.0 };
                Duration   length; // 큰 초는 나노초로 바꾸면 int64 를 넘으므로 범위를 보는 길로 바꾼다
                const bool bNoPositiveSeconds = StringUtil::parseDouble( listArgument[1], seconds ) == false || seconds <= 0.0;
                if ( bNoPositiveSeconds || Duration::fromKeyUnit( seconds, constant::time::kNanosecondsPerSecond, length ) == false )
                    return DevCommandFailure::make( "usage: profile.trace record <seconds> [<path>] [<eventBudgetPerThread>]" );
                return ProfilerTraceExport::startRecording( engine::getSubsystem<FrameProfilerSubsystem>(), length, recordPath, ProfilerTraceExport::getProcessName(), budget );
            }
            AbsolutePath                            path;
            uint32                                  frameCount = ProfilerTimeline::kFrameCapacity - 1;
            const expected<void, DevCommandFailure> savedRead  = readNumberOrPathArguments( listArgument, 1, frameCount, path );
            if ( savedRead.has_value() == false )
                return unexpected<DevCommandFailure>( savedRead.error() );
            return ProfilerTraceExport::saveRecentFrames( engine::getSubsystem<FrameProfilerSubsystem>(), frameCount, path, ProfilerTraceExport::getProcessName() );
        }
    } // namespace

    const utf8* ProfilerTraceExport::getProcessName()
    {
        return build::kWithClientCode ? "App" : "Server";
    }

    string ProfilerTraceExport::makeTraceJSON( const vector<ProfilerTimelineThread>& listThread, const vector<uint64>& listFrameBegin,
                                               const vector<string>& listSlotName, const ProfilerTraceMeta& meta )
    {
        // 이벤트 하나가 한 줄 100 바이트 안팎이다 — 한 번에 잡아 큰 캡처에서 버퍼를 몇 번씩 옮기지 않는다.
        constexpr size_t kBytesPerEvent = 128;
        size_t           eventCount     = listThread.size() + listFrameBegin.size() + meta._listMarker.size() + meta._listFlow.size() * 2 + 2;
        for ( const ProfilerTimelineThread& thread : listThread )
        {
            eventCount += thread._listEvent.size();
        }
        string json;
        json.reserve( eventCount * kBytesPerEvent );
        JSONWriter  writer{ json };
        const int64 pid = meta._processID;

        using Internal = ProfilerTraceExportInternal;
        Internal::writeHeader( writer, meta, pid );
        Internal::writeThreadEvents( writer, listThread, listSlotName, pid );
        if ( meta._bTruncated )
            Internal::writeTruncatedMarker( writer, listThread, pid );

        for ( const ProfilerTraceMarker& marker : meta._listMarker )
        {
            writeTraceInstantEvent( writer, marker._name, "marker", pid, marker._nanos );
        }

        for ( const uint64 frameBegin : listFrameBegin )
        {
            writeTraceInstantEvent( writer, "Frame", "frame", pid, frameBegin );
        }

        if ( meta._listFlow.empty() == false )
            Internal::writeFlowEvents( writer, meta._listFlow, listThread.size() + 1, pid );
        writer.endArray();
        writer.endObject();
        SW_ASSERT( writer.isComplete() );
        json += '\n';
        return json;
    }
    expected<ProfilerLoadedTrace> ProfilerTraceExport::parseTraceJSON( string_view json )
    {
        using Internal = ProfilerTraceExportInternal;
        JSONDocument document;
        if ( document.parse( json ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "not valid JSON", document.getLastError() } );
        const JSONValue root = document.getRoot();
        // 배열만 있는 형식도 허용한다(Trace Event 사양의 JSON Array Format).
        const JSONValue events = root.isArray() ? root : root.get( "traceEvents" );
        if ( events.isArray() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "no traceEvents array" } );
        ProfilerLoadedTrace  trace;
        TraceParseState      state;
        const expected<void> read = Internal::readMeta( root, trace._meta ).and_then( [&]()
        { return Internal::readEvents( events, state, trace ); } );
        if ( read.has_value() == false )
            return unexpected( read.error() );
        state.prefixProcessNames( trace );
        Internal::assignDepthsAndRange( trace );
        VectorUtil::sort( trace._listFrameBegin );
        return trace;
    }

    expected<ProfilerLoadedTrace> ProfilerTraceExport::loadTraceFile( const AbsolutePath& path )
    {
        string text;
        if ( FileUtil::readTextFile( path, text ).has_value() == false )
            return unexpected( Error{ ErrorKind::NotFound, "cannot read the trace file", path.str() } );
        expected<ProfilerLoadedTrace> trace = parseTraceJSON( text );
        if ( trace.has_value() )
            trace->_sourcePath = string( path.str() );
        return trace;
    }

    AbsolutePath ProfilerTraceExport::findLatestTraceFile()
    {
        vector<AbsolutePath> listFile;
        const AbsolutePath   folder = ProcessRoots::get()._saved.join( "Traces" );
        if ( FileUtil::collectFiles( folder, ".json", listFile, ScanDepth::TopOnly ) == false )
            return {};
        AbsolutePath latest;
        int64        latestTimestamp = -1;
        for ( const AbsolutePath& file : listFile )
        {
            const string name{ PathText::getFileNamePart( file.str() ) };
            if ( name.size() <= 11 || name.find( kFileExtension ) == string::npos )
                continue;
            // trace_<유닉스 밀리초>.trace.json — 숫자 부분이 가장 큰 것이 최근이다.
            const size_t underscore = name.find( '_' );
            if ( underscore == string::npos )
                continue;
            const size_t timestampEnd = name.find( '.', underscore );
            int64        timestamp{ -1 };
            if ( StringUtil::parseInt64( string_view( name ).substr( underscore + 1, timestampEnd - underscore - 1 ), timestamp ) == false )
                continue; // 이름에 시각이 없으면 이 도구가 쓴 파일이 아니다
            if ( timestamp > latestTimestamp )
            {
                latestTimestamp = timestamp;
                latest          = file;
            }
        }
        return latest;
    }

    namespace
    {
        /** @brief 모은 사건을 머리말과 함께 @p path 에 씁니다. */
        [[nodiscard]] DevCommandResult writeTraceFile( const AbsolutePath& path, const vector<ProfilerTimelineThread>& listThread, const vector<uint64>& listFrameBegin,
                                                       const vector<string>& listSlotName, const ProfilerTraceMeta& meta )
        {
            // 네트워크 흐름은 저장하는 사건의 시간 구간만 담는다(흐름 링은 프로세스 하나 — `NetFlowLog::collect`).
            ProfilerTraceMeta metaWithFlow = meta;
            uint64            beginNanos   = ~0ull;
            uint64            endNanos     = 0;
            for ( const ProfilerTimelineThread& thread : listThread )
            {
                for ( const ProfilerTimelineEvent& event : thread._listEvent )
                {
                    beginNanos = event._beginNanos < beginNanos ? event._beginNanos : beginNanos;
                    endNanos   = event._endNanos > endNanos ? event._endNanos : endNanos;
                }
            }
            if ( beginNanos <= endNanos )
                NetFlowLog::collect( beginNanos, endNanos, metaWithFlow._listFlow );
            if ( FileUtil::writeFile( path, ProfilerTraceExport::makeTraceJSON( listThread, listFrameBegin, listSlotName, metaWithFlow ) ).has_value() == false )
            {
                StringBuilder<constant::buffer::kMax1024> reply;
                reply.appendFormat( "cannot write %#", path.str() );
                return DevCommandFailure::make( reply.view() );
            }
            size_t eventCount = 0;
            for ( const ProfilerTimelineThread& thread : listThread )
            {
                eventCount += thread._listEvent.size();
            }
            StringBuilder<constant::buffer::kMax1024> reply;
            reply.appendFormat( "saved %# (%# threads, %# events, %# frame marks, %# net flows)", path.str(), listThread.size(), eventCount, listFrameBegin.size(), metaWithFlow._listFlow.size() );
            return DevCommandReply::ok( string( reply.view() ) );
        }

        /** @brief 링 버퍼의 최근 @p frameCount 프레임을 @p meta 머리말로 저장합니다(`saveRecentFrames` · 느린 틱 공용). */
        [[nodiscard]] DevCommandResult saveRecentFramesWithMeta( const FrameProfilerSubsystem& profiler, uint32 frameCount, const AbsolutePath& path, const ProfilerTraceMeta& meta )
        {
            const ProfilerTimeline&        timeline = profiler.getTimeline();
            vector<ProfilerTimelineThread> listThread;
            uint64                         beginNanos{ 0 };
            uint64                         endNanos{ 0 };
            if ( timeline.collectRecentFrames( frameCount, listThread, beginNanos, endNanos ) == false )
                return DevCommandFailure::make( "no recorded frames - turn the timeline recording on first (profiler panel Timeline tab)" );
            vector<uint64> listFrameBegin;
            timeline.collectFrameBegins( beginNanos, endNanos, listFrameBegin );
            return writeTraceFile( path, listThread, listFrameBegin, collectSlotNames( profiler ), meta );
        }
    } // namespace

    DevCommandResult ProfilerTraceExport::startRecording( FrameProfilerSubsystem& profiler, Duration length, const AbsolutePath& path, string_view processName, uint32 budget )
    {
        ProfilerTraceSession& session = profiler.getTraceSession();
        if ( session._bLongRecordingActive.load( std::memory_order_acquire ) )
            return DevCommandFailure::make( "a trace recording is already running" );
        session._longRecordingRequest.set( profiler, true ); // 스코프가 시계를 읽어야 사건이 쌓인다
        profiler.getTimeline().beginLongCapture( budget == 0 ? kDefaultEventBudgetPerThread : budget );
        const bool bTimed                 = length > Duration::zero();
        session._longRecordingEnd         = bTimed ? optional<MonotonicNanoseconds>{ MonotonicClock::now() + length } : nullopt;
        session._longRecordingPath        = path;
        session._longRecordingProcessName = string( processName );
        session._bLongRecordingActive.store( true, std::memory_order_release );
        StringBuilder<constant::buffer::kMax128> reply;
        if ( bTimed )
            reply.appendFormat( "recording %# s - the file is written when it ends", static_cast<int64>( length.toSeconds() ) );
        else
            reply.append( "recording until finished" );
        return DevCommandReply::ok( string( reply.view() ) );
    }

    bool ProfilerTraceExport::isRecording( const FrameProfilerSubsystem& profiler )
    {
        return profiler.getTraceSession()._bLongRecordingActive.load( std::memory_order_acquire );
    }

    void ProfilerTraceExport::updateRecording( FrameProfilerSubsystem& profiler )
    {
        const ProfilerTraceSession& session = profiler.getTraceSession();
        if ( session._bLongRecordingActive.load( std::memory_order_acquire ) == false )
            return;
        if ( session._longRecordingEnd.has_value() == false || MonotonicClock::now() < *session._longRecordingEnd )
            return;
        (void)finishRecording( profiler ); // 결과는 finishRecording 이 로그로 남긴다
    }

    bool ProfilerTraceExport::finishRecording( FrameProfilerSubsystem& profiler )
    {
        ProfilerTraceSession& session = profiler.getTraceSession();
        if ( session._bLongRecordingActive.load( std::memory_order_acquire ) == false )
            return false;
        ProfilerTimeline& timeline = profiler.getTimeline();
        timeline.endLongCapture();
        session._bLongRecordingActive.store( false, std::memory_order_release );
        session._longRecordingRequest.set( profiler, false );

        vector<ProfilerTimelineThread> listThread;
        vector<uint64>                 listFrameBegin;
        bool                           bTruncated = false;
        if ( timeline.collectLongCapture( listThread, listFrameBegin, bTruncated ) == false )
        {
            SW_LOG_WARNING_ID( "ProfilerTraceExport.TraceRecordingEndedNo", "Trace recording ended with no events" );
            return false;
        }
        ProfilerTraceMeta meta = makeCurrentMeta( session._longRecordingProcessName );
        meta._bTruncated       = bTruncated;

        const AbsolutePath     savedPath = session._longRecordingPath.empty() ? makeDefaultTracePath( "trace", meta._wallUnixMilliseconds ) : session._longRecordingPath;
        const DevCommandResult written   = writeTraceFile( savedPath, listThread, listFrameBegin, collectSlotNames( profiler ), meta );
        if ( written.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ProfilerTraceExport.TraceRecordingCouldNot", "Trace recording could not be written: %#", written.error()._reason );
            return false;
        }
        SW_LOG_INFO_ID( "ProfilerTraceExport.TraceRecordingSavedThreads", "Trace recording saved %# (%# threads, %# frame marks%#)", savedPath.str(), listThread.size(), listFrameBegin.size(),
                        bTruncated ? ", TRUNCATED" : "" );
        return true;
    }

    void ProfilerTraceExport::updateSlowFrameCapture( FrameProfilerSubsystem& profiler, int32 budgetMilliseconds, uint64 frameBeginNanos, uint64 frameEndNanos, string_view processName )
    {
        ProfilerTraceSession& capture  = profiler.getTraceSession();
        ProfilerTimeline&     timeline = profiler.getTimeline();
        if ( budgetMilliseconds <= 0 )
        {
            if ( capture._bSlowRecordingByCapture )
            {
                timeline.setRecording( false );
                capture._bSlowRecordingByCapture = false;
                capture._slowFramesUntilSave     = 0;
                capture._slowCaptureRequest.set( profiler, false );
            }
            return;
        }
        if ( timeline.isRecording() == false )
        {
            // 링 버퍼가 돌고 있어야 넘긴 틱의 앞을 저장할 수 있다. 다른 사람이 끈 기록도 다시 켠다(이 스위치를 켠 동안은 늘 켜져 있다).
            capture._slowCaptureRequest.set( profiler, true );
            timeline.setRecording( true );
            capture._bSlowRecordingByCapture = true;
            return;
        }

        if ( capture._slowFramesUntilSave > 0 )
        {
            if ( --capture._slowFramesUntilSave > 0 )
                return;
            ProfilerTraceMeta                        meta      = makeCurrentMeta( processName );
            const uint64                             tickMicro = ( capture._slowEndNanos - capture._slowBeginNanos ) / constant::time::kNanosecondsPerMicrosecond;
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "Slow tick %#.%# ms", tickMicro / constant::time::kMicrosecondsPerMillisecond, ( tickMicro % constant::time::kMicrosecondsPerMillisecond ) / 100 );
            meta._listMarker.push_back(
                { string( textBuilder.view() ), capture._slowBeginNanos } );
            const AbsolutePath     path  = makeDefaultTracePath( "slowtick", meta._wallUnixMilliseconds );
            const DevCommandResult saved = saveRecentFramesWithMeta( profiler, ProfilerTimeline::kFrameCapacity - 1, path, meta );
            if ( saved.has_value() )
            {
                ++capture._slowSavedFileCount;
                SW_LOG_WARNING_ID( "ProfilerTraceExport.SlowTickUsBudget", "Slow tick %# us (budget %# ms) - trace saved %#", tickMicro, budgetMilliseconds, path.str() );
            }
            else
            {
                SW_LOG_WARNING_ID( "ProfilerTraceExport.SlowTickUsTrace", "Slow tick %# us - trace not saved: %#", tickMicro, saved.error()._reason );
            }
            // 저장 자체가 이 틱을 늦췄다 — 쿨다운은 저장이 끝난 뒤부터 센다.
            capture._slowCooldownEnd = MonotonicClock::now() + ProfilerTraceExportInternal::kSlowFrameCooldown;
            return;
        }

        const uint64 budgetNanos = static_cast<uint64>( budgetMilliseconds ) * static_cast<uint64>( constant::time::kNanosecondsPerMillisecond );
        if ( frameEndNanos <= frameBeginNanos || frameEndNanos - frameBeginNanos <= budgetNanos )
            return;
        if ( capture._slowSavedFileCount >= kSlowFrameMaxFileCount || MonotonicClock::now() < capture._slowCooldownEnd )
            return;
        capture._slowBeginNanos      = frameBeginNanos;
        capture._slowEndNanos        = frameEndNanos;
        capture._slowFramesUntilSave = kSlowFrameFramesAfter;
    }

    DevCommandResult ProfilerTraceExport::saveRecentFrames( const FrameProfilerSubsystem& profiler, uint32 frameCount, const AbsolutePath& path, string_view processName )
    {
        const ProfilerTraceMeta meta = makeCurrentMeta( processName );
        return saveRecentFramesWithMeta( profiler, frameCount, path.empty() ? makeDefaultTracePath( "trace", meta._wallUnixMilliseconds ) : path, meta );
    }

    void ProfilerTraceExport::startExitCapture( FrameProfilerSubsystem& profiler, const AbsolutePath& path )
    {
        profiler.enableForProcess(); // 스코프가 시계를 읽어야 사건이 쌓인다. 종료까지 담으므로 단계 사이 되돌리기에도 남는다
        profiler.getTimeline().setRecording( true );
        // 기동 자체를 첫 구간으로 연다 — 프레임을 몇 번 돌았는지와 상관없이 종료 저장에 구간이 생긴다(finishExitCapture 가 닫는다)
        profiler.getTimeline().recordFrameBegin( static_cast<uint64>( MonotonicClock::now().count() ) );
        SW_LOG_INFO_ID( "ProfilerTraceExport.TimelineRecordingTraceSaved", "Timeline recording on - the trace is saved to %# on exit", path.str() );
    }

    void ProfilerTraceExport::finishExitCapture( FrameProfilerSubsystem& profiler, const AbsolutePath& path, string_view processName )
    {
        // 마지막 프레임부터 종료까지를 닫는다 — 구간의 끝은 마지막 프레임 시작이라, 닫지 않으면 마지막 프레임과 종료 사건이 빠지고
        // 접속 직후 멈춘 프로세스(멀티 프로세스 재생의 클라이언트)는 프레임 표시가 둘이 안 돼 저장하지 못했다
        profiler.getTimeline().recordFrameBegin( static_cast<uint64>( MonotonicClock::now().count() ) );
        const DevCommandResult saved = saveRecentFrames( profiler, ProfilerTimeline::kFrameCapacity - 1, path, processName );
        if ( saved.has_value() )
            SW_LOG_INFO_ID( "ProfilerTraceExport.ExitTraceSaved", "Exit trace %#", *saved );
        else
            SW_LOG_WARNING_ID( "ProfilerTraceExport.ExitTraceNotSaved", "Exit trace not saved to %#: %#", path.str(), saved.error()._reason );
    }

    expected<ProfilerTraceMerged> ProfilerTraceExport::mergeTraceJSON( const vector<ProfilerTraceMergeInput>& listInput )
    {
        using Internal = ProfilerTraceExportInternal;
        if ( listInput.size() < 2 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "need at least two traces to merge" } );
        vector<unique_ptr<MergeSource>> listSource;
        for ( size_t index = 0; index < listInput.size(); ++index )
        {
            unique_ptr<MergeSource> pSource = make_unique<MergeSource>();
            const expected<void>    read    = Internal::readMergeSource( listInput[index], index, *pSource );
            if ( read.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax32> inputBuilder;
                inputBuilder.appendFormat( "input %#: ", index );
                Error error = read.error();
                error.prependDetail( inputBuilder.view() );
                return unexpected<Error>( error );
            }
            listSource.push_back( std::move( pSource ) );
        }
        Internal::alignSources( listSource );
        Internal::assignOutputPIDs( listSource );

        // 합친 결과는 입력을 거의 그대로 옮긴 크기다 — 한 번에 잡는다.
        size_t inputBytes = 0;
        for ( const ProfilerTraceMergeInput& input : listInput )
        {
            inputBytes += input._json.size();
        }
        ProfilerTraceMerged merged;
        merged._json.reserve( inputBytes + inputBytes / 8 );
        JSONWriter writer{ merged._json };
        Internal::writeMergedHeader( writer, listSource );
        merged._eventCount = Internal::writeMergedEvents( writer, listSource );
        writer.endArray();
        writer.endObject();
        SW_ASSERT( writer.isComplete() );
        merged._json += '\n';
        if ( merged._eventCount == 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the traces have no events" } );
        return merged;
    }

    DevCommandResult ProfilerTraceExport::mergeTraceFiles( const vector<AbsolutePath>& listInputPath, const AbsolutePath& outputPath )
    {
        vector<ProfilerTraceMergeInput>           listInput;
        StringBuilder<constant::buffer::kMax1024> reply;
        for ( const AbsolutePath& path : listInputPath )
        {
            ProfilerTraceMergeInput input;
            if ( FileUtil::readTextFile( path, input._json ).has_value() == false )
            {
                reply.appendFormat( "cannot read %#", path.str() );
                return DevCommandFailure::make( reply.view() );
            }
            listInput.push_back( std::move( input ) );
        }
        const expected<ProfilerTraceMerged> merged = mergeTraceJSON( listInput );
        if ( merged.has_value() == false )
        {
            reply.appendFormat( "%#", merged.error() );
            return DevCommandFailure::make( reply.view() );
        }
        if ( FileUtil::writeFile( outputPath, merged->_json ).has_value() == false )
        {
            reply.appendFormat( "cannot write %#", outputPath.str() );
            return DevCommandFailure::make( reply.view() );
        }
        reply.appendFormat( "merged %# traces (%# events) -> %#", listInput.size(), merged->_eventCount, outputPath.str() );
        return DevCommandReply::ok( string( reply.view() ) );
    }

    ProfilerTraceExport::CommandWord ProfilerTraceExport::parseCommandWord( string_view word, bool& outRecordingOn )
    {
        if ( word == "save" )
            return CommandWord::Save;
        if ( word == "record" )
            return CommandWord::Record;
        if ( word == "merge" )
            return CommandWord::Merge;
        return StringUtil::tryParseBool( word, outRecordingOn ) ? CommandWord::Switch : CommandWord::Unknown;
    }

    SW_DEV_COMMAND( ProfileTrace, "profile.trace",
                    "profile.trace on|off | save [<path>] [<frames>] | record <seconds> [<path>] [<budget>] | merge <out> <in1> <in2> [...]",
                    "Save the profiler timeline as a Chrome trace (.trace.json), or merge traces of several processes into one",
                    &runTrace );
} // namespace sw

#endif // !SW_SHIPPING
