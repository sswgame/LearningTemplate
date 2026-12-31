#include "pch.h"

#include "Core/String/ClosestName.h"

#include "Core/Base/CharUtil.h"
#include "Core/Container/vector.h"

#include <utility>

namespace sw
{
    namespace
    {
        /** @brief 이웃 뒤바꾸기를 1 로 세는 편집 거리(Optimal String Alignment)입니다. 줄 셋만 듭니다. */
        size_t computeEditDistance( string_view from, string_view to )
        {
            const size_t   width = to.size() + 1;
            vector<size_t> listCost( width * 3, 0 );
            size_t*        pBefore   = listCost.data(); // 두 줄 앞
            size_t*        pPrevious = pBefore + width;
            size_t*        pCurrent  = pPrevious + width;
            for ( size_t column = 0; column < width; ++column )
            {
                pPrevious[column] = column;
            }
            for ( size_t row = 1; row <= from.size(); ++row )
            {
                const utf8 fromChar = CharUtil::toLower( from[row - 1] );
                pCurrent[0]         = row;
                for ( size_t column = 1; column < width; ++column )
                {
                    const utf8   toChar   = CharUtil::toLower( to[column - 1] );
                    const size_t replace  = pPrevious[column - 1] + ( fromChar == toChar ? 0 : 1 );
                    const size_t edit     = ( pPrevious[column] < pCurrent[column - 1] ? pPrevious[column] : pCurrent[column - 1] ) + 1;
                    size_t       cost     = replace < edit ? replace : edit;
                    const bool   bSwapped = row > 1 && column > 1 && fromChar == CharUtil::toLower( to[column - 2] ) && toChar == CharUtil::toLower( from[row - 2] );
                    if ( bSwapped && pBefore[column - 2] + 1 < cost )
                        cost = pBefore[column - 2] + 1;
                    pCurrent[column] = cost;
                }
                std::swap( pBefore, pPrevious ); // 줄을 한 칸 민다 — 두 줄 앞의 버퍼가 다음 줄이 된다
                std::swap( pPrevious, pCurrent );
            }
            return pPrevious[to.size()];
        }
    } // namespace

    ClosestName::ClosestName( string_view unknownName )
        : _unknownName{ unknownName }
        , _best{}
        , _bestDistance{ ( unknownName.size() + 2 ) / 3 }
    {
    }

    void ClosestName::consider( string_view candidate )
    {
        const size_t longer  = candidate.size() > _unknownName.size() ? candidate.size() : _unknownName.size();
        const size_t shorter = candidate.size() + _unknownName.size() - longer;
        if ( shorter == 0 || longer - shorter > _bestDistance )
            return;
        const size_t distance = computeEditDistance( _unknownName, candidate );
        // 글자를 모두 바꿔야 하는 후보(`a` → `b`)는 비슷한 이름이 아니다.
        if ( distance > _bestDistance || distance >= longer )
            return;
        const bool bLaterTie = distance == _bestDistance && string_view( _best ) <= candidate;
        if ( _best.empty() == false && bLaterTie )
            return;
        _best         = string( candidate );
        _bestDistance = distance;
    }

    string ClosestName::makeHint() const
    {
        if ( _best.empty() )
            return string();
        string hint( " - 비슷한 이름: '" );
        hint += _best;
        hint += "'";
        return hint;
    }
} // namespace sw
