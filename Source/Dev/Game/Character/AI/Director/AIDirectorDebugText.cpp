/**
 * @file AIDirectorDebugText.cpp
 * @brief AI 감독의 디버그 설명 글(`describe` · `describeTrace`)입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 언리얼 Visual Logger 가 `ENABLE_VISUAL_LOG` 로 빠지는 자리다. 감독의 공개 읽기만 쓴다.
 */
#include "pch.h"

#include "Dev/Game/Character/AI/Director/AIDirectorDebugText.h"

#include "Core/String/StringBuilder.h"

#include "Game/Framework/Runtime/Character/AI/Director/AIDirector.h"
#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorProfile.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void AIDirectorDebugText::describe( const AIDirector& director, string& outText )
    {
        outText.clear();
        const AIDirectorProfile* const pProfile = director.getProfile();
        if ( pProfile == nullptr || director.getPhaseIndex() < 0 )
        {
            outText = "director: not initialized\n";
            return;
        }
        const float32                             time      = director.getTime();
        const float32                             phaseTime = director.getPhaseTime();
        const float32                             intensity = director.getIntensity();
        const AIDirectorPhaseDef&                 phase     = pProfile->getPhases()[static_cast<size_t>( director.getPhaseIndex() )];
        StringBuilder<constant::buffer::kMax4096> text;
        const optional<float32>                   calmSeconds = director.getIntensityModel().getCalmSeconds();
        if ( calmSeconds.has_value() )
            text.appendFormat( "director t=%.2fs phase '%#' (%.2fs) intensity %.2f calm %.2fs cycle %#\n", time, phase._id.c_str(), phaseTime, intensity, *calmSeconds, director.getCycle() );
        else
            text.appendFormat( "director t=%.2fs phase '%#' (%.2fs) intensity %.2f calm (never fought) cycle %#\n", time, phase._id.c_str(), phaseTime, intensity, director.getCycle() );
        if ( director.getSpawnTable() != nullptr )
        {
            const SpawnDirector& spawn = director.getSpawnDirector();
            text.appendFormat( "  spawn: budget %.2f scale %.2f alive %# pending '%#'\n", spawn.getBudget(), spawn.getBudgetScale(), spawn.getTotalAliveCount(), spawn.getPendingEntry().c_str() );
        }
        for ( size_t exitIndex = 0; exitIndex < phase._listExit.size(); ++exitIndex )
        {
            const AIDirectorExitDef& exit = phase._listExit[exitIndex];
            text.appendFormat( "  exit #%# -> '%#':", exitIndex, exit._to.c_str() );
            bool bBlocked = false;
            if ( phaseTime < exit._minTimeSeconds.toSecondsFloat32() )
            {
                text.appendFormat( " [minTime %.2f]", exit._minTimeSeconds.toSecondsFloat32() );
                bBlocked = true;
            }
            if ( exit._intensityAbove.has_value() && intensity < *exit._intensityAbove )
            {
                text.appendFormat( " [intensityAbove %.2f]", *exit._intensityAbove );
                bBlocked = true;
            }
            if ( exit._intensityBelow.has_value() && intensity > *exit._intensityBelow )
            {
                text.appendFormat( " [intensityBelow %.2f]", *exit._intensityBelow );
                bBlocked = true;
            }
            if ( calmSeconds.has_value() && *calmSeconds < exit._calmForSeconds.toSecondsFloat32() )
            {
                text.appendFormat( " [calmFor %.2f]", exit._calmForSeconds.toSecondsFloat32() );
                bBlocked = true;
            }
            text.append( bBlocked ? "\n" : " open\n" );
        }
        const vector<AIDirectorPoolDef>&   listPool      = pProfile->getPools();
        const vector<AIDirectorPoolState>& listPoolState = director.getPoolStates();
        for ( size_t poolIndex = 0; poolIndex < listPool.size() && poolIndex < listPoolState.size(); ++poolIndex )
        {
            const AIDirectorPoolDef&   pool  = listPool[poolIndex];
            const AIDirectorPoolState& state = listPoolState[poolIndex];
            text.appendFormat( "  pool '%#' (%#, %#)%#%# budget %.2f next %.2f\n", pool._id.c_str(), getEnumName( pool._kind ), getEnumName( pool._trigger ),
                               director.isPoolActive( pool ) ? "" : " [pacing]", director.isPoolCooledDown( pool, state ) ? "" : " [cooldown]", state._budget,
                               state._interval.getRemaining() );
            for ( size_t encounterIndex = 0; encounterIndex < pool._listEncounter.size(); ++encounterIndex )
            {
                const AIDirectorEncounterDef& encounter = pool._listEncounter[encounterIndex];
                const uint32                  mask      = director.computeBlockMask( static_cast<int32>( poolIndex ), static_cast<int32>( encounterIndex ) );
                text.appendFormat( "    %# %# w%.2f picked %#", mask == 0 ? "+" : "-", encounter._id.c_str(), encounter._weight, state._listEncounter[encounterIndex]._count );
                for ( uint32 bitIndex = 0; bitIndex < AIDirectorBlock::kCount; ++bitIndex )
                {
                    if ( ( mask & ( 1u << bitIndex ) ) != 0 )
                        text.appendFormat( " [%#]", AIDirectorBlock::getName( bitIndex ) );
                }
                text.append( "\n" );
            }
        }
        outText = text.c_str();
    }

    void AIDirectorDebugText::describeTrace( const AIDirector& director, string& outText )
    {
        outText.clear();
        for ( const AIDirectorEvent& event : director.getTrace() )
        {
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "[%.2fs] I=%.2f %# '%#'", event._time, event._intensity, getEnumName( event._kind ), event._id.c_str() );
            if ( event._source.empty() == false )
                line.appendFormat( " from '%#'", event._source.c_str() );
            if ( event._kind == AIDirectorEventKind::PhaseChanged )
                line.appendFormat( " exit %# cycle %#", event._detail, event._count );
            else
                line.appendFormat( " count %# scale %.2f", event._count, event._scale );
            if ( event._spawnID != 0 )
                line.appendFormat( " spawn #%#", event._spawnID );
            line.append( "\n" );
            outText += line.c_str();
        }
    }
} // namespace sw
