#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/PathRules.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/System/Config/GameConfig.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Base/Save/Local/LocalStoreBackendDesc.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

namespace sw
{
    namespace
    {
        struct PlayerStatsSubsystemInternal
        {
            static constexpr const utf8* kPlatformFolderName = "platform";
        };
    } // namespace

    PlayerStatsSubsystem::PlayerStatsSubsystem( const GameSettings& settings )
        : PlayerStatsSubsystem{ settings, unique_ptr<LocalPlatformServices>{} }
    {
    }

    PlayerStatsSubsystem::PlayerStatsSubsystem( const GameSettings& settings, unique_ptr<LocalPlatformServices> platform )
        : _settings{ settings }
        , _catalog{}
        , _pPlatform{ std::move( platform ) }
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

    SubsystemInitResult PlayerStatsSubsystem::initializeSubsystem()
    {
        using Internal = PlayerStatsSubsystemInternal;
        if ( _settings._statCatalog.isSet() == false )
            return SubsystemInitResult::Succeeded; // 통계를 쓰지 않는 게임이다
        const UserSettingsSubsystem* const pUserSettings = game::findSubsystem<UserSettingsSubsystem>();
        // 전용 서버에는 설정 객체가 있어도 기동 단계(`kClient`)가 돌지 않아 저장 자리가 비어 있다 — 객체의 유무가 아니라 자리로 가른다.
        // 플랫폼을 받은 호스트(생성자)는 저장 자리가 이미 있어 사용자 설정을 보지 않는다.
        const bool bUserFile = pUserSettings != nullptr && pUserSettings->getUserFilePath().empty() == false;
        if ( _pPlatform == nullptr && bUserFile == false )
        {
            SW_LOG_INFO_ID( "PlayerStatsSubsystem.NoPlayerHost", "Player stats: this host has no user settings file (dedicated server) - '%#' is not used", _settings._statCatalog.c_str() );
            return SubsystemInitResult::Succeeded;
        }
        _catalog.bind( SharedAssetCache<StatCatalog>::acquire( _settings._statCatalog.get() ) );
        const StatCatalog* const pCatalog = _catalog.findBound();
        if ( pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "PlayerStatsSubsystem.CatalogNotRead", "Player stats: the stat catalog '%#' could not be read", _settings._statCatalog.c_str() );
            return SubsystemInitResult::Failed;
        }
        if ( _pPlatform == nullptr )
        {
            const string       gameName = game::getSubsystem<const GameConfig>()._gameName;
            const AbsolutePath folder   = pUserSettings->getUserFilePath().getParent().join( Internal::kPlatformFolderName ).join( gameName );
            // 플랫폼 상태는 세이브와 다른 자리에 둔다(스토어 계정의 몫, 스팀 클라우드 자리). 봉인 없는 슬롯만 써서 암호 인터페이스를 받지 않는다.
            const LocalStoreDesc              config{ LocalStoreBackendDesc::kFileBackendName, LocalStoreLocation::absolute( folder ) };
            expected<unique_ptr<ILocalStore>> store = LocalStoreBackendDesc::createLocalStore( gameName, config, LocalSealContext{} );
            if ( store.has_value() == false )
            {
                SW_LOG_ERROR_ID( "PlayerStatsSubsystem.PlatformStoreNotOpened", "Player stats: the local platform store in '%#' could not be opened: %#", folder.c_str(), store.error() );
                return SubsystemInitResult::Failed;
            }
            _pPlatform = make_unique<LocalPlatformServices>( std::move( *store ) );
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
        const bool bSaved = writeStateFile( kStatsCloudFile, *_stats ) && writeStateFile( kAchievementsCloudFile, *_achievements );
        if ( bSaved == false )
            SW_LOG_WARNING_ID( "PlayerStatsSubsystem.NotSaved", "Player stats: the progress could not be written to platform '%#'", _pPlatform->getStoreName() );
        return bSaved;
    }

    bool PlayerStatsSubsystem::writeProgressFile( string_view fileName, vector<uint8> bytes )
    {
        return _pPlatform != nullptr && _pPlatform->writeCloudFile( fileName, std::move( bytes ) );
    }

    bool PlayerStatsSubsystem::readProgressFile( string_view fileName, vector<uint8>& outBytes )
    {
        outBytes.clear();
        return _pPlatform != nullptr && _pPlatform->readCloudFile( fileName, outBytes );
    }

    bool PlayerStatsSubsystem::isProgressFileRefused( string_view fileName ) const
    {
        return VectorUtil::contains( _listRefusedProgressFile, string( fileName ) );
    }

    void PlayerStatsSubsystem::markProgressFile( string_view fileName, bool bRead )
    {
        const string name( fileName );
        (void)VectorUtil::removeSingle( _listRefusedProgressFile, name );
        if ( bRead == false )
            _listRefusedProgressFile.push_back( name );
    }

    void PlayerStatsSubsystem::discardRefusedProgress( const GameModeComponent& gameMode )
    {
        (void)VectorUtil::removeSingle( _listRefusedProgressFile, string( findProgressFileName( gameMode ) ) );
    }

    string_view PlayerStatsSubsystem::findProgressFileName( const GameModeComponent& gameMode )
    {
        const string_view fileName = gameMode.getProgressFile();
        string            slot( LocalPlatformServices::kCloudSlotPrefix );
        slot.append( fileName.data(), fileName.size() );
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
