#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/AchievementTracker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"

#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"
#include "Game/Framework/Runtime/Online/Platform/IPlatformServices.h"

namespace sw
{
    namespace
    {
        struct AchievementTrackerInternal
        {
            static constexpr FormatDesc kStateFormat{ "ACHV" };

            /** @brief @p value 가 그 통계 종류로 문턱에 닿았는가입니다. 최소 통계는 작을수록 좋은 기록이라 문턱 이하다. */
            static bool isPastThreshold( StatKind kind, float64 value, float64 threshold ) { return kind == StatKind::Min ? value <= threshold : value >= threshold; }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AchievementTracker::AchievementTracker( const StatCatalog& catalog, PlayerStats& stats, IPlatformServices& platform )
        : _listUnlocked{}
        , _mapWatchers{}
        , _statSubscription{}
        , _unlockMulticast{}
        , _catalog{ catalog }
        , _stats{ stats }
        , _platform{ platform }
    {
        const vector<AchievementDef>& listAchievement = catalog.getAchievements();
        for ( uint32 index = 0; index < static_cast<uint32>( listAchievement.size() ); ++index )
        {
            for ( const AchievementCondition& condition : listAchievement[index]._listCondition )
            {
                VectorUtil::addUnique( _mapWatchers[condition._statID], index );
            }
        }
        _statSubscription = stats.registerChangeListener( SW_DELEGATE_METHOD( PlayerStats::ChangeDelegate, &AchievementTracker::onStatChanged, this ) );
    }

    bool AchievementTracker::validate( const StatCatalog& catalog )
    {
        for ( const AchievementDef& achievement : catalog.getAchievements() )
        {
            for ( const AchievementCondition& condition : achievement._listCondition )
            {
                if ( catalog.findStat( condition._statID ) == nullptr )
                {
                    SW_LOG_ERROR_ID( "AchievementTracker.UnknownStat", "Achievement '%#' watches stat '%#', which the stat catalog does not define", achievement._id.c_str(), condition._statID.c_str() );
                    return false;
                }
            }
            // 앞 단계 사슬을 업적 수만큼 따라가도 끝나지 않으면 돌고 도는 것이다.
            const AchievementDef* pStage    = &achievement;
            size_t                stepCount = 0;
            while ( pStage->_previousID.empty() == false )
            {
                const AchievementDef* const pPrevious = catalog.findAchievement( pStage->_previousID );
                ++stepCount;
                if ( pPrevious == nullptr || stepCount > catalog.getAchievements().size() )
                {
                    SW_LOG_ERROR_ID( "AchievementTracker.BadPrevious", "업적 '%#' 의 앞 단계 '%#' 가 없거나 사슬이 돌고 돕니다", achievement._id.c_str(), pStage->_previousID.c_str() );
                    return false;
                }
                pStage = pPrevious;
            }
        }
        return true;
    }

    bool AchievementTracker::isMet( const AchievementCondition& condition ) const
    {
        // 기록이 없는 통계의 0 은 최소 통계의 문턱 이하로 읽히므로 값이 있는지 먼저 본다.
        const StatDef* const pStat     = _catalog.findStat( condition._statID );
        const bool           bRecorded = pStat != nullptr && _stats.hasValue( condition._statID );
        return bRecorded && AchievementTrackerInternal::isPastThreshold( pStat->_kind, _stats.getValue( condition._statID ), condition._threshold );
    }

    float64 AchievementTracker::computeProgress( const AchievementDef& achievement ) const
    {
        if ( isUnlocked( achievement._id ) )
            return 1.0;
        if ( achievement._listCondition.empty() )
            return 0.0;
        float64 sum = 0.0;
        for ( const AchievementCondition& condition : achievement._listCondition )
        {
            const StatDef* const pStat = _catalog.findStat( condition._statID );
            // 최소 통계는 작을수록 좋아 비율이 진행이 아니다.
            const bool bHasRatio = pStat != nullptr && pStat->_kind != StatKind::Min;
            if ( isMet( condition ) )
                sum += 1.0;
            else if ( bHasRatio && condition._threshold > 0.0 )
                sum += MathUtil::clamp( _stats.getValue( condition._statID ) / condition._threshold, 0.0, 1.0 );
        }
        return sum / static_cast<float64>( achievement._listCondition.size() );
    }

    bool AchievementTracker::isUnlocked( const hashed_string& achievementID ) const
    {
        return VectorUtil::contains( _listUnlocked, achievementID );
    }

    void AchievementTracker::syncToPlatform()
    {
        for ( const hashed_string& achievementID : _listUnlocked )
        {
            if ( _platform.unlockAchievement( achievementID.c_str() ) == false )
                SW_LOG_WARNING_ID( "AchievementTracker.PlatformRefusedSync", "Platform '%#' refused achievement '%#'", _platform.getStoreName(), achievementID.c_str() );
        }
    }

    Subscription AchievementTracker::registerUnlockListener( const UnlockDelegate& listener )
    {
        return _unlockMulticast.add( listener );
    }

    void AchievementTracker::onStatChanged( const StatChange& change )
    {
        if ( _platform.setStat( change._id.c_str(), PlayerStats::toCount( change._newValue ) ) == false )
            SW_LOG_WARNING_ID( "AchievementTracker.PlatformRefusedStat", "Platform '%#' refused stat '%#'", _platform.getStoreName(), change._id.c_str() );
        const auto itWatchers = _mapWatchers.find( change._id );
        if ( itWatchers == _mapWatchers.end() )
            return;
        const vector<AchievementDef>& listAchievement = _catalog.getAchievements();
        for ( const uint32 index : itWatchers->second )
        {
            tryUnlock( listAchievement[index] );
        }
    }

    void AchievementTracker::tryUnlock( const AchievementDef& achievement )
    {
        const bool bWaitsPrevious = achievement._previousID.empty() == false && isUnlocked( achievement._previousID ) == false;
        if ( isUnlocked( achievement._id ) || bWaitsPrevious )
            return;
        for ( const AchievementCondition& condition : achievement._listCondition )
        {
            if ( isMet( condition ) == false )
                return;
        }
        unlock( achievement );
    }

    void AchievementTracker::unlock( const AchievementDef& achievement )
    {
        _listUnlocked.push_back( achievement._id );
        SW_LOG_INFO_ID( "AchievementTracker.Unlocked", "Achievement unlocked: %# (%#)", achievement._name.c_str(), achievement._id.c_str() );
        if ( _platform.unlockAchievement( achievement._id.c_str() ) == false )
        {
            SW_LOG_WARNING_ID( "AchievementTracker.PlatformRefusedUnlock", "Platform '%#' refused achievement '%#' - it stays unlocked here and is sent again on the next sync", _platform.getStoreName(),
                               achievement._id.c_str() );
        }
        _unlockMulticast.broadcast( achievement );
        // 다음 단계는 조건 통계가 이미 닿아 있으면 바로 풀린다(그 통계가 다시 바뀌기를 기다리지 않는다).
        for ( const AchievementDef& next : _catalog.getAchievements() )
        {
            if ( next._previousID == achievement._id )
                tryUnlock( next );
        }
    }

    void AchievementTracker::serializeState( StateIO& io )
    {
        using Internal = AchievementTrackerInternal;
        io.header( Internal::kStateFormat );
        if ( io.isOk() == false )
            return;
        if ( io.isWriting() )
        {
            io.list( _listUnlocked );
            return;
        }
        // 사본에 받아 끝까지 맞으면 바꾼다 - 깨진 파일이 푼 업적을 반쯤 지우지 않는다. 정의가 사라진 업적은 통계와 같이 경고하고 버린다(`PlayerStats::serializeState`).
        vector<hashed_string> listRead;
        io.list( listRead );
        io.end();
        if ( io.isOk() == false )
            return;
        _listUnlocked.clear();
        for ( const hashed_string& achievementID : listRead )
        {
            if ( _catalog.findAchievement( achievementID ) == nullptr )
            {
                SW_LOG_WARNING_ID( "AchievementTracker.SavedAchievementNoDefinition", "Saved achievement '%#' has no definition any more - dropped", achievementID.c_str() );
                continue;
            }
            VectorUtil::addUnique( _listUnlocked, achievementID );
        }
    }
} // namespace sw
