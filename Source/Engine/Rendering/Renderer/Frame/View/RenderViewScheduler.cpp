#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/RenderViewScheduler.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 갱신 시각 비교의 여유(초)입니다. 60 Hz 프레임 여섯이 0.1 초에 조금 못 미쳐 한 프레임 늦게 그리는 일을 막습니다. */
        constexpr float64 kTimeSlack = MathUtil::kLooseEpsilon;
        /** @brief 처음 보는 뷰의 늦은 정도입니다. 어떤 기다린 뷰보다 먼저 그립니다. */
        constexpr float64 kNeverRenderedOverdue = 1.0e30;
    } // namespace

    RenderViewScheduler::RenderViewScheduler()
        : _listEntry{}
        , _listScratchListOverdue{}
        , _listScratchRenderCount{}
        , _listScratchEntryIndex{}
        , _listScratchListOrder{}
        , _listScratchCandidate{}
        , _listScratchCameraOutput{}
        , _listScratchListed{}
        , _listScratchRender{}
    {
    }

    uint32 RenderViewScheduler::getOrCreateEntryIndex( uint64 viewID )
    {
        const Entry* pFound = VectorUtil::findBy<&Entry::_viewID>( _listEntry, viewID );
        if ( pFound != nullptr )
            return static_cast<uint32>( pFound - _listEntry.data() );
        Entry entry;
        entry._viewID = viewID;
        _listEntry.push_back( entry );
        return static_cast<uint32>( _listEntry.size() - 1 );
    }

    bool RenderViewScheduler::hasRendered( uint64 viewID ) const
    {
        const Entry* pFound = VectorUtil::findBy<&Entry::_viewID>( _listEntry, viewID );
        return pFound != nullptr && pFound->_lastRenderTime >= 0.0;
    }

    uint32 RenderViewScheduler::schedule( float64 now, const Candidate* pCandidate, uint32 candidateCount, uint32 maxListed, const RenderViewBudget& budget, uint8* pOutListed,
                                          uint8* pOutRender )
    {
        uint32 chosenCount = 0;
        for ( Entry& entry : _listEntry )
        {
            entry._bSeen = SW_FALSE;
        }

        // 후보마다 늦은 정도를 먼저 구하고(기록도 이때 본 것으로 적는다), 자리를 보이는 것 → 늦은 것 → 덜 그린 것 순으로 준다.
        _listScratchListOverdue.resize( candidateCount );
        _listScratchListOrder.resize( candidateCount );
        _listScratchRenderCount.resize( candidateCount );
        _listScratchEntryIndex.resize( candidateCount ); // 기록은 이 반복에서만 늘고 지우기는 맨 끝이라 번호가 끝까지 유효하다
        for ( uint32 index = 0; index < candidateCount; ++index )
        {
            const Candidate& candidate    = pCandidate[index];
            const uint32     entryIndex   = getOrCreateEntryIndex( candidate._viewID );
            Entry&           entry        = _listEntry[entryIndex];
            entry._bSeen                  = SW_TRUE;
            _listScratchEntryIndex[index] = entryIndex;
            float64 overdue               = kNeverRenderedOverdue;
            if ( entry._lastRenderTime >= 0.0 )
            {
                const float64 interval = candidate._updateRate > 0.0f ? 1.0 / static_cast<float64>( candidate._updateRate ) : 0.0;
                overdue                = ( now - entry._lastRenderTime ) - interval;
            }
            _listScratchListOverdue[index] = overdue;
            _listScratchListOrder[index]   = index;
            _listScratchRenderCount[index] = entry._renderCount;
            pOutListed[index]              = SW_FALSE;
            pOutRender[index]              = SW_FALSE;
        }
        VectorUtil::sort<SortStability::Stable>( _listScratchListOrder, [&]( uint32 lhs, uint32 rhs )
        {
            if ( pCandidate[lhs]._bVisible != pCandidate[rhs]._bVisible )
                return pCandidate[lhs]._bVisible != SW_FALSE;
            if ( _listScratchListOverdue[lhs] != _listScratchListOverdue[rhs] )
                return _listScratchListOverdue[lhs] > _listScratchListOverdue[rhs];
            return _listScratchRenderCount[lhs] < _listScratchRenderCount[rhs];
        } );
        const uint32 listedCount = candidateCount < maxListed ? candidateCount : maxListed;
        for ( uint32 order = 0; order < listedCount; ++order )
        {
            pOutListed[_listScratchListOrder[order]] = SW_TRUE;
        }

        // 자리 순서(보이는 것 → 늦은 것 → 덜 그린 것)가 곧 예산을 채우는 순서다. 가장 늦은 것부터 예산이 찰 때까지 고르고,
        // 뽑지 못한 뷰는 시각이 그대로라 다음 프레임에 더 늦은 채로 다시 겨룬다.
        uint32 budgetedCount = 0;
        uint64 pixelCount    = 0;
        bool   bBudgetFull   = false;
        for ( uint32 order = 0; order < listedCount; ++order )
        {
            const uint32     index     = _listScratchListOrder[order];
            const Candidate& candidate = pCandidate[index];
            if ( candidate._bVisible == SW_FALSE )
                break; // 보이는 뷰가 앞에 모여 있다
            if ( _listScratchListOverdue[index] + kTimeSlack < 0.0 )
                continue; // 아직 때가 아니다
            if ( candidate._bBudgeted == SW_FALSE )
            {
                pOutRender[index] = SW_TRUE;
                ++chosenCount;
                continue;
            }
            // 예산이 찬 뒤에도 돌기는 계속한다 — 뒤의 예산 면제 뷰(화면 사각형)는 그려야 한다.
            if ( bBudgetFull )
                continue;
            const uint64 nextPixel  = pixelCount + candidate._pixelCount;
            const bool   bCountFull = budget._maxViewCount > 0 && budgetedCount >= budget._maxViewCount;
            const bool   bPixelOver = budget._maxPixelCount > 0 && budgetedCount > 0 && nextPixel > budget._maxPixelCount;
            bBudgetFull             = bCountFull || bPixelOver;
            if ( bBudgetFull )
                continue; // 건너뛰어 작은 뷰로 채우지 않는다 — 큰 뷰가 굶는다
            pOutRender[index] = SW_TRUE;
            pixelCount        = nextPixel;
            ++budgetedCount;
        }
        chosenCount += budgetedCount;

        for ( uint32 index = 0; index < candidateCount; ++index )
        {
            if ( pOutRender[index] == SW_FALSE )
                continue;
            Entry& entry = _listEntry[_listScratchEntryIndex[index]];
            // 한 주기 안에서 늦었으면 때가 됐던 시각을 적는다. 그린 시각을 적으면 늦은 만큼이 쌓여, 60 Hz 뷰가 60 fps 근처에서 한 프레임씩 걸러 그려진다.
            // 한 주기 넘게 늦었으면(처음 본 뷰 포함) 지금부터 다시 센다 — 밀린 몫을 몰아 그리지 않는다.
            const float32 updateRate = pCandidate[index]._updateRate;
            const float64 overdue    = _listScratchListOverdue[index];
            const bool    bOnBeat    = updateRate > 0.0f && overdue < 1.0 / static_cast<float64>( updateRate );
            entry._lastRenderTime    = bOnBeat ? now - overdue : now;
            ++entry._renderCount;
        }
        // 이번 후보에 없는 뷰(카메라가 사라졌다)는 잊는다.
        VectorUtil::removeIf( _listEntry, []( const Entry& entry )
        { return entry._bSeen == SW_FALSE; } );
        return chosenCount;
    }
} // namespace sw
