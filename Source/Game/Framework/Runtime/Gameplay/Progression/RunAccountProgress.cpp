#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    namespace
    {
        struct RunAccountProgressInternal
        {
            static void serializeRankList( StateIO& io, vector<SkillRank>& inoutListRank )
            {
                io.list( inoutListRank, []( StateIO& element, SkillRank& rank )
                {
                    element.value( rank._id );
                    element.value( rank._rank );
                } );
            }

            /** @brief 랭크가 모두 카탈로그의 @p kind 선택지이고, 겹치지 않고, 1 ~ 최대 안이면 true 입니다. */
            static bool isAllowedBuild( const RunUpgradeCatalog& catalog, const RunBuild& build, RunUpgradeKind kind )
            {
                for ( const SkillRank& rank : build._listRank )
                {
                    const RunUpgradeDef* const pDef = catalog.find( rank._id );
                    int32                      same = 0;
                    for ( const SkillRank& other : build._listRank )
                    {
                        same += other._id == rank._id ? 1 : 0;
                    }
                    const bool bAllowed = pDef != nullptr && pDef->_kind == kind && same == 1 && 1 <= rank._rank && rank._rank <= pDef->_maxRank;
                    if ( bAllowed == false )
                        return false;
                }
                return true;
            }
        };
    } // namespace

    void RunAccountProgress::serializeState( StateIO& io )
    {
        using Internal = RunAccountProgressInternal;

        io.header( kStateFormat );
        io.value( _gold );
        io.value( _runCount );
        io.value( _deathCount );
        io.value( _heatCleared );
        io.value( _keepsakeID );
        Internal::serializeRankList( io, _permanent._listRank );
        Internal::serializeRankList( io, _conditions._listRank );
        Internal::serializeRankList( io, _bondBuild._listRank );
        io.list( _listRescued );
        const bool bNonNegative = 0 <= _gold && 0 <= _runCount && 0 <= _deathCount && 0 <= _heatCleared;
        const bool bRescued     = VectorUtil::contains( _listRescued, hashed_string{} ) == false && VectorUtil::findDuplicate( _listRescued ) == nullptr;
        (void)io.validate( bNonNegative && bRescued );
        io.end();
    }

    bool RunAccountProgress::isAllowed( const RunUpgradeCatalog& catalog ) const
    {
        using Internal = RunAccountProgressInternal;

        if ( _keepsakeID.empty() == false && _bondBuild.getRank( _keepsakeID ) == 0 )
            return false;
        return Internal::isAllowedBuild( catalog, _permanent, RunUpgradeKind::Permanent ) && Internal::isAllowedBuild( catalog, _conditions, RunUpgradeKind::Condition ) &&
               Internal::isAllowedBuild( catalog, _bondBuild, RunUpgradeKind::Keepsake );
    }

    void RunAccountProgress::load( const RunUpgradeCatalog& catalog, const GameModeComponent& gameMode )
    {
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats == nullptr )
            return;
        RunAccountProgress read  = *this;
        const bool         bRead = pStats->readProgress( gameMode, read );
        if ( bRead && read.isAllowed( catalog ) )
        {
            *this = std::move( read );
            return;
        }
        if ( bRead )
            pStats->refuseProgress( gameMode ); // 바이트는 읽혀 서브시스템이 거절을 모른다 — 알려야 이 실행의 `save` 가 그 파일을 덮지 않는다
        SW_LOG_ERROR_ID( "RunAccountProgress.Refused", "Run progress '%#' does not fit the upgrade catalog - this run starts empty and the file is left as it is", string( gameMode.getProgressFile() ).c_str() );
    }

    void RunAccountProgress::save( const GameModeComponent& gameMode ) const
    {
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats == nullptr || pStats->writeProgress( gameMode, *this ) == false )
            SW_LOG_WARNING_ID( "RunAccountProgress.NotSaved", "Run progress '%#' could not be saved - it is lost when this game ends", string( gameMode.getProgressFile() ).c_str() );
    }
} // namespace sw
