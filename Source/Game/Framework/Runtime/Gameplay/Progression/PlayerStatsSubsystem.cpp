#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/PathRules.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

namespace sw
{
    PlayerStatsSubsystem::PlayerStatsSubsystem( const GameSettings& settings )
        : _settings{ settings }
        , _catalog{}
        , _pPlatform{}
        , _stats{}
        , _achievements{}
        , _unlockSubscription{}
        , _listRefusedProgressFile{}
    {
    }

    PlayerStatsSubsystem::~PlayerStatsSubsystem()
    {
        shutdownSubsystem();
    }

    void PlayerStatsSubsystem::setPlatform( unique_ptr<LocalPlatformServices> platform )
    {
        SW_ASSERT( isActive() == false ); // 열린 추적기가 앞 플랫폼을 빌려 쥔다 — 기동 앞에 한 번 넣는다
        _pPlatform = std::move( platform );
    }

    SubsystemInitResult PlayerStatsSubsystem::initializeSubsystem()
    {
        if ( _settings._statCatalog.isSet() == false )
            return SubsystemInitResult::Succeeded; // 통계를 쓰지 않는 게임이다
        // 저장 자리는 호스트가 열어 넣는다(`setPlatform`). 받지 못했으면 플레이어가 없는 호스트다.
        if ( _pPlatform == nullptr )
        {
            SW_LOG_INFO_ID( "PlayerStatsSubsystem.NoPlayerHost", "Player stats: this host has no user settings file (dedicated server) - '%#' is not used", _settings._statCatalog.c_str() );
            return SubsystemInitResult::Succeeded;
        }
        _catalog.bind( SharedAssetCache<StatCatalog>::loadRetained( _settings._statCatalog.get() ) ); // 인스턴스가 다시 설 때 파일이 그대로면 다시 읽지 않는다
        const StatCatalog* const pCatalog = _catalog.findBound();
        if ( pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "PlayerStatsSubsystem.CatalogNotRead", "Player stats: the stat catalog '%#' could not be read", _settings._statCatalog.c_str() );
            return SubsystemInitResult::Failed;
        }
        if ( openCatalog( *pCatalog ) == false )
        {
            _pPlatform.reset();
            return SubsystemInitResult::Failed; // 까닭은 추적기가 남겼다
        }
        loadFromPlatform();
        SW_LOG_INFO_ID( "PlayerStatsSubsystem.Ready", "Player stats: %# stats, %# achievements (%# unlocked) on platform '%#'", static_cast<uint32>( pCatalog->getStats().size() ),
                        static_cast<uint32>( pCatalog->getAchievements().size() ), _achievements->getUnlockedCount(), _pPlatform->getStoreName() );
        return SubsystemInitResult::Succeeded;
    }

    void PlayerStatsSubsystem::shutdownSubsystem()
    {
        if ( _pPlatform == nullptr )
            return;
        (void)save();
        _pPlatform->update();
        closeCatalog();
        _pPlatform.reset();
        _catalog.reset();
    }

    void PlayerStatsSubsystem::update()
    {
        if ( _pPlatform == nullptr )
            return;
        // 정의가 다시 읽혔으면 지금 진행을 쓰고 새 판에 열어 다시 읽는다(항목은 id 로 다시 찾는다). 다시 열 때까지 앞 판을 쥔다.
        _catalog.relink( [this]( const StatCatalog& catalog )
        {
            (void)save();
            if ( openCatalog( catalog ) )
                loadFromPlatform();
            else
                SW_LOG_ERROR_ID( "PlayerStatsSubsystem.ReloadedCatalogRefused", "Player stats: the reloaded stat catalog '%#' is not used (see the messages above) - no achievement is tracked", _settings._statCatalog.c_str() );
        } );
        _pPlatform->update();
    }

    bool PlayerStatsSubsystem::openCatalog( const StatCatalog& catalog )
    {
        closeCatalog();
        if ( AchievementTracker::validate( catalog ) == false )
            return false;
        _stats.emplace( catalog );
        _achievements.emplace( catalog, *_stats, *_pPlatform );
        _unlockSubscription = _achievements->registerUnlockListener( SW_DELEGATE_METHOD( AchievementTracker::UnlockDelegate, &PlayerStatsSubsystem::onAchievementUnlocked, this ) );
        return true;
    }

    void PlayerStatsSubsystem::closeCatalog()
    {
        _unlockSubscription.reset();
        _achievements.reset();
        _stats.reset();
    }

    bool PlayerStatsSubsystem::save()
    {
        if ( _pPlatform == nullptr || isActive() == false )
            return false; // 닫힌 동안(거절한 다시 읽기 뒤)은 쓰지 않는다 — 빈 상태가 플랫폼의 진행을 덮는다
        // 따로 쓴다 — 읽지 못해 덮지 않는 파일(`readStateFile`)이 한쪽이어도 다른 쪽은 남긴다.
        const bool bStatsSaved        = writeStateFile( kStatsCloudFile, *_stats );
        const bool bAchievementsSaved = writeStateFile( kAchievementsCloudFile, *_achievements );
        const bool bSaved             = bStatsSaved && bAchievementsSaved;
        if ( bSaved == false )
            SW_LOG_WARNING_ID( "PlayerStatsSubsystem.NotSaved", "Player stats: the progress could not be written to platform '%#'", _pPlatform->getStoreName() );
        return bSaved;
    }

    bool PlayerStatsSubsystem::writeProgressFile( string_view fileName, vector<uint8> bytes )
    {
        return _pPlatform != nullptr && _pPlatform->writeCloudFile( fileName, std::move( bytes ) );
    }

    ReadResult PlayerStatsSubsystem::readProgressFile( string_view fileName, vector<uint8>& outBytes )
    {
        outBytes.clear();
        return _pPlatform != nullptr ? _pPlatform->readCloudFile( fileName, outBytes ) : ReadResult::Missing;
    }

    bool PlayerStatsSubsystem::isProgressFileRefused( string_view fileName ) const
    {
        return VectorUtil::contains( _listRefusedProgressFile, string( fileName ) );
    }

    void PlayerStatsSubsystem::recordProgressRead( string_view fileName, bool bRead )
    {
        const string name( fileName );
        (void)VectorUtil::removeSingle( _listRefusedProgressFile, name );
        if ( bRead == false )
            _listRefusedProgressFile.push_back( name );
    }

    void PlayerStatsSubsystem::refuseProgress( const GameModeComponent& gameMode, const utf8* pReason )
    {
        PlayerStatsSubsystem* const pStats = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats != nullptr )
            pStats->recordProgressRead( gameMode.getProgressFile(), false );
        reportProgressRefused( gameMode.getProgressFile(), pReason );
    }

    void PlayerStatsSubsystem::discardRefusedProgress( const GameModeComponent& gameMode )
    {
        PlayerStatsSubsystem* const pStats = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats != nullptr )
            (void)VectorUtil::removeSingle( pStats->_listRefusedProgressFile, string( gameMode.getProgressFile() ) );
    }

    void PlayerStatsSubsystem::reportProgressNotStored( string_view fileName )
    {
        SW_LOG_INFO_ID( "PlayerStatsSubsystem.ProgressNotStored", "Player stats: 이 호스트에는 저장 자리가 없어 진행 '%#' 은 이 실행 동안만 이어진다", string( fileName ).c_str() );
    }

    void PlayerStatsSubsystem::reportProgressRefused( string_view fileName, const utf8* pReason )
    {
        SW_LOG_ERROR_ID( "PlayerStatsSubsystem.ProgressRefused", "Player stats: 진행 파일 '%#' 을 쓰지 않는다(%#) — 저장한 진행 없이 열고, 진행을 초기화하기 전에는 그 파일을 덮지 않는다", string( fileName ).c_str(),
                         pReason );
    }

    void PlayerStatsSubsystem::reportProgressNotSaved( string_view fileName )
    {
        SW_LOG_WARNING_ID( "PlayerStatsSubsystem.ProgressNotSaved", "Player stats: 진행 파일 '%#' 을 쓰지 못했다 — 이 실행이 끝나면 그 진행은 사라진다", string( fileName ).c_str() );
    }

    void PlayerStatsSubsystem::discardRefusedStats()
    {
        (void)VectorUtil::removeSingle( _listRefusedProgressFile, string( kStatsCloudFile ) );
        (void)VectorUtil::removeSingle( _listRefusedProgressFile, string( kAchievementsCloudFile ) );
    }

    string_view PlayerStatsSubsystem::findProgressFileName( const GameModeComponent& gameMode )
    {
        const string_view fileName = gameMode.getProgressFile();
        const string      slot     = LocalPlatformServices::makeCloudSlotName( fileName );
        // 통계 · 업적 파일과 같은 이름이면 판의 진행이 그 파일을 덮는다.
        const bool bOwnFile = fileName == string_view( kStatsCloudFile ) || fileName == string_view( kAchievementsCloudFile );
        const bool bNamed   = fileName.empty() == false && bOwnFile == false;
        if ( bNamed && ILocalStore::isValidSlotName( slot ) )
            return fileName;
        SW_LOG_ERROR_ID( "PlayerStatsSubsystem.ProgressFileInvalid",
                         "Player stats: 디렉터 '%#' 의 진행 파일 이름 '%#' 을 쓸 수 없다 — 씬의 `_progressFile` 에 게임마다 다른 소문자 파일 이름을 적는다(진행을 읽지도 쓰지도 않는다)",
                         gameMode.getOwnerName().c_str(), string( fileName ).c_str() );
        return string_view{};
    }

    void PlayerStatsSubsystem::loadFromPlatform()
    {
        // 읽기는 알림을 내지 않는다 - 지난 실행에 푼 업적을 다시 풀지 않고, 플랫폼에는 아래에서 한 번에 다시 알린다.
        // 읽지 못한 파일은 이 실행이 빈 값으로 돌되 `save` 가 덮지 않는다(플랫폼 슬롯의 `_bStatsKept` 와 같은 규칙 — 일시적인 I/O 오류가 지난 기록을 지우지 않는다).
        if ( readStateFile( kStatsCloudFile, *_stats ) == false )
            SW_LOG_WARNING_ID( "PlayerStatsSubsystem.StatsUnreadable", "Player stats: '%#' on platform '%#' is damaged - the stats start empty", kStatsCloudFile, _pPlatform->getStoreName() );
        if ( readStateFile( kAchievementsCloudFile, *_achievements ) == false )
            SW_LOG_WARNING_ID( "PlayerStatsSubsystem.AchievementsUnreadable", "Player stats: '%#' on platform '%#' is damaged - no achievement is unlocked", kAchievementsCloudFile, _pPlatform->getStoreName() );
        _achievements->syncToPlatform();
    }

    void PlayerStatsSubsystem::onAchievementUnlocked( const AchievementDef& /*achievement*/ )
    {
        (void)save(); // 업적은 드물고 잃으면 안 된다 - 풀린 자리에서 쓴다. 통계는 종료와 함께 쓴다
    }
} // namespace sw
