/**
 * @file FixedStepTickList.cpp
 * @brief 고정 스텝 그룹의 구성원 · 일괄 구간 구현입니다(파일 머리말은 헤더).
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/Tick/FixedStepTickList.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    FixedStepTickList::FixedStepTickList()
        : _memberLists{}
        , _locationMap{}
        , _componentLists{}
        , _runLists{}
        , _bStale{ SW_TRUE }
    {
    }

    bool FixedStepTickList::addFunction( Component& component, FixedStepGroup group, TickPhase phase, FixedStepBatchFunction pFunction, FixedStepScope scope )
    {
        // 단계는 64 간격이라 칸 하나가 버킷 하나다(`TickPhase`).
        const uint32 bucket = static_cast<uint32>( phase ) / kPhaseBucketWidth;
        SW_CHECK_INDEX( bucket, kPhaseBucketCount );
        if ( pFunction == nullptr )
            return false;
        vector<Member>& members           = _memberLists[bucket];
        const auto [found, bNewComponent] = _locationMap.try_emplace( &component, Location{ bucket, static_cast<uint32>( members.size() ) } );
        if ( bNewComponent )
        {
            members.push_back( Member{ &component, {}, scope, SW_TRUE } );
        }
        else if ( found->second._bucket != bucket )
        {
            // 한 구성원은 한 단계다 — 그룹마다 단계가 다르면 차례(단계 버킷의 넣은 차례)를 하나로 정할 수 없다.
            SW_LOG_ERROR_ID( "FixedStepTickList.PhaseMismatch", "Fixed step: a component registered groups in two phases (%# and %#) - the later group is ignored",
                             found->second._bucket, bucket );
            return false;
        }
        FixedStepBatchFunction& slot = _memberLists[found->second._bucket][found->second._index]._functions[group];
        if ( slot != nullptr )
            return false;
        slot    = pFunction;
        _bStale = SW_TRUE;
        return true;
    }

    bool FixedStepTickList::isRegistered( const Component& component, FixedStepGroup group ) const
    {
        const auto found = _locationMap.find( &component );
        return found != _locationMap.end() && _memberLists[found->second._bucket][found->second._index]._functions[group] != nullptr;
    }

    bool FixedStepTickList::remove( const Component& component )
    {
        const auto found = _locationMap.find( &component );
        if ( found == _locationMap.end() )
            return false;
        const Location  location = found->second;
        vector<Member>& members  = _memberLists[location._bucket];
        _locationMap.erase( found );
        // 끝 구성원을 그 자리로 옮긴다(물리 단계 목록과 같은 차례 규칙 — 파일 머리말).
        if ( location._index + 1 != members.size() )
        {
            members[location._index]                                  = members.back();
            _locationMap[members[location._index]._pComponent]._index = location._index;
        }
        members.pop_back();
        _bStale = SW_TRUE; // 구간이 지운 구성원을 가리키지 않게 다음 그룹 전에 다시 짓는다
        return true;
    }

    bool FixedStepTickList::setEnabled( const Component& component, bool bEnabled )
    {
        const auto found = _locationMap.find( &component );
        if ( found == _locationMap.end() )
            return false;
        // 지금 값과 견주어 일찍 돌아가지 않는다 — 구간을 지을 때의 값만 본다(늦은 비교 결함이 없다).
        _memberLists[found->second._bucket][found->second._index]._bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
        _bStale                                                             = SW_TRUE;
        return true;
    }

    bool FixedStepTickList::isEnabled( const Component& component ) const
    {
        const auto found = _locationMap.find( &component );
        return found != _locationMap.end() && _memberLists[found->second._bucket][found->second._index]._bEnabled == SW_TRUE;
    }

    void FixedStepTickList::refresh()
    {
        if ( _bStale == SW_FALSE )
            return;
        _bStale = SW_FALSE;
        for ( const FixedStepGroup group : EnumRange<FixedStepGroup>{} )
        {
            vector<Component*>& components = _componentLists[group];
            vector<Run>&        runs       = _runLists[group];
            components.clear();
            runs.clear();
            for ( const vector<Member>& members : _memberLists )
            {
                for ( const Member& member : members )
                {
                    const FixedStepBatchFunction pFunction = member._functions[group];
                    if ( member._bEnabled == SW_FALSE || pFunction == nullptr )
                        continue;
                    // 차례 그대로 이어진 같은 함수(같은 메서드)만 한 구간이다(차례를 지킨다 — 파일 머리말).
                    const bool bExtend = runs.empty() == false && runs.back()._pFunction == pFunction && runs.back()._scope == member._scope &&
                                         runs.back()._start + runs.back()._count == static_cast<uint32>( components.size() );
                    if ( bExtend )
                        ++runs.back()._count;
                    else
                        runs.push_back( Run{ pFunction, static_cast<uint32>( components.size() ), 1, member._scope } );
                    components.push_back( member._pComponent );
                }
            }
        }
    }

    uint32 FixedStepTickList::run( FixedStepGroup group, const FixedStepContext& context, const ScopedStructuralFreeze& /*freeze*/ )
    {
        refresh();
        // 구간은 이 그룹을 도는 동안 다시 짓지 않는다 — 훅 안의 켜고 끄기 · 빼기는 다음 그룹부터 맞다(파일 머리말).
        const vector<Component*>&  components  = _componentLists[group];
        const FixedStepClockGroup& clockGroup  = context.getClockGroup();
        const bool                 bEveryClock = clockGroup._fastClocks.empty();
        uint32                     calledCount = 0;
        for ( const Run& run : _runLists[group] )
        {
            if ( bEveryClock || run._scope == FixedStepScope::EveryClockGroup )
            {
                run._pFunction( context, components.data() + run._start, run._count );
                calledCount += run._count;
                continue;
            }
            // 빠른 시계가 있으면 이 묶음의 오브젝트만 이어진 조각으로 부른다(차례는 그대로).
            const uint32 end   = run._start + run._count;
            uint32       start = run._start;
            for ( uint32 index = run._start; index <= end; ++index )
            {
                if ( index < end && clockGroup.contains( components[index]->getOwner().getTimeClock() ) )
                    continue;
                if ( index > start )
                {
                    run._pFunction( context, components.data() + start, index - start );
                    calledCount += index - start;
                }
                start = index + 1u;
            }
        }
        return calledCount;
    }
} // namespace sw
