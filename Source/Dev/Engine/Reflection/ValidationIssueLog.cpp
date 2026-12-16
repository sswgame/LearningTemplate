/**
 * @file ValidationIssueLog.cpp
 * @brief 검증 결과 표(`ValidationIssueLog`)입니다. EngineDev 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Dev/Engine/Reflection/ValidationIssueLog.h"

#include "Core/Concurrency/ScopedLock.h"

namespace sw
{
    void ValidationIssueLog::replaceIssues( const uint64 sourceID, const vector<ValidationIssue>& listIssue )
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        foundIt     = _mapIssueBySource.find( sourceID );
        const bool        bRemovedAny = foundIt != _mapIssueBySource.end();
        if ( bRemovedAny )
        {
            _scannedIssueCount.add( foundIt->second.size() );
            // 인스펙터 편집은 프레임마다 다시 검증한다 — 같은 결과면 번호를 올리지 않아 맵 검사 패널이 목록을 다시 모으지 않는다.
            if ( foundIt->second == listIssue )
                return;
            _issueCount -= static_cast<uint32>( foundIt->second.size() );
            _mapIssueBySource.erase( foundIt );
        }
        if ( listIssue.empty() == false )
        {
            vector<ValidationIssue>& listStored = _mapIssueBySource[sourceID];
            listStored                          = listIssue;
            for ( ValidationIssue& issue : listStored )
            {
                issue._sourceID = sourceID;
            }
            _issueCount += static_cast<uint32>( listStored.size() );
        }
        if ( bRemovedAny || listIssue.empty() == false )
            _revision.fetch_add( 1, std::memory_order_acq_rel );
    }

    void ValidationIssueLog::removeSource( const uint64 sourceID )
    {
        replaceIssues( sourceID, {} );
    }

    void ValidationIssueLog::collectIssues( vector<ValidationIssue>& outListIssue ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        outListIssue.clear();
        outListIssue.reserve( _issueCount );
        for ( const auto& entry : _mapIssueBySource )
        {
            outListIssue.insert( outListIssue.end(), entry.second.begin(), entry.second.end() );
        }
    }

    uint32 ValidationIssueLog::getIssueCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _issueCount;
    }

    void ValidationIssueLog::clear()
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( _mapIssueBySource.empty() == false )
            _revision.fetch_add( 1, std::memory_order_acq_rel );
        _mapIssueBySource.clear();
        _issueCount = 0;
    }
} // namespace sw
