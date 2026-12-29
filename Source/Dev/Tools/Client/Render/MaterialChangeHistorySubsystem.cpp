#include "pch.h"

#include "Dev/Tools/Client/Render/MaterialChangeHistorySubsystem.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    namespace
    {
        struct MaterialChangeHistorySubsystemInternal
        {
            /** @brief 바꾼 쪽이 아니라 바뀐 쪽인 프레임의 이름 조각입니다(세터 · 알림 범위 · 이 기록부). */
            static constexpr string_view kArrSetterName[] = { "MaterialChange", "sw::MaterialInstance::", "sw::Material::", "sw::MeshComponent::", "CallStackCapture" };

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
            static bool isSameSource( const MaterialChangeRecord& record, const MaterialChange& change, const CallStack& stack )
            {
                const bool bSameTarget = record._pOwner == change._pOwner && record._type == change._type && record._name == change._name;
                return bSameTarget && record._stack == stack;
            }
        };
    } // namespace

    MaterialChangeHistorySubsystem::MaterialChangeHistorySubsystem()
        : _mutex{}
        , _listRecord{}
        , _mapCaller{}
        , _serial{ 0 }
        , _bRecording{ SW_FALSE }
        , _materialChangeListener{ *this }
    {
    }

    void MaterialChangeHistorySubsystem::record( const MaterialChange& change )
    {
        using Internal = MaterialChangeHistorySubsystemInternal;
        // 메시가 설 때 처음 받는 머티리얼은 교체가 아니다 — 씬 하나를 올리면 메시 수만큼 와서 기록을 밀어낸다.
        if ( change._type == MaterialChangeType::Material && change._previous.empty() )
            return;
        CallStack stack{};
        CallStackCapture::capture( stack );

        scoped_lock<mutex>    lock{ _mutex };
        MaterialChangeRecord* pRecord = VectorUtil::findIf( _listRecord, [&change, &stack]( const MaterialChangeRecord& record )
        { return Internal::isSameSource( record, change, stack ); } );
        if ( pRecord == nullptr )
        {
            if ( _listRecord.size() < kCapacity )
            {
                pRecord = &_listRecord.emplace_back();
            }
            else
            {
                pRecord = &_listRecord.front();
                for ( MaterialChangeRecord& record : _listRecord )
                {
                    if ( record._serial < pRecord->_serial )
                        pRecord = &record;
                }
                *pRecord = MaterialChangeRecord{};
            }
            pRecord->_ownerName = string( change._ownerName );
            pRecord->_name      = change._name;
            pRecord->_stack     = stack;
            pRecord->_pOwner    = change._pOwner;
            pRecord->_type      = change._type;
        }
        pRecord->_previous = string( change._previous );
        pRecord->_current  = string( change._current );
        pRecord->_serial   = _serial.fetch_add( 1, std::memory_order_acq_rel ) + 1;
        ++pRecord->_count;
    }

    void MaterialChangeHistorySubsystem::clear()
    {
        scoped_lock<mutex> lock{ _mutex };
        _listRecord.clear();
        _mapCaller.clear();
        _serial.fetch_add( 1, std::memory_order_acq_rel );
    }

    void MaterialChangeHistorySubsystem::copyRecords( vector<MaterialChangeRecord>& outListRecord ) const
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            outListRecord = _listRecord;
        }
        VectorUtil::sort( outListRecord, Descending<&MaterialChangeRecord::_serial>{} );
    }

    string MaterialChangeHistorySubsystem::findCaller( const CallStack& stack ) const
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

    string_view MaterialChangeHistorySubsystem::findCallerLine( string_view stackText )
    {
        if ( stackText.find( "(symbols busy)" ) != string_view::npos )
            return {};
        size_t lineStart = 0;
        while ( lineStart < stackText.size() )
        {
            const size_t      lineEnd = stackText.find( '\n', lineStart );
            const string_view line    = stackText.substr( lineStart, lineEnd == string_view::npos ? string_view::npos : lineEnd - lineStart );
            const size_t      name    = line.find( "] " ); // `  [3] 함수 (파일:줄)` 의 번호 뒤
            if ( name != string_view::npos && MaterialChangeHistorySubsystemInternal::isSetterFrame( line ) == false )
                return line.substr( name + 2 );
            if ( lineEnd == string_view::npos )
                break;
            lineStart = lineEnd + 1;
        }
        return {};
    }

    // 기록은 개발 도구가 들고, 엔진 창구 칸(정의는 IMaterialChangeListener.cpp)에 엔진이 보는 면을 건다. 배포 구성은 이 줄이 없어 칸이 빈다.
    SW_ENGINE_SUBSYSTEM_SLOT( MaterialChangeHistorySubsystem );
    SW_ENGINE_SUBSYSTEM( MaterialChangeHistorySubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        MaterialChangeHistorySubsystem& history  = scope.emplaceSubsystem<MaterialChangeHistorySubsystem>();
        [[maybe_unused]] const bool     bExposed = scope.exposeMember<IMaterialChangeListener>( history, history.getMaterialChangeListener() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
