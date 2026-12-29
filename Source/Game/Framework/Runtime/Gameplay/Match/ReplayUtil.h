/**
 * @file ReplayUtil.h
 * @brief 결정적 판의 명령 기록을 다시 흘리는 공용 도우미입니다(리플레이 · 상태 읽기).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    /**
     * @struct ReplayUtil
     * @brief 판(`submit` · `step` · `getStepCount`)에 기록한 명령(`_step`)을 그 걸음에 넣으며 흘립니다. 판은 호출 전에 같은 씨앗으로 다시 열어 둡니다.
     */
    struct ReplayUtil
    {
        /** @brief 받아들인 명령을 지금 걸음(@p stepCount)을 새겨 기록합니다. `run` 이 그 걸음에 다시 넣는다. */
        template <typename TCommand>
        static void record( vector<TCommand>& listLog, const TCommand& command, uint32 stepCount )
        {
            listLog.push_back( command );
            listLog.back()._step = stepCount;
        }

        /** @brief @p stepCount 걸음까지 흘립니다. 명령이 거절되거나, 걸음이 나아가지 않거나(끝난 판), 남는 명령이 있으면 false 입니다. */
        template <typename TMatch, typename TCommand>
        [[nodiscard]] static bool run( TMatch& match, const vector<TCommand>& listCommand, uint32 stepCount )
        {
            size_t next = 0;
            while ( true )
            {
                while ( next < listCommand.size() && listCommand[next]._step == match.getStepCount() )
                {
                    if ( match.submit( listCommand[next] ) == false )
                        return false;
                    ++next;
                }
                const uint32 before = match.getStepCount();
                if ( before >= stepCount )
                    return next == listCommand.size();
                match.step();
                if ( match.getStepCount() == before )
                    return false;
            }
        }
    };
} // namespace sw
