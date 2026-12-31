#include "pch.h"

#include "Dev/Tools/Diagnostics/StateChangeHistorySubsystem.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct StateChangeHistorySubsystemInternal
        {
            /** @brief 바꾼 쪽이 아니라 바뀐 쪽인 프레임의 이름 조각입니다(세터 · 알림 범위 · 이 기록부). */
            static constexpr string_view kArrSetterName[] = { "StateChangeHistorySubsystem",
                                                              "ScopedStateChange",
                                                              "CallStackCapture",
                                                              "sw::MaterialInstance::",
                                                              "sw::Material::",
                                                              "sw::MaterialParameterCollection::",
                                                              "sw::MeshComponent::",
                                                              "sw::Blackboard::",
                                                              "sw::GameActionCall::" };

            static bool isSetterFrame( string_view line )
            {
                for ( const string_view name : kArrSetterName )
                {
                    if ( line.find( name ) != string_view::npos )
                        return true;
                }
                return false;
            }

            /** @brief 같은 자리에서 같은 값을 다시 바꾼 것이면 true 입니다. */
            static bool isSameSource( const StateChangeHistorySubsystem::Record& record, const StateChange& change, const CallStack& stack )
            {
                const bool bSameTarget = record._pOwner == change._pOwner && record._type == change._type && record._name == change._name;
                return bSameTarget && record._stack == stack;
            }

            /** @brief 이름과 앞뒤 값이 모두 같으면 true 입니다. */
            static bool isSameChange( const StateChangeHistorySubsystem::Record& record, const StateChange& change )
            {
                const bool bSameValue = string_view( record._previous ) == change._previous && string_view( record._current ) == change._current;
                return bSameValue && record._name == change._name;
            }
        };
    } // namespace

    StateChangeHistorySubsystem::StateChangeHistorySubsystem()
        : _mutex{}
        , _listRecord{}
        , _mapCaller{}
        , _serial{ 0 }
        , _recordingMask{ 0 }
        , _stateChangeListener{ *this }
    {
    }

    void StateChangeHistorySubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Starting )
            clear(); // 기록은 게임이 끝난 뒤에 읽는다
    }

    const utf8* StateChangeHistorySubsystem::findGameInstanceStateName() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _listRecord.empty() ? nullptr : "state change records";
    }

    void StateChangeHistorySubsystem::setRecording( StateChangeType type, bool bRecording )
    {
        if ( bRecording )
            _recordingMask.fetch_or( makeBit( type ), std::memory_order_relaxed );
        else
            _recordingMask.fetch_and( ~makeBit( type ), std::memory_order_relaxed );
    }

    string StateChangeHistorySubsystem::describeRecording() const
    {
        const uint32 mask = _recordingMask.load( std::memory_order_relaxed );
        if ( mask == 0 )
            return "off";
        if ( mask == kAllTypeMask )
            return "on";
        StringBuilder<constant::buffer::kMax128> text;
        for ( uint32 typeIndex = 0; typeIndex < static_cast<uint32>( StateChangeType::Count ); ++typeIndex )
        {
            const StateChangeType type = static_cast<StateChangeType>( typeIndex );
            if ( ( mask & makeBit( type ) ) != 0 )
                text.appendFormat( "%#%#", text.view().empty() ? "" : " ", EnumNameCache::getEnumName( type ) );
        }
        return text.toString();
    }

    void StateChangeHistorySubsystem::record( const StateChange& change )
    {
        using Internal = StateChangeHistorySubsystemInternal;
        // 메시가 설 때 처음 받는 머티리얼은 교체가 아니다 — 씬 하나를 올리면 메시 수만큼 와서 기록을 밀어낸다.
        if ( change._type == StateChangeType::Material && change._previous.empty() )
            return;
        CallStack stack{};
        CallStackCapture::capture( stack );

        scoped_lock<mutex> lock{ _mutex };
        Record*            pRecord   = nullptr; // 겹칠 줄
        Record*            pOldest   = nullptr; // 이 종류에서 가장 오래전에 바뀐 줄
        Record*            pLatest   = nullptr; // 이 종류 · 이 주인의 가장 최근 줄
        uint32             typeCount = 0;
        for ( Record& record : _listRecord )
        {
            if ( record._type != change._type )
                continue;
            ++typeCount;
            if ( pOldest == nullptr || record._serial < pOldest->_serial )
                pOldest = &record;
            if ( record._pOwner != change._pOwner )
                continue;
            if ( pLatest == nullptr || record._serial > pLatest->_serial )
                pLatest = &record;
            if ( StateChange::isMaterialType( change._type ) && Internal::isSameSource( record, change, stack ) )
                pRecord = &record;
        }
        const bool bOrdered = StateChange::isMaterialType( change._type ) == false; // 일어난 차례가 내용이라 사이에 다른 것이 있으면 겹치지 않는다
        if ( bOrdered && pLatest != nullptr )
            pRecord = Internal::isSameChange( *pLatest, change ) ? pLatest : nullptr;
        if ( pRecord == nullptr )
        {
            if ( typeCount < kCapacity )
            {
                pRecord = &_listRecord.emplace_back();
            }
            else
            {
                pRecord  = pOldest;
                *pRecord = Record{};
            }
            pRecord->_ownerName = string( change._ownerName );
            pRecord->_name      = change._name;
            pRecord->_pOwner    = change._pOwner;
            pRecord->_type      = change._type;
        }
        pRecord->_stack    = stack;
        pRecord->_previous = string( change._previous );
        pRecord->_current  = string( change._current );
        pRecord->_serial   = _serial.fetch_add( 1, std::memory_order_acq_rel ) + 1;
        ++pRecord->_count;
    }

    void StateChangeHistorySubsystem::clear()
    {
        scoped_lock<mutex> lock{ _mutex };
        _listRecord.clear();
        _mapCaller.clear();
        _serial.fetch_add( 1, std::memory_order_acq_rel );
    }

    void StateChangeHistorySubsystem::copyRecords( vector<Record>& outListRecord ) const
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            outListRecord = _listRecord;
        }
        VectorUtil::sort( outListRecord, Descending<&Record::_serial>{} );
    }

    string StateChangeHistorySubsystem::formatTarget( const Record& record )
    {
        StringBuilder<constant::buffer::kMax256> text;
        text.append( EnumNameCache::getEnumName( record._type ) );
        if ( record._ownerName.empty() == false )
            text.appendFormat( " %#", record._ownerName );
        else
            text.appendFormat( " @%x", reinterpret_cast<uint64>( record._pOwner ) );
        if ( record._name.empty() == false )
            text.appendFormat( " %#", record._name.c_str() );
        return text.toString();
    }

    string StateChangeHistorySubsystem::findCaller( const CallStack& stack ) const
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         itFound = _mapCaller.find( stack._hash );
            if ( itFound != _mapCaller.end() )
                return itFound->second;
        }
        const string caller{ findCallerLine( CallStackCapture::symbolize( stack ) ) };
        if ( caller.empty() == false ) // 다른 스레드가 심볼을 푸는 중이면 비었다 — 다음에 다시 푼다
        {
            scoped_lock<mutex> lock{ _mutex };
            _mapCaller[stack._hash] = caller;
        }
        return caller;
    }

    string_view StateChangeHistorySubsystem::findCallerLine( string_view stackText )
    {
        if ( stackText.find( "(symbols busy)" ) != string_view::npos )
            return {};
        size_t lineStart = 0;
        while ( lineStart < stackText.size() )
        {
            const size_t      lineEnd = stackText.find( '\n', lineStart );
            const string_view line    = stackText.substr( lineStart, lineEnd == string_view::npos ? string_view::npos : lineEnd - lineStart );
            const size_t      name    = line.find( "] " ); // `  [3] 함수 (파일:줄)` 의 번호 뒤
            if ( name != string_view::npos && StateChangeHistorySubsystemInternal::isSetterFrame( line ) == false )
                return line.substr( name + 2 );
            if ( lineEnd == string_view::npos )
                break;
            lineStart = lineEnd + 1;
        }
        return {};
    }

    // 기록은 개발 도구가 들고, 엔진 창구 칸(정의는 IStateChangeListener.cpp)에 엔진이 보는 면을 건다. 배포 구성은 이 줄이 없어 칸이 빈다.
    SW_ENGINE_SUBSYSTEM( StateChangeHistorySubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        StateChangeHistorySubsystem& history  = scope.emplaceSubsystem<StateChangeHistorySubsystem>();
        [[maybe_unused]] const bool  bExposed = scope.exposeMember<IStateChangeListener>( history, history.getStateChangeListener() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
