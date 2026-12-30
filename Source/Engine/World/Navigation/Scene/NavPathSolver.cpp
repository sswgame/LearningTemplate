#include "pch.h"

#include "Engine/World/Navigation/Scene/NavPathSolver.h"

#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"
#include "Engine/World/Navigation/Scene/NavMeshStateTable.h"

namespace sw
{
    void NavPathSolver::prepareBatch( vector<Job>& inoutListJob, uint32 /*chunkCount*/ ) const
    {
        for ( Job& job : inoutListJob )
        {
            const NavMeshState* pState = _pStateTable->find( job._agentType );
            job._pState                = pState;
            if ( pState == nullptr )
                continue;
            job._searchExtent = pState->getSearchExtent();
            if ( job._bCustomFilter == false )
                job._filter = pState->getFilter();
        }
    }

    void NavPathSolver::solve( Job& inoutJob, uint32 /*chunkIndex*/ ) const
    {
        if ( inoutJob._pState == nullptr )
        {
            inoutJob._path = NavPath{};
            return;
        }
        // 동기 질의(`SceneNavigationSubsystem::findStreamingPath`)와 같은 함수 — 스트리밍 씬의 오르지 않은 타일 너머 끝을 실패로 끝내지 않는다. 상태는 `_path._status` 에도 있다.
        (void)inoutJob._pState->getStreamTiles().findPath( inoutJob._start, inoutJob._end, inoutJob._searchExtent, inoutJob._filter, inoutJob._path );
    }
} // namespace sw
