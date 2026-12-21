#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/AchievementTracker.h"

#include "Core/Algorithm/VectorUtil.h"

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
        , _platform{ platform }
    {
        const vector<AchievementDef>& listAchievement = catalog.getAchievements();
        for ( uint32 index = 0; index < static_cast<uint32>( listAchievement.size() ); ++index )
        {
            _mapWatchers[listAchievement[index]._statID].push_back( index );
        }
        _statSubscription = stats.registerChangeListener( SW_DELEGATE_METHOD( PlayerStats::ChangeDelegate, &AchievementTracker::onStatChanged, this ) );
    }

    bool AchievementTracker::validate( const StatCatalog& catalog )
    {
        for ( const AchievementDef& achievement : catalog.getAchievements() )
        {
            if ( catalog.findStat( achievement._statID ) == nullptr )
            {
                SW_LOG_ERROR_ID( "AchievementTracker.UnknownStat", "Achievement '%#' watches stat '%#', which the stat catalog does not define", achievement._id.c_str(), achievement._statID.c_str() );
                return false;
            }
        }
        return true;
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
        using Internal = AchievementTrackerInternal;
        if ( _platform.setStat( change._id.c_str(), PlayerStats::toCount( change._newValue ) ) == false )
            SW_LOG_WARNING_ID( "AchievementTracker.PlatformRefusedStat", "Platform '%#' refused stat '%#'", _platform.getStoreName(), change._id.c_str() );
        const auto itWatchers = _mapWatchers.find( change._id );
        if ( itWatchers == _mapWatchers.end() )
            return;
        const vector<AchievementDef>& listAchievement = _catalog.getAchievements();
        for ( const uint32 index : itWatchers->second )
        {
            const AchievementDef& achievement = listAchievement[index];
            if ( isUnlocked( achievement._id ) == false && Internal::isPastThreshold( change._kind, change._newValue, achievement._threshold ) )
                unlock( achievement );
        }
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
