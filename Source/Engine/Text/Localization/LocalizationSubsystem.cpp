#include "pch.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Text/Localization/TextFormatter.h"

namespace sw
{
    SW_DEFINE_REGISTRY( LocalizationModuleProject::getEntries, LockedRegistrationList<const LocalizationModuleProject>, RegistrationOrder::Insertion )

    namespace
    {
        /** @struct LocalizationSubsystemInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct LocalizationSubsystemInternal
        {
            /** @brief 올라온 프로젝트 경로입니다(올린 순서, 사본). */
            static vector<string> collectProjectPaths()
            {
                return LocalizationModuleProject::getEntries().withLock( []( const RegistrationList<const LocalizationModuleProject>& list )
                {
                    vector<string> listPath;
                    for ( const LocalizationModuleProject* pProject : list.getItems() )
                    {
                        listPath.push_back( string( pProject->_pProjectPath ) );
                    }
                    return listPath;
                } );
            }

            /** @brief 등록 목록이 바뀔 때마다(올리기 · 빼기) 오르는 번호입니다. 맞추는 쪽(`LocalizationSubsystem::syncModuleProjects`)이 앞에 본 번호와 비교해 다시 맞출 때를 안다. */
            static uint32 getRegistrationGeneration()
            {
                return LocalizationModuleProject::getEntries().withLock( []( const RegistrationList<const LocalizationModuleProject>& list )
                { return list.getGeneration(); } );
            }

            /** @brief 이 구성이 프로젝트를 읽는 쪽입니다. 올리기와 다시 읽기가 같은 쪽을 읽는다 — 쿠킹본 구성의 팩에는 원문 · 번역 XML 이 없다(`.locres` 만). */
            static ContentSource getProjectSource() { return AssetIO::usesSource() ? ContentSource::Source : ContentSource::Cooked; }
        };
    } // namespace

    LocalizationSubsystem::LocalizationSubsystem()
        : _mutex{}
        , _bEngineInstance{ SW_FALSE }
        , _bModuleProjectsSynced{ SW_FALSE }
        , _bModuleProjectsComplete{ SW_FALSE }
        , _reserved{ 0 }
        , _projects{}
        , _lookup{}
        , _startupLanguage{}
        , _userLanguage{}
        , _timeZoneTable{}
        , _missingKeys{}
        , _textRevision{ 0 }
        , _syncedModuleProjectGeneration{ 0 }
        , _onLanguageChanged{}
    {
    }

    LocalizationSubsystem::~LocalizationSubsystem() = default;

    SubsystemInitResult LocalizationSubsystem::initializeSubsystem()
    {
        _bEngineInstance = SW_TRUE;
        return SubsystemInitResult::Succeeded;
    }

    // ------------------------------------------------------------------------------
    // 2) 데이터
    // ------------------------------------------------------------------------------
    bool LocalizationSubsystem::loadCultureTable( const AssetID& assetID )
    {
        // 주인의 id 입구를 지난다 — 읽기 · 해석 오류가 `<cultures>` 가 아니라 에셋 경로를 적는다.
        CultureTable loaded;
        if ( loaded.loadFromAsset( assetID ) == false )
            return false;
        {
            unique_lock<spin_lock> lock{ _mutex };
            _lookup.setCultureTable( std::move( loaded ), _projects );
        }
        _textRevision.fetch_add( 1, std::memory_order_relaxed );
        return true;
    }

    bool LocalizationSubsystem::loadTimeZoneTable( const AssetID& assetID )
    {
        TimeZoneTable loaded;
        if ( loaded.loadFromAsset( assetID ) == false )
            return false;
        unique_lock<spin_lock> lock{ _mutex };
        _timeZoneTable = std::move( loaded );
        return true;
    }

    bool LocalizationSubsystem::tryGetTimeZone( string_view zoneName, TimeZoneInfo& outZone ) const
    {
        shared_lock<spin_lock> lock{ _mutex };
        const TimeZoneInfo*    pZone = _timeZoneTable.findZone( zoneName );
        if ( pZone == nullptr )
            return false;
        outZone = *pZone;
        return true;
    }

    bool LocalizationSubsystem::mountProject( const AssetID& assetID, LocalizationScope scope )
    {
        return mountProjectFrom( assetID, scope, LocalizationSubsystemInternal::getProjectSource() );
    }

    bool LocalizationSubsystem::mountProjectFrom( const AssetID& assetID, LocalizationScope scope, ContentSource source )
    {
        optional<MountedLocalizationProject> project = MountedLocalizationProject::loadFromAsset( assetID, scope, source );
        if ( project.has_value() == false )
            return false;
        vector<MountedLocalizationProject> listIncoming;
        listIncoming.push_back( std::move( *project ) );
        return mountLoadedProjects( std::move( listIncoming ) );
    }

    bool LocalizationSubsystem::mountLoadedProjects( vector<MountedLocalizationProject> listIncoming )
    {
        if ( listIncoming.empty() )
            return true;
        vector<string> listPath;
        for ( const MountedLocalizationProject& incoming : listIncoming )
        {
            listPath.push_back( incoming._projectPath );
        }
        const expected<void> committed = commitProjects( std::move( listIncoming ) );
        for ( const string& path : listPath )
        {
            if ( committed.has_value() )
                SW_LOG_INFO_ID( "LocalizationSubsystem.MountedLocalizationProject", "Mounted localization project '%#'.", path );
            else
                SW_LOG_ERROR_ID( "LocalizationSubsystem.KeyHashCollision", "Localization project '%#' is not mounted: %#", path, committed.error() );
        }
        return committed.has_value();
    }

    expected<void> LocalizationSubsystem::commitProjects( vector<MountedLocalizationProject> listIncoming )
    {
        LanguageChange change;
        {
            unique_lock<spin_lock> lock{ _mutex };
            const expected<void>   added = _projects.addProjects( std::move( listIncoming ) );
            if ( added.has_value() == false )
                return added;
            change = rebuildLocked( _projects.getProjects().back()._project._sourceCulture );
        }
        publishTextChange( change );
        return {};
    }

    bool LocalizationSubsystem::syncModuleProjects()
    {
        // 번호는 목록을 읽기 전에 본다 — 그 사이에 등록이 바뀌면 다음 부름이 번호가 달라 다시 맞춘다.
        const uint32 registrationGeneration = LocalizationSubsystemInternal::getRegistrationGeneration();
        if ( _bModuleProjectsSynced != SW_FALSE && registrationGeneration == _syncedModuleProjectGeneration )
            return _bModuleProjectsComplete != SW_FALSE;

        const vector<string> listRegistered = LocalizationSubsystemInternal::collectProjectPaths();
        vector<string>       listToMount;
        LanguageChange       change;
        bool                 bRemoved{ false };
        {
            unique_lock<spin_lock> lock{ _mutex };
            bRemoved    = _projects.removeUnregisteredModuleProjects( listRegistered );
            listToMount = _projects.collectUnmountedModulePaths( listRegistered );
            if ( bRemoved )
                change = rebuildLocked( {} );
        }
        if ( bRemoved )
            publishTextChange( change );
        // 모두 읽은 뒤 한 번에 올린다. 키 충돌 검사와 실행 표 다시 짓기는 올린 프로젝트 전부를 훑어, 하나씩 올리면 모듈 수의 제곱으로 는다(키트 15 개에 2 초).
        bool                               bAllLoaded{ true };
        vector<MountedLocalizationProject> listIncoming;
        for ( const string& path : listToMount )
        {
            optional<MountedLocalizationProject> project = MountedLocalizationProject::loadFromAsset( AssetID{ path }, LocalizationScope::Module, LocalizationSubsystemInternal::getProjectSource() );
            if ( project.has_value() == false )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.ModuleProjectNotMounted", "Localization project '%#' of a loaded module is not (fully) loaded - its text would show as keys", path );
                bAllLoaded = false;
                continue;
            }
            listIncoming.push_back( std::move( *project ) );
        }
        const bool bComplete           = mountLoadedProjects( std::move( listIncoming ) ) && bAllLoaded;
        _syncedModuleProjectGeneration = registrationGeneration;
        _bModuleProjectsSynced         = SW_TRUE;
        _bModuleProjectsComplete       = bComplete ? SW_TRUE : SW_FALSE;
        return bComplete;
    }

    void LocalizationSubsystem::unmountProjects( LocalizationScope scope )
    {
        if ( scope == LocalizationScope::Module )
            _bModuleProjectsSynced = SW_FALSE;
        LanguageChange change;
        {
            unique_lock<spin_lock> lock{ _mutex };
            if ( _projects.removeProjects( scope ) == false )
                return;
            change = rebuildLocked( {} );
        }
        publishTextChange( change );
    }

    vector<string> LocalizationSubsystem::getMountedProjectNames() const
    {
        shared_lock<spin_lock> lock{ _mutex };
        vector<string>         listName;
        for ( const MountedLocalizationProject& project : _projects.getProjects() )
        {
            listName.push_back( project._project._name );
        }
        return listName;
    }

    void LocalizationSubsystem::copyStateFrom( const LocalizationSubsystem& source )
    {
        if ( &source == this )
            return;
        LocalizationProjectSet projects;
        CultureTable           cultureTable;
        TimeZoneTable          timeZoneTable;
        string                 fallbackLanguage;
        LanguageChange         change;
        {
            shared_lock<spin_lock> lock{ source._mutex };
            projects            = source._projects;
            cultureTable        = source._lookup.getCultureTable();
            timeZoneTable       = source._timeZoneTable;
            fallbackLanguage    = source._lookup.getFallbackLanguage();
            change._newLanguage = source._lookup.getCurrentLanguage();
        }
        {
            unique_lock<spin_lock> lock{ _mutex };
            change._oldLanguage = _lookup.getCurrentLanguage();
            _projects           = std::move( projects );
            _timeZoneTable      = std::move( timeZoneTable );
            _lookup.setFallbackLanguage( std::move( fallbackLanguage ) );
            _lookup.setCurrentLanguage( change._newLanguage );
            _lookup.setCultureTable( std::move( cultureTable ), _projects );
        }
        publishTextChange( change );
    }

    bool LocalizationSubsystem::loadLanguageFromDetachedText( string_view languageCode, string_view xmlText )
    {
        TranslationTable     table;
        const expected<void> read = languageCode.empty() ? expected<void>{ unexpected( Error{ Error::Type::InvalidArgument, "the language code is empty" } ) } : table.loadFromDetachedText( xmlText, "<memory>" );
        if ( read.has_value() == false )
        {
            SW_LOG_WARNING_ID( "LocalizationSubsystem.TranslationXMLNotLoaded", "Translation XML for '%#' is not loaded: %#", languageCode, read.error() );
            return false;
        }
        return mergeLooseTable( languageCode, table );
    }

    void LocalizationSubsystem::setString( string_view languageCode, const hashed_string& key, string_view value )
    {
        TranslationTable incoming;
        incoming.getOrCreateEntry( key.view() )._text = string( value );
        (void)mergeLooseTable( languageCode, incoming ); // 충돌은 mergeLooseTable 이 로그로 알린다
    }

    bool LocalizationSubsystem::mergeLooseTable( string_view languageCode, const TranslationTable& incoming )
    {
        const string   code = CultureTable::normalizeCode( languageCode );
        LanguageChange change;
        expected<void> added{};
        {
            unique_lock<spin_lock> lock{ _mutex };
            added = _projects.addLooseTable( code, incoming );
            if ( added.has_value() )
                change = rebuildLocked( code );
        }
        if ( added.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.KeyHashCollision", "Translation for '%#' is not loaded: %#", languageCode, added.error() );
            return false;
        }
        publishTextChange( change ); // 글이 바뀌었으니 언어가 같아도 판을 올리고 알린다(UI 는 판 번호로 다시 묻는다)
        return true;
    }

    void LocalizationSubsystem::unloadLanguage( string_view languageCode )
    {
        LanguageChange change;
        {
            unique_lock<spin_lock> lock{ _mutex };
            if ( _projects.removeLooseTable( CultureTable::normalizeCode( languageCode ) ) == false )
                return;
            change = rebuildLocked( {} );
        }
        publishTextChange( change );
    }

    bool LocalizationSubsystem::cookBinaryTable( string_view languageCode, vector<uint8>& outBytes ) const
    {
        const string            code = CultureTable::normalizeCode( languageCode );
        LocalizationBinaryTable table;
        table.setCulture( code );
        expected<void> added{};
        {
            shared_lock<spin_lock> lock{ _mutex };
            added = _projects.appendCultureTexts( code, table );
        }
        if ( added.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.CookKeyHashCollision", "Binary localization table '%#' is not cooked: %#", code.c_str(), added.error() );
            return false;
        }
        if ( table.getTexts().empty() )
            return false;
        table.toBytes( outBytes );
        return true;
    }

    bool LocalizationSubsystem::initialize( const AssetID& assetID, string_view defaultLanguage, string_view fallbackLanguage )
    {
        const string_view projectPath = assetID.view();
        if ( projectPath.empty() )
            return false;
        // 게임을 다시 시작할 때마다 부른다. 올라 있는 것이 읽은 파일이 그대로면 다시 해석하지 않는다(내리고 올리면 전체 표를 두 번 다시 짓는다 — 시나리오 단계마다 0.26 초).
        const bool bAlreadyMounted = isGameProjectUnchanged( assetID );
        if ( bAlreadyMounted == false )
            unmountProjects( LocalizationScope::Game );
        setFallbackLanguage( fallbackLanguage.empty() ? string_view( constant::locale::kDefaultLanguage ) : fallbackLanguage );
        if ( bAlreadyMounted == false && mountProject( assetID, LocalizationScope::Game ) == false )
            return false; // 까닭은 마운트가 남겼다. 엔진 · 모듈 프로젝트가 올라 있어도 게임 글이 없는 기동은 실패다

        string preferredLanguage;
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<CommandLine>().overrideIfGiven( CommandLineArgument::LANGUAGE, preferredLanguage );
        if ( preferredLanguage.empty() || hasLanguage( preferredLanguage ) == false )
            preferredLanguage = string( defaultLanguage );
        if ( hasLanguage( preferredLanguage ) == false )
            preferredLanguage = hasLanguage( fallbackLanguage ) ? string( fallbackLanguage ) : string{};
        if ( preferredLanguage.empty() )
        {
            const vector<string> listLanguage = getAvailableLanguages();
            if ( listLanguage.empty() == false )
                preferredLanguage = listLanguage.front();
        }
        if ( preferredLanguage.empty() == false )
        {
            setStartupLanguage( preferredLanguage );
            // 사용자가 고른 언어가 있으면 바로 그 언어로 선다. 기본 언어를 거치면 게임을 다시 시작할 때마다 언어가 두 번 바뀌어 `locale` 조건으로 읽은 캐시를 모두 버린다.
            string activeLanguage;
            {
                shared_lock<spin_lock> lock{ _mutex };
                activeLanguage = _userLanguage;
            }
            if ( activeLanguage.empty() || hasLanguage( activeLanguage ) == false )
                activeLanguage = preferredLanguage;
            setCurrentLanguage( activeLanguage );
            SW_LOG_INFO_ID( "LocalizationSubsystem.LocalizationSetupCompleteActive", "Localization setup complete. Active language: '%#', Fallback: '%#'.", activeLanguage.c_str(), getFallbackLanguage().c_str() );
        }
        return true;
    }

    bool LocalizationSubsystem::isGameProjectUnchanged( const AssetID& assetID ) const
    {
        AssetReadDigest readDigest; // 기본값은 어느 읽기와도 같지 않다 — 게임 프로젝트가 없으면 아래 대조가 false 다
        bool            bMounted{ false };
        {
            shared_lock<spin_lock> lock{ _mutex };
            for ( const MountedLocalizationProject& project : _projects.getProjects() )
            {
                if ( project._scope != LocalizationScope::Game )
                    continue;
                if ( bMounted || PathUtil::isSameAssetID( project._projectPath, assetID.view() ) == false )
                    return false; // 다른 게임 프로젝트가 올라 있다
                readDigest = project._readDigest;
                bMounted   = true;
            }
        }
        return readDigest.isCurrent(); // 잠금 밖에서 대조한다(파일 도장 · 팩 항목을 본다)
    }

    // ------------------------------------------------------------------------------
    // 바꾼 뒤 다시 짓기와 알림
    // ------------------------------------------------------------------------------
    LocalizationSubsystem::LanguageChange LocalizationSubsystem::rebuildLocked( string_view initialLanguage )
    {
        LanguageChange change;
        change._oldLanguage = _lookup.getCurrentLanguage();
        if ( change._oldLanguage.empty() && initialLanguage.empty() == false )
            _lookup.setCurrentLanguage( string( initialLanguage ) );
        change._newLanguage = _lookup.getCurrentLanguage();
        _lookup.rebuild( _projects );
        return change;
    }

    void LocalizationSubsystem::publishTextChange( const LanguageChange& change )
    {
        syncCookedTables();
        syncLocaleTag();
        _textRevision.fetch_add( 1, std::memory_order_relaxed );
        _onLanguageChanged.broadcast( change._oldLanguage, change._newLanguage );
    }

    void LocalizationSubsystem::syncCookedTables()
    {
        optional<vector<LocalizationProjectSet::CookedTableRead>> listRead = nullopt;
        {
            const ScopedDeferredLog deferredLog;
            shared_lock<spin_lock>  lock{ _mutex };
            listRead = _projects.collectCookedReads( _lookup.getLookupCultures() );
        }
        if ( listRead.has_value() == false )
            return;
        for ( LocalizationProjectSet::CookedTableRead& read : *listRead )
        {
            read.load();
        }
        // 잠금을 놓은 사이 사슬이 다시 바뀌었을 수 있다 — 넣을 때의 사슬을 다시 본다.
        unique_lock<spin_lock> lock{ _mutex };
        _projects.applyCookedReads( std::move( *listRead ), _lookup.getLookupCultures() );
        _lookup.rebuild( _projects );
    }

    // ------------------------------------------------------------------------------
    // 3) 언어
    // ------------------------------------------------------------------------------
    bool LocalizationSubsystem::setCurrentLanguage( string_view languageCode )
    {
        LanguageChange change;
        change._newLanguage = CultureTable::normalizeCode( languageCode );
        {
            unique_lock<spin_lock> lock{ _mutex };
            change._oldLanguage = _lookup.getCurrentLanguage();
            if ( change._oldLanguage == change._newLanguage )
                return true;
            _lookup.setCurrentLanguage( change._newLanguage );
        }
        SW_LOG_INFO_ID( "LocalizationSubsystem.LanguageChanged", "Language changed: '%#' -> '%#'", change._oldLanguage.c_str(), change._newLanguage.c_str() );
        publishTextChange( change );
        return true;
    }

    string LocalizationSubsystem::getCurrentLanguage() const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _lookup.getCurrentLanguage();
    }

    void LocalizationSubsystem::setFallbackLanguage( string_view languageCode )
    {
        string code = CultureTable::normalizeCode( languageCode );
        {
            unique_lock<spin_lock> lock{ _mutex };
            _lookup.setFallbackLanguage( std::move( code ) );
        }
        syncCookedTables();
        _textRevision.fetch_add( 1, std::memory_order_relaxed ); // 조회 사슬이 바뀌어 같은 키가 다른 글이 될 수 있다
    }

    string LocalizationSubsystem::getFallbackLanguage() const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _lookup.getFallbackLanguage();
    }

    void LocalizationSubsystem::setStartupLanguage( string_view languageCode )
    {
        string                 code = CultureTable::normalizeCode( languageCode );
        unique_lock<spin_lock> lock{ _mutex };
        _startupLanguage = std::move( code );
    }

    string LocalizationSubsystem::getStartupLanguage() const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _startupLanguage;
    }

    void LocalizationSubsystem::setUserLanguage( string_view languageCode )
    {
        string                 code = CultureTable::normalizeCode( languageCode );
        unique_lock<spin_lock> lock{ _mutex };
        _userLanguage = std::move( code );
    }

    bool LocalizationSubsystem::hasLanguage( string_view languageCode ) const
    {
        const string           code = CultureTable::normalizeCode( languageCode );
        shared_lock<spin_lock> lock{ _mutex };
        return VectorUtil::contains( _lookup.getAvailableLanguages(), code );
    }

    vector<string> LocalizationSubsystem::getAvailableLanguages() const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _lookup.getAvailableLanguages();
    }

    TextDirection LocalizationSubsystem::getTextDirection() const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _lookup.getCurrentCulture()->_textDirection;
    }

    vector<string> LocalizationSubsystem::getFontFallback( string_view languageCode ) const
    {
        const string           code = CultureTable::normalizeCode( languageCode );
        shared_lock<spin_lock> lock{ _mutex };
        return _lookup.findFontFallback( code );
    }

    uint32 LocalizationSubsystem::getTextRevision() const
    {
        return _textRevision.load( std::memory_order_relaxed );
    }

    // ------------------------------------------------------------------------------
    // 4) 조회와 포맷
    // ------------------------------------------------------------------------------
    const utf8* LocalizationSubsystem::getString( const hashed_string& key ) const
    {
        // 빈 키는 "글 없음" 이다.
        if ( key.empty() )
            return "";
        const utf8* pFound = findStringByText( key.view() );
        if ( pFound != nullptr )
            return pFound;
        reportMissingKey( key.view() );
        return key.c_str();
    }

    const utf8* LocalizationSubsystem::findStringByText( string_view keyText ) const
    {
        if ( keyText.empty() )
            return nullptr;
        // 실행 표의 해시는 64 비트(`LocalizationKeyIndex`)라 intern 된 32 비트 해시를 쓰지 못하고 여기서 구한다.
        const uint64           keyHash = LocalizationKeyIndex::computeHash( keyText );
        shared_lock<spin_lock> lock{ _mutex };
        return _lookup.findByHash( keyHash );
    }

    string LocalizationSubsystem::formatText( string_view pattern, const TextArgumentList& arguments ) const
    {
        shared_ptr<const CultureInfo> pCulture;
        {
            shared_lock<spin_lock> lock{ _mutex };
            pCulture = _lookup.getCurrentCulture();
        }
        string               text;
        const expected<void> formatted = TextFormatter::format( pattern, arguments, *pCulture, text );
        if ( formatted.has_value() == false )
            SW_LOG_WARNING_ID( "LocalizationSubsystem.TextFormatCulture", "Text format '%#' (culture '%#'): %#", pattern, pCulture->_code.c_str(), formatted.error().detail() );
        return text;
    }

    string LocalizationSubsystem::getFormattedString( const hashed_string& key, const TextArgumentList& arguments, const utf8* pFallbackPattern ) const
    {
        const utf8* pPattern = findStringByText( key.view() );
        if ( pPattern == nullptr )
        {
            reportMissingKey( key.view() );
            pPattern = pFallbackPattern;
        }
        return formatText( pPattern != nullptr ? string_view( pPattern ) : string_view{}, arguments );
    }

    void LocalizationSubsystem::reportMissingKey( string_view key ) const
    {
        if ( key.empty() )
            return;
        string language;
        {
            shared_lock<spin_lock> lock{ _mutex };
            if ( _projects.empty() )
                return; // 텍스트를 하나도 로드하지 않은 실행(로컬라이제이션 없는 게임, 테스트)은 모든 키가 빠지므로 알릴 필요가 없다
            language = _lookup.getCurrentLanguage();
        }
        if ( _missingKeys.add( key ) )
            SW_LOG_WARNING_ID( "Localization.MissingKey", "Missing localized text for key '%#' (culture '%#')", key, language.c_str() );
    }

    void LocalizationSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Starting )
            _missingKeys.clear(); // 놓친 키 목록은 게임이 끝난 뒤에 읽는 기록이다. 언어 · 프로젝트는 사용자 설정과 팩이 정한다
    }

    const utf8* LocalizationSubsystem::findGameInstanceStateName() const
    {
        return _missingKeys.empty() ? nullptr : "missing localization keys";
    }

    LocalizationSubsystem::MissingKeyTracker::MissingKeyTracker()
        : _mutex{}
        , _uniqueKey{}
    {
    }

    bool LocalizationSubsystem::MissingKeyTracker::add( string_view key )
    {
        scoped_lock<mutex> lock{ _mutex };
        return _uniqueKey.insert( string( key ) ).second;
    }

    void LocalizationSubsystem::MissingKeyTracker::clear()
    {
        scoped_lock<mutex> lock{ _mutex };
        _uniqueKey.clear();
    }

    bool LocalizationSubsystem::MissingKeyTracker::empty() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _uniqueKey.empty();
    }

    vector<string> LocalizationSubsystem::MissingKeyTracker::collectKeys() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return vector<string>( _uniqueKey.begin(), _uniqueKey.end() );
    }

    // ------------------------------------------------------------------------------
    // 5) 콜백
    // ------------------------------------------------------------------------------
    Subscription LocalizationSubsystem::registerLanguageChangedCallback( const LanguageChangedCallback& callback )
    {
        return _onLanguageChanged.add( callback ); // 빈 콜백은 빈 구독이다
    }

    void LocalizationSubsystem::syncLocaleTag() const
    {
        if ( _bEngineInstance == SW_FALSE )
            return; // 엔진의 관리자가 아니다 — 에셋 조건은 엔진의 언어를 따른다
        // 에셋 조건의 `locale` 축 — 언어별 값 · 경로 교체(`<_when _if="locale.ko">` · `<Remap when>`)가 읽는다. 언어 코드는 이미 `CultureTable::normalizeCode` 를 지나
        // 소문자 · `_` 꼴이라(`en-US` → `locale.en_us`) 축 값으로 늘 받힌다. 받히지 않으면 `AssetTags` 가 오류를 남긴다. 언어가 없으면 축도 없다.
        (void)engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( AssetTags::kLocaleAxis, getCurrentLanguage() );
    }

    ReloadResult LocalizationSubsystem::reloadChangedFile( const AssetID& changedID )
    {
        string            projectPath;
        LocalizationScope scope{ LocalizationScope::Game };
        {
            shared_lock<spin_lock>                  lock{ _mutex };
            const MountedLocalizationProject* const pProject = _projects.findProjectByFile( changedID.view() );
            if ( pProject == nullptr )
                return ReloadResult::NotTracked;
            projectPath = pProject->_projectPath;
            scope       = pProject->_scope;
        }

        // 다시 읽다 실패하면 기존 내용을 유지한다. 저장 도중의 반쯤 쓴 파일이 화면의 텍스트를 모두 지우면 안 된다.
        optional<MountedLocalizationProject> reloaded = MountedLocalizationProject::loadFromAsset( AssetID{ projectPath }, scope, LocalizationSubsystemInternal::getProjectSource() );
        if ( reloaded.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Localization.ReloadFailed", "Localization project '%#' is not reloaded - keeping the previous text", projectPath.c_str() );
            return ReloadResult::Failed;
        }
        vector<MountedLocalizationProject> listIncoming;
        listIncoming.push_back( std::move( *reloaded ) );
        const expected<void> committed = commitProjects( std::move( listIncoming ) );
        if ( committed.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.KeyHashCollision", "Localization project '%#' is not reloaded - keeping the previous text: %#", projectPath.c_str(), committed.error() );
            return ReloadResult::Failed;
        }
        SW_LOG_INFO_ID( "LocalizationSubsystem.ReloadedLocalizationProjectChanged", "Reloaded localization project '%#' (changed: %#).", projectPath.c_str(), changedID.view() );
        return ReloadResult::Reloaded;
    }

    bool LocalizationSubsystem::isProjectFile( string_view path ) const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _projects.findProjectByFile( path ) != nullptr;
    }

    SW_ENGINE_SUBSYSTEM( LocalizationSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
