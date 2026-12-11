#include "pch.h"

#include "Engine/Localization/LocalizationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/StdHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/mutex.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Localization/PseudoLocalizer.h"
#include "Engine/Localization/StringTable.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Serialization/Compose/AssetTags.h"

namespace sw
{
    SW_DEFINE_LOCKED_REGISTRATION_LIST( LocalizationModuleProject::getEntries, const LocalizationModuleProject, "LocalizationModuleProjects", RegistrationOrder::Insertion, true )

    namespace
    {
        struct LocalizationManagerInternal
        {
            /// @brief 의사 문화권을 쓰는 구성인지입니다. 배포는 그 표를 짓지도 고르지도 않는다(배포 분기를 이 한 곳에 둔다).
            static constexpr bool kPseudoCultures = build::kShipping == false;

            /**
             * @brief 에셋 id 의 글을 읽습니다(낱개 파일 또는 팩).
             * @details 프로젝트 · 테이블 · 번역 경로는 모두 에셋 id 다. 루트 밖 폴더(테스트 임시 폴더, 도구 작업 폴더)는 `AssetPaths::mountDiskDomain`
             *          으로 붙여 id 로 부른다 — 예전에는 디스크를 먼저 보고 없으면 에셋으로 다시 찾아 두 종류의 경로가 한 입구로 들어왔다.
             */
            [[nodiscard]] static bool readLocalizationFile( const AssetID& assetID, string& outText ) { return AssetIO::readTextAsset( assetID, outText ); }

            /** @brief 그 파일이 있는지 확인합니다. 없는 번역 테이블을 읽어 "File not found" 오류를 남기지 않게 먼저 묻습니다. */
            static bool hasLocalizationFile( const AssetID& assetID ) { return AssetIO::hasAsset( assetID ); }

            /**
             * @brief @p code 와 그 부모 코드들(`ko_kr` → `ko`)을 사슬 끝에 붙입니다(이미 있으면 건너뜀).
             * @details 로캘 맞추기다(CLDR 의 잘라 내기 폴백) — 문화권 데이터의 `_base` 상속과 다르다. `_base` 는 표를 읽을 때 합쳐 사라지고(쿠킹본도 같다), 읽은 값을 따라
             *          사슬이 갈리면 개발 실행과 쿠킹 실행이 다른 사슬을 본다.
             */
            static void appendWithParents( string code, vector<string>& inoutListChain )
            {
                uint32 guard{ 0 };
                while ( code.empty() == false && guard < 8 )
                {
                    ++guard;
                    bool bPresent{ false };
                    for ( const string& existing : inoutListChain )
                    {
                        bPresent = bPresent || existing == code;
                    }
                    if ( bPresent == false )
                        inoutListChain.push_back( code );
                    code = CultureTable::makeParentCode( code );
                }
            }

            /** @brief 두 에셋 id 가 같은 파일인지 확인합니다(구분자 · 대소문자 무시). */
            static bool isSamePath( string_view lhs, string_view rhs )
            {
                // 둘 다 에셋 id 다(파일 감시 · 데이터 표 편집 · 이 매니저) - 정규화한 id 가 같은지만 본다. 예전에는 꼬리 글자로도 같다고 봐(`a/x` 와 `b/a/x`)
                // 다른 폴더의 같은 이름 파일 저장이 엉뚱한 프로젝트를 다시 읽게 했다.
                return lhs.empty() == false && PathText::normalizePath( lhs ) == PathText::normalizePath( rhs );
            }
        };
    } // namespace

    string LocalizationSubsystem::normalizeLanguageCode( string_view languageCode )
    {
        return CultureTable::normalizeCode( languageCode );
    }

    LocalizationSubsystem::LocalizationSubsystem()
        : _mutex{}
        , _currentLanguage{}
        , _fallbackLanguage{ CultureTable::normalizeCode( constant::locale::kDefaultLanguage ) }
        , _startupLanguage{}
        , _cultureTable{}
        , _currentCulture{ make_shared<const CultureInfo>() }
        , _listProject{}
        , _mapLooseTable{}
        , _mapBinaryTable{}
        , _pTextArena{ make_unique<LocalizedTextArena>() }
        , _mapLanguageTable{}
        , _mapCultureStatistic{}
        , _listLookupCulture{}
        , _pCheckKeyHash{ &LocalizationKeyIndex::computeHash }
        , _missingMutex{}
        , _uniqueMissingKey{}
        , _textRevision{ 0 }
        , _syncedModuleProjectGeneration{ 0 }
        , _bEngineInstance{ SW_FALSE }
        , _bModuleProjectsSynced{ SW_FALSE }
        , _bModuleProjectsComplete{ SW_FALSE }
        , _reserved{ 0 }
        , _onLanguageChanged{}
    {
    }

    LocalizationSubsystem::~LocalizationSubsystem() = default;

    SubsystemInitResult LocalizationSubsystem::initializeSubsystem()
    {
        _bEngineInstance = SW_TRUE;
        return SubsystemInitResult::Succeeded;
    }

    void LocalizationSubsystem::clear()
    {
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            _listProject.clear();
            _bModuleProjectsSynced = SW_FALSE; // 탑재가 비었으니 다음 맞추기는 등록 번호와 상관없이 다시 올린다
            _mapLooseTable.clear();
            _mapBinaryTable.clear();
            _currentLanguage.clear();
            rebuildTablesLocked();
            rebuildLookupChainLocked();
        }
        syncLocaleTag();
        _onLanguageChanged.removeAll();
        clearMissingKeys();
        _textRevision.fetch_add( 1, std::memory_order_relaxed );
    }

    // ------------------------------------------------------------------------------
    // 2) 데이터
    // ------------------------------------------------------------------------------
    bool LocalizationSubsystem::loadCultureTable( const AssetID& assetID )
    {
        const string_view assetPath = assetID.view();
        string            text;
        if ( LocalizationManagerInternal::readLocalizationFile( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.CultureTableCannotRead", "Culture table '%#' cannot be read", assetPath );
            return false;
        }
        return loadCultureTableFromDetachedText( text );
    }

    bool LocalizationSubsystem::loadCultureTableFromDetachedText( string_view xmlText )
    {
        CultureTable         loaded;
        const expected<void> read = loaded.loadFromDetachedText( xmlText, "<cultures>" );
        if ( read.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.CultureTableNotLoaded", "Culture table is not loaded: %# (%#)", read.error().message(), read.error().detail() );
            return false;
        }
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            _cultureTable = std::move( loaded );
            rebuildTablesLocked();
            rebuildLookupChainLocked();
        }
        _textRevision.fetch_add( 1, std::memory_order_relaxed );
        return true;
    }

    CultureInfo LocalizationSubsystem::resolveCulture( string_view culture ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        const CultureInfo*             pCulture = _cultureTable.resolveCulture( culture );
        if ( pCulture == nullptr )
            pCulture = _cultureTable.resolveCulture( _fallbackLanguage );
        return pCulture != nullptr ? *pCulture : CultureInfo{};
    }

    bool LocalizationSubsystem::loadTimeZoneTable( const AssetID& assetID )
    {
        TimeZoneTable loaded;
        if ( loaded.loadFromAsset( assetID ) == false )
            return false;
        UniqueLock<shared_mutex> lock{ _mutex };
        _timeZoneTable = std::move( loaded );
        return true;
    }

    bool LocalizationSubsystem::findTimeZone( string_view zoneName, TimeZoneInfo& outZone ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        const TimeZoneInfo*            pZone = _timeZoneTable.findZone( zoneName );
        if ( pZone == nullptr )
            return false;
        outZone = *pZone;
        return true;
    }

    bool LocalizationSubsystem::readProject( const AssetID& assetID, MountedProject& outProject )
    {
        const string_view projectPath = assetID.view();
        string            text;
        if ( LocalizationManagerInternal::readLocalizationFile( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.LocalizationProjectCannotRead", "Localization project '%#' cannot be read", projectPath );
            return false;
        }
        const expected<void> loadFromDetachedTextResult = outProject._project.loadFromDetachedText( text, projectPath );
        if ( loadFromDetachedTextResult.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.LocalizationProjectNotLoaded", "Localization project is not loaded: %# (%#)", loadFromDetachedTextResult.error().message(), loadFromDetachedTextResult.error().detail() );
            return false;
        }
        outProject._projectPath = string( projectPath );
        outProject._listFilePath.clear();
        outProject._listFilePath.push_back( outProject._projectPath );
        outProject._mapSource.clear();
        outProject._listTranslation.clear();

        bool bAllRead{ true };
        for ( const string& tableName : outProject._project._listStringTable )
        {
            const string tablePath = LocalizationProject::makeSiblingPath( projectPath, tableName );
            outProject._listFilePath.push_back( tablePath );
            SourceStringTable    table;
            const expected<void> read = LocalizationManagerInternal::readLocalizationFile( AssetID{ tablePath }, text )
                                          ? table.loadFromDetachedText( text, tablePath )
                                          : expected<void>{ unexpected( Error{ ErrorKind::NotFound, "cannot read the file", tablePath } ) };
            if ( read.has_value() == false )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.StringTableNotLoaded", "String table '%#' is not loaded: %# (%#)", tablePath.c_str(), read.error().message(), read.error().detail() );
                bAllRead = false;
                continue;
            }
            for ( const auto& [key, entry] : table.getEntries() )
            {
                if ( outProject._mapSource.find( key ) != outProject._mapSource.end() )
                {
                    SW_LOG_ERROR_ID( "LocalizationSubsystem.StringTableKeyAlready", "String table '%#': key '%#' is already defined by another table of project '%#'", tablePath.c_str(), key.c_str(),
                                     outProject._project._name.c_str() );
                    continue;
                }
                outProject._mapSource[key] = entry;
            }
        }

        for ( const string& culture : outProject._project._listCulture )
        {
            const string translationPath = LocalizationProject::makeTranslationPath( projectPath, culture );
            outProject._listFilePath.push_back( translationPath );
            if ( LocalizationManagerInternal::hasLocalizationFile( AssetID{ translationPath } ) == false )
                continue; // 아직 번역이 없는 문화권이다. 수집과 가져오기가 만든다
            if ( LocalizationManagerInternal::readLocalizationFile( AssetID{ translationPath }, text ) == false )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.TranslationTableCannotRead", "Translation table '%#' cannot be read", translationPath.c_str() );
                bAllRead = false;
                continue;
            }
            TranslationTable     translation;
            const expected<void> read = translation.loadFromDetachedText( text, translationPath );
            if ( read.has_value() == false )
            {
                SW_LOG_ERROR_ID( "Localization.TranslationNotLoaded", "Translation table is not loaded: %# (%#)", read.error().message(), read.error().detail() );
                bAllRead = false;
                continue;
            }
            if ( translation.getCulture() != culture )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.TranslationTableSaysCulture", "Translation table '%#' says culture '%#' but the project lists it as '%#'", translationPath.c_str(), translation.getCulture().c_str(),
                                 culture.c_str() );
                bAllRead = false;
                continue;
            }
            outProject._listTranslation.push_back( std::move( translation ) );
        }
        return bAllRead;
    }

    bool LocalizationSubsystem::readCookedProject( const AssetID& assetID, MountedProject& outProject )
    {
        const string_view projectPath = assetID.view();
        string            text;
        if ( LocalizationManagerInternal::readLocalizationFile( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.LocalizationProjectCannotRead", "Localization project '%#' cannot be read", projectPath );
            return false;
        }
        const expected<void> read = outProject._project.loadFromDetachedText( text, projectPath );
        if ( read.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.LocalizationProjectNotLoaded", "Localization project is not loaded: %# (%#)", read.error().message(), read.error().detail() );
            return false;
        }
        outProject._projectPath = string( projectPath );
        outProject._listFilePath.clear();
        outProject._listFilePath.push_back( outProject._projectPath );
        outProject._listCookedCulture = outProject._project.collectCookedCultures();
        return true;
    }

    bool LocalizationSubsystem::mountProject( const AssetID& assetID, LocalizationScope scope )
    {
        return mountProjectFrom( assetID, scope, AssetIO::usesSource() ? ContentSource::Source : ContentSource::Cooked );
    }

    bool LocalizationSubsystem::mountProjectFrom( const AssetID& assetID, LocalizationScope scope, ContentSource source )
    {
        const string_view projectPath = assetID.view();
        MountedProject    mounted;
        mounted._scope = scope;
        // 일부 표만 읽힌 프로젝트는 올리지 않는다(못 읽은 파일은 읽기가 오류로 남겼다). 올리면 빠진 문화권의 글이 폴백으로 조용히 나온다.
        const bool bRead = source == ContentSource::Cooked ? readCookedProject( assetID, mounted ) : readProject( assetID, mounted );
        if ( bRead == false )
            return false;

        string oldLanguage;
        string newLanguage;
        {
            const ScopedDeferredLog  deferredLog;
            UniqueLock<shared_mutex> lock{ _mutex };
            {
                const expected<void> checked = validateKeyHashesLocked( &mounted, nullptr );
                if ( checked.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationSubsystem.KeyHashCollision", "Localization project '%#' is not mounted: %# (%#)", projectPath, checked.error().message(), checked.error().detail() );
                    return false;
                }
            }
            MountedProject* pExisting = nullptr;
            for ( MountedProject& existing : _listProject )
            {
                if ( existing._project._name == mounted._project._name )
                {
                    pExisting = &existing;
                    break;
                }
            }
            if ( pExisting != nullptr )
                *pExisting = std::move( mounted );
            else
                _listProject.push_back( std::move( mounted ) );
            oldLanguage = _currentLanguage;
            if ( _currentLanguage.empty() )
                _currentLanguage = _listProject.back()._project._sourceCulture;
            newLanguage = _currentLanguage;
            rebuildTablesLocked();
            rebuildLookupChainLocked();
        }
        syncCookedTables();
        SW_LOG_INFO_ID( "LocalizationSubsystem.MountedLocalizationProject", "Mounted localization project '%#'.", projectPath );
        notifyLanguageChanged( oldLanguage, newLanguage );
        return true;
    }

    vector<string> LocalizationModuleProject::collectProjectPaths()
    {
        return getEntries().withLock( []( const RegistrationList<const LocalizationModuleProject>& list )
        {
            vector<string> listPath;
            for ( const LocalizationModuleProject* pProject : list.getItems() )
            {
                listPath.push_back( string( pProject->_pProjectPath ) );
            }
            return listPath;
        } );
    }

    uint32 LocalizationModuleProject::getRegistrationGeneration()
    {
        return getEntries().withLock( []( const RegistrationList<const LocalizationModuleProject>& list )
        { return list.getGeneration(); } );
    }

    bool LocalizationSubsystem::syncModuleProjects()
    {
        // 번호는 목록을 읽기 전에 본다 — 그 사이에 등록이 바뀌면 다음 부름이 번호가 달라 다시 맞춘다.
        const uint32 registrationGeneration = LocalizationModuleProject::getRegistrationGeneration();
        if ( _bModuleProjectsSynced != SW_FALSE && registrationGeneration == _syncedModuleProjectGeneration )
            return _bModuleProjectsComplete != SW_FALSE;
        const bool bComplete           = syncModuleProjectsInternal();
        _syncedModuleProjectGeneration = registrationGeneration;
        _bModuleProjectsSynced         = SW_TRUE;
        _bModuleProjectsComplete       = bComplete ? SW_TRUE : SW_FALSE;
        return bComplete;
    }

    bool LocalizationSubsystem::syncModuleProjectsInternal()
    {
        const vector<string> listRegistered = LocalizationModuleProject::collectProjectPaths();
        vector<string>       listToMount;
        string               language;
        bool                 bRemoved{ false };
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            for ( size_t index = _listProject.size(); index > 0; --index )
            {
                const MountedProject& mounted = _listProject[index - 1];
                if ( mounted._scope == LocalizationScope::Module && VectorUtil::contains( listRegistered, mounted._projectPath ) == false )
                {
                    _listProject.erase( _listProject.begin() + static_cast<ptrdiff_t>( index - 1 ) );
                    bRemoved = true;
                }
            }
            for ( const string& path : listRegistered )
            {
                bool bMounted{ false };
                for ( const MountedProject& mounted : _listProject )
                {
                    bMounted = bMounted || ( mounted._scope == LocalizationScope::Module && mounted._projectPath == path );
                }
                if ( bMounted == false )
                    listToMount.push_back( path );
            }
            if ( bRemoved )
            {
                rebuildTablesLocked();
                rebuildLookupChainLocked();
            }
            language = _currentLanguage;
        }
        if ( bRemoved )
            notifyLanguageChanged( language, language );
        bool bAllMounted{ true };
        for ( const string& path : listToMount )
        {
            if ( mountProject( AssetID{ path }, LocalizationScope::Module ) == false )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.ModuleProjectNotMounted", "Localization project '%#' of a loaded module is not (fully) loaded - its text would show as keys", path );
                bAllMounted = false;
            }
        }
        return bAllMounted;
    }

    void LocalizationSubsystem::unmountProjects( LocalizationScope scope )
    {
        if ( scope == LocalizationScope::Module )
            _bModuleProjectsSynced = SW_FALSE;
        string language;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            const size_t             before = _listProject.size();
            for ( size_t index = _listProject.size(); index > 0; --index )
            {
                if ( _listProject[index - 1]._scope == scope )
                    _listProject.erase( _listProject.begin() + static_cast<ptrdiff_t>( index - 1 ) );
            }
            if ( before == _listProject.size() )
                return;
            rebuildTablesLocked();
            rebuildLookupChainLocked();
            language = _currentLanguage;
        }
        notifyLanguageChanged( language, language );
    }

    vector<string> LocalizationSubsystem::getMountedProjectNames() const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        vector<string>                 listName;
        for ( const MountedProject& project : _listProject )
        {
            listName.push_back( project._project._name );
        }
        return listName;
    }

    void LocalizationSubsystem::copyStateFrom( const LocalizationSubsystem& source )
    {
        if ( &source == this )
            return;
        CultureTable                  cultureTable;
        TimeZoneTable                 timeZoneTable;
        vector<MountedProject>        listProject;
        map<string, TranslationTable> mapLooseTable;
        string                        currentLanguage;
        string                        fallbackLanguage;
        {
            ScopedSharedLock<shared_mutex> lock{ source._mutex };
            cultureTable     = source._cultureTable;
            timeZoneTable    = source._timeZoneTable;
            listProject      = source._listProject;
            mapLooseTable    = source._mapLooseTable;
            currentLanguage  = source._currentLanguage;
            fallbackLanguage = source._fallbackLanguage;
        }
        string oldLanguage;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            oldLanguage       = _currentLanguage;
            _cultureTable     = std::move( cultureTable );
            _timeZoneTable    = std::move( timeZoneTable );
            _listProject      = std::move( listProject );
            _mapLooseTable    = std::move( mapLooseTable );
            _currentLanguage  = currentLanguage;
            _fallbackLanguage = fallbackLanguage;
            rebuildTablesLocked();
            rebuildLookupChainLocked();
        }
        syncCookedTables();
        notifyLanguageChanged( oldLanguage, currentLanguage );
    }

    bool LocalizationSubsystem::loadLanguageFromDetachedText( string_view languageCode, string_view xmlText )
    {
        TranslationTable     table;
        const expected<void> read = languageCode.empty() ? expected<void>{ unexpected( Error{ ErrorKind::InvalidArgument, "the language code is empty" } ) } : table.loadFromDetachedText( xmlText, "<memory>" );
        if ( read.has_value() == false )
        {
            SW_LOG_WARNING_ID( "LocalizationSubsystem.TranslationXMLNotLoaded", "Translation XML for '%#' is not loaded: %# (%#)", languageCode, read.error().message(), read.error().detail() );
            return false;
        }
        string oldLanguage;
        string newLanguage;
        {
            const ScopedDeferredLog  deferredLog;
            UniqueLock<shared_mutex> lock{ _mutex };
            {
                const expected<void> checked = validateKeyHashesLocked( nullptr, &table );
                if ( checked.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationSubsystem.KeyHashCollision", "Translation XML for '%#' is not loaded: %# (%#)", languageCode, checked.error().message(), checked.error().detail() );
                    return false;
                }
            }
            const string      code  = normalizeLanguageCode( languageCode );
            TranslationTable& loose = _mapLooseTable[code];
            loose.setCulture( code );
            for ( const auto& [key, entry] : table.getEntries() )
            {
                loose.getOrCreateEntry( key ) = entry;
            }
            oldLanguage = _currentLanguage;
            if ( _currentLanguage.empty() )
                _currentLanguage = code;
            newLanguage = _currentLanguage;
            rebuildTablesLocked();
            rebuildLookupChainLocked();
        }
        notifyLanguageChanged( oldLanguage, newLanguage );
        return true;
    }

    void LocalizationSubsystem::setString( string_view languageCode, const hashed_string& key, string_view value )
    {
        TranslationTable incoming;
        incoming.getOrCreateEntry( key.view() );
        const ScopedDeferredLog deferredLog;
        string                  oldLanguage;
        string                  newLanguage;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            {
                const expected<void> checked = validateKeyHashesLocked( nullptr, &incoming );
                if ( checked.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationSubsystem.KeyHashCollision", "Localized string '%#' is not set: %# (%#)", key.c_str(), checked.error().message(), checked.error().detail() );
                    return;
                }
            }
            const string      code  = normalizeLanguageCode( languageCode );
            TranslationTable& loose = _mapLooseTable[code];
            loose.setCulture( code );
            TranslationEntry& entry = loose.getOrCreateEntry( key.c_str() );
            entry._text             = string( value );
            getOrCreateTableLocked( code ).setStringByHash( LocalizationKeyIndex::computeHash( key.view() ), value );
            oldLanguage = _currentLanguage;
            if ( _currentLanguage.empty() )
            {
                _currentLanguage = code;
                rebuildLookupChainLocked();
            }
            newLanguage = _currentLanguage;
        }
        // 글이 바뀌었으니 다른 변경 길처럼 판을 올리고 알린다(UI 는 판 번호로 다시 묻는다).
        notifyLanguageChanged( oldLanguage, newLanguage );
    }

    void LocalizationSubsystem::unloadLanguage( string_view languageCode )
    {
        string language;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            const string             code         = normalizeLanguageCode( languageCode );
            const size_t             erasedLoose  = _mapLooseTable.erase( code );
            const size_t             erasedBinary = _mapBinaryTable.erase( code );
            if ( erasedLoose == 0 && erasedBinary == 0 )
                return;
            rebuildTablesLocked();
            language = _currentLanguage;
        }
        notifyLanguageChanged( language, language );
    }

    bool LocalizationSubsystem::loadCookedTable( const uint8* pData, size_t size )
    {
        LocalizationBinaryTable table;
        const expected<void>    parsed = table.parse( pData, size );
        if ( parsed.has_value() == false )
        {
            SW_LOG_WARNING_ID( "Localization.BinaryTableRejected", "Binary localization table is not loaded: %#", parsed.error().message() );
            return false;
        }
        // 문화권 검사와 경고는 잠금 밖에서 한다(잠금은 잎 잠금, 결정 5-3).
        const string code = normalizeLanguageCode( table.getCulture() );
        if ( code.empty() )
        {
            SW_LOG_WARNING_ID( "LocalizationSubsystem.BinaryLocalizationTableNo", "Binary localization table has no culture" );
            return false;
        }
        string oldLanguage;
        string newLanguage;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            _mapBinaryTable[code] = std::move( table );
            oldLanguage           = _currentLanguage;
            if ( _currentLanguage.empty() )
                _currentLanguage = code;
            newLanguage = _currentLanguage;
            rebuildTablesLocked();
            rebuildLookupChainLocked();
        }
        notifyLanguageChanged( oldLanguage, newLanguage );
        return true;
    }

    bool LocalizationSubsystem::loadCookedTable( const AssetID& assetID )
    {
        const string_view assetPath = assetID.view();
        vector<uint8>     bytes;
        if ( AssetIO::readBinaryAsset( assetID, ByteRange::whole(), bytes ) == false )
        {
            SW_LOG_WARNING_ID( "LocalizationSubsystem.BinaryLocalizationTableCannot", "Binary localization table '%#' cannot be read", assetPath );
            return false;
        }
        return loadCookedTable( bytes.data(), bytes.size() );
    }

    bool LocalizationSubsystem::cookBinaryTable( string_view languageCode, vector<uint8>& outBytes ) const
    {
        const string                   code = normalizeLanguageCode( languageCode );
        LocalizationBinaryTable        table;
        const ScopedDeferredLog        deferredLog;
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        table.setCulture( code );
        for ( const MountedProject& project : _listProject )
        {
            if ( project._project._sourceCulture == code )
            {
                for ( const auto& [key, entry] : project._mapSource )
                {
                    const expected<void> added = table.setText( key, entry._source );
                    if ( added.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "LocalizationSubsystem.CookKeyHashCollision", "Binary localization table '%#' is not cooked: %# (%#)", code.c_str(), added.error().message(), added.error().detail() );
                        return false;
                    }
                }
            }
            for ( const TranslationTable& translation : project._listTranslation )
            {
                if ( translation.getCulture() != code )
                    continue;
                for ( const auto& [key, entry] : translation.getEntries() )
                {
                    const auto                   sourceIt = project._mapSource.find( key );
                    const SourceTextEntry* const pSource  = sourceIt != project._mapSource.end() ? &sourceIt->second : nullptr;
                    if ( translation.computeState( key, pSource ) != TranslationState::Current )
                        continue;
                    const expected<void> added = table.setText( key, entry._text );
                    if ( added.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "LocalizationSubsystem.CookKeyHashCollision", "Binary localization table '%#' is not cooked: %# (%#)", code.c_str(), added.error().message(), added.error().detail() );
                        return false;
                    }
                }
            }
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
        unmountProjects( LocalizationScope::Game );
        setFallbackLanguage( fallbackLanguage.empty() ? string_view( constant::locale::kDefaultLanguage ) : fallbackLanguage );
        if ( mountProject( assetID, LocalizationScope::Game ) == false )
            return false; // 까닭은 마운트가 남겼다. 엔진 · 모듈 프로젝트가 올라 있어도 게임 글이 없는 기동은 실패다

        string preferredLanguage;
        if ( engine::isEveryEngineSubsystemBound() )
            engine::getSubsystem<CommandLine>().getArgument( CommandLineArgument::LANGUAGE, preferredLanguage );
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
            setCurrentLanguage( preferredLanguage );
            SW_LOG_INFO_ID( "LocalizationSubsystem.LocalizationSetupCompleteActive", "Localization setup complete. Active language: '%#', Fallback: '%#'.", preferredLanguage.c_str(), getFallbackLanguage().c_str() );
        }
        return true;
    }

    // ------------------------------------------------------------------------------
    // 실행 테이블 다시 채우기
    // ------------------------------------------------------------------------------
    expected<void> LocalizationSubsystem::validateKeyHashesLocked( const MountedProject* pIncomingProject, const TranslationTable* pIncomingLoose ) const
    {
        LocalizationKeyIndex index{ _pCheckKeyHash };
        const auto           addTable = [&index]( const TranslationTable& table ) -> expected<void>
        {
            for ( const auto& [key, entry] : table.getEntries() )
            {
                const expected<uint64> added = index.add( key );
                if ( added.has_value() == false )
                    return unexpected( added.error() );
            }
            return {};
        };
        const auto addProject = [&index, &addTable]( const MountedProject& project ) -> expected<void>
        {
            for ( const auto& [key, entry] : project._mapSource )
            {
                const expected<uint64> added = index.add( key );
                if ( added.has_value() == false )
                    return unexpected( added.error() );
            }
            for ( const TranslationTable& translation : project._listTranslation )
            {
                const expected<void> added = addTable( translation );
                if ( added.has_value() == false )
                    return added;
            }
            return {};
        };

        for ( const MountedProject& project : _listProject )
        {
            const bool bReplaced = pIncomingProject != nullptr && ( project._project._name == pIncomingProject->_project._name || project._projectPath == pIncomingProject->_projectPath );
            if ( bReplaced )
                continue;
            const expected<void> added = addProject( project );
            if ( added.has_value() == false )
                return added;
        }
        if ( pIncomingProject != nullptr )
        {
            const expected<void> added = addProject( *pIncomingProject );
            if ( added.has_value() == false )
                return added;
        }
        for ( const auto& [code, loose] : _mapLooseTable )
        {
            const expected<void> added = addTable( loose );
            if ( added.has_value() == false )
                return added;
        }
        if ( pIncomingLoose != nullptr )
            return addTable( *pIncomingLoose );
        return {};
    }

    StringTable& LocalizationSubsystem::getOrCreateTableLocked( const string& code )
    {
        unique_ptr<StringTable>& pTable = _mapLanguageTable[code];
        if ( pTable == nullptr )
            pTable = make_unique<StringTable>( *_pTextArena );
        return *pTable;
    }

    void LocalizationSubsystem::rebuildTablesLocked()
    {
        // 테이블 객체는 지우지 않고 비운다. `getLanguageTable` 이 돌려준 포인터를 가진 쪽이 있다.
        for ( auto& [code, pTable] : _mapLanguageTable )
        {
            pTable->clear();
        }
        _mapCultureStatistic.clear();

        for ( const MountedProject& project : _listProject )
        {
            StringTable& sourceTable = getOrCreateTableLocked( project._project._sourceCulture );
            for ( const auto& [key, entry] : project._mapSource )
            {
                sourceTable.setStringByHash( LocalizationKeyIndex::computeHash( key ), entry._source );
            }

            for ( const TranslationTable& translation : project._listTranslation )
            {
                StringTable&                   table      = getOrCreateTableLocked( translation.getCulture() );
                LocalizationCultureStatistics& statistics = _mapCultureStatistic[translation.getCulture()];
                for ( const auto& [key, entry] : translation.getEntries() )
                {
                    const auto                   sourceIt = project._mapSource.find( key );
                    const SourceTextEntry* const pSource  = sourceIt != project._mapSource.end() ? &sourceIt->second : nullptr;
                    switch ( translation.computeState( key, pSource ) )
                    {
                        case TranslationState::Current:
                        {
                            table.setStringByHash( LocalizationKeyIndex::computeHash( key ), entry._text );
                            ++statistics._currentCount;
                            break;
                        }
                        case TranslationState::Stale:
                        {
                            ++statistics._staleCount;
                            break;
                        }
                        case TranslationState::Review:
                        {
                            ++statistics._reviewCount;
                            break;
                        }
                        case TranslationState::Orphan:
                        {
                            ++statistics._orphanCount;
                            break;
                        }
                        case TranslationState::Missing:
                        {
                            break;
                        }
                    }
                }
            }
        }

        // 쿠킹본으로 올린 프로젝트는 이미 가려낸 이진 표를 그대로 넣는다(낡은 · 검토 번역은 쿠킹이 뺐다).
        for ( const MountedProject& project : _listProject )
        {
            for ( const auto& [culture, cooked] : project._mapCookedTable )
            {
                StringTable& table = getOrCreateTableLocked( culture );
                for ( const auto& [keyHash, text] : cooked.getTexts() )
                {
                    table.setStringByHash( keyHash, text );
                }
            }
        }

        // 의사 문화권: 프로젝트 원문을 변환한다(길이와 하드코딩 찾기의 기준은 원문이다). 배포는 고르지 못하는 언어라(`hasLanguage`) 표를 짓지 않는다.
        vector<string> listCultureCode;
        if constexpr ( LocalizationManagerInternal::kPseudoCultures )
            _cultureTable.collectCultureCodes( listCultureCode );
        for ( const string& code : listCultureCode )
        {
            const CultureInfo* pCulture              = _cultureTable.findCulture( code );
            const bool         bSkipNonPseudoCulture = pCulture == nullptr || pCulture->isPseudo() == false || _listProject.empty();
            if ( bSkipNonPseudoCulture )
                continue;
            StringTable& pseudoTable = getOrCreateTableLocked( code );
            for ( const MountedProject& project : _listProject )
            {
                for ( const auto& [key, entry] : project._mapSource )
                {
                    pseudoTable.setStringByHash( LocalizationKeyIndex::computeHash( key ), PseudoLocalizer::transform( entry._source, pCulture->_pseudoMode ) );
                }
                // 쿠킹본은 원문 문화권의 이진 표가 원문이다(원문 문화권은 늘 조회 사슬에 있어 읽혀 있다).
                const auto sourceIt = project._mapCookedTable.find( project._project._sourceCulture );
                if ( sourceIt == project._mapCookedTable.end() )
                    continue;
                for ( const auto& [keyHash, text] : sourceIt->second.getTexts() )
                {
                    pseudoTable.setStringByHash( keyHash, PseudoLocalizer::transform( text, pCulture->_pseudoMode ) );
                }
            }
        }

        // 쿠킹된 이진 표는 프로젝트 위, 낱개 테이블 아래다.
        for ( const auto& [code, binary] : _mapBinaryTable )
        {
            StringTable& table = getOrCreateTableLocked( code );
            for ( const auto& [keyHash, text] : binary.getTexts() )
            {
                table.setStringByHash( keyHash, text );
            }
        }

        // 낱개 테이블이 마지막이다. 프로젝트 위에 덮어쓴다.
        for ( const auto& [code, loose] : _mapLooseTable )
        {
            StringTable& table = getOrCreateTableLocked( code );
            for ( const auto& [key, entry] : loose.getEntries() )
            {
                table.setStringByHash( LocalizationKeyIndex::computeHash( key ), entry._text );
            }
        }
    }

    void LocalizationSubsystem::syncCookedTables()
    {
        struct CookedRead
        {
            string                  _projectName;
            string                  _projectPath;
            string                  _culture;
            string                  _tablePath;
            LocalizationBinaryTable _table;
        };
        vector<CookedRead> listRead;
        bool               bAnyOutsideChain{ false };
        {
            const ScopedDeferredLog        deferredLog;
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            for ( const MountedProject& project : _listProject )
            {
                for ( const string& culture : project._listCookedCulture )
                {
                    const bool bInChain = VectorUtil::contains( _listLookupCulture, culture );
                    const bool bLoaded  = project._mapCookedTable.find( culture ) != project._mapCookedTable.end();
                    bAnyOutsideChain    = bAnyOutsideChain || ( bLoaded && bInChain == false );
                    if ( bInChain && bLoaded == false )
                        listRead.push_back( CookedRead{ project._project._name, project._projectPath, culture, project._project.makeCookedTablePath( project._projectPath, culture ), {} } );
                }
            }
        }
        if ( listRead.empty() && bAnyOutsideChain == false )
            return;

        for ( CookedRead& read : listRead )
        {
            vector<uint8> bytes;
            if ( AssetIO::readBinaryAsset( AssetID{ read._tablePath }, ByteRange::whole(), bytes ) == false )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.CookedTableMissing", "Cooked content requires the cooked localization table '%#' (project '%#', culture '%#')", read._tablePath,
                                 read._projectName, read._culture );
                continue;
            }
            const expected<void> parsed = read._table.parse( bytes.data(), bytes.size() );
            if ( parsed.has_value() == false )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.CookedTableRejected", "Cooked localization table '%#' is not loaded: %#", read._tablePath, parsed.error().message() );
                continue;
            }
            if ( normalizeLanguageCode( read._table.getCulture() ) != read._culture )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.CookedTableCulture", "Cooked localization table '%#' says culture '%#' but '%#' was expected", read._tablePath, read._table.getCulture(),
                                 read._culture );
                read._table = LocalizationBinaryTable{};
            }
        }

        UniqueLock<shared_mutex> lock{ _mutex };
        for ( CookedRead& read : listRead )
        {
            if ( read._table.getCulture().empty() )
                continue; // 읽지 못했다 — 사슬의 다음 문화권이 낸다
            for ( MountedProject& project : _listProject )
            {
                // 잠금을 놓은 사이 같은 이름의 프로젝트가 바뀌었으면 옛 경로의 표를 넣지 않는다.
                if ( project._project._name == read._projectName && project._projectPath == read._projectPath )
                    project._mapCookedTable[read._culture] = std::move( read._table );
            }
        }
        // 잠금을 놓은 사이 사슬이 다시 바뀌었을 수 있다 — 지금 사슬 밖의 표는 내린다(메모리는 사슬만큼).
        for ( MountedProject& project : _listProject )
        {
            for ( auto it = project._mapCookedTable.begin(); it != project._mapCookedTable.end(); )
            {
                if ( VectorUtil::contains( _listLookupCulture, it->first ) )
                    ++it;
                else
                    it = project._mapCookedTable.erase( it );
            }
        }
        rebuildTablesLocked();
    }

    void LocalizationSubsystem::rebuildLookupChainLocked()
    {
        _listLookupCulture.clear();
        LocalizationManagerInternal::appendWithParents( _currentLanguage, _listLookupCulture );
        LocalizationManagerInternal::appendWithParents( _fallbackLanguage, _listLookupCulture );
        for ( const MountedProject& project : _listProject )
        {
            LocalizationManagerInternal::appendWithParents( project._project._sourceCulture, _listLookupCulture );
        }

        const CultureInfo* pCulture = _cultureTable.resolveCulture( _currentLanguage );
        if ( pCulture == nullptr )
            pCulture = _cultureTable.resolveCulture( _fallbackLanguage );
        _currentCulture = make_shared<const CultureInfo>( pCulture != nullptr ? *pCulture : CultureInfo{} );
    }

    // ------------------------------------------------------------------------------
    // 3) 언어
    // ------------------------------------------------------------------------------
    bool LocalizationSubsystem::setCurrentLanguage( string_view languageCode )
    {
        const string code = normalizeLanguageCode( languageCode );
        string       oldLanguage;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            if ( _currentLanguage == code )
                return true;
            oldLanguage      = _currentLanguage;
            _currentLanguage = code;
            rebuildLookupChainLocked();
        }
        syncCookedTables();
        SW_LOG_INFO_ID( "LocalizationSubsystem.LanguageChanged", "Language changed: '%#' -> '%#'", oldLanguage.c_str(), code.c_str() );
        notifyLanguageChanged( oldLanguage, code );
        return true;
    }

    string LocalizationSubsystem::getCurrentLanguage() const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        return _currentLanguage;
    }

    void LocalizationSubsystem::setFallbackLanguage( string_view languageCode )
    {
        string code = normalizeLanguageCode( languageCode );
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            _fallbackLanguage = std::move( code );
            rebuildLookupChainLocked();
        }
        syncCookedTables();
    }

    string LocalizationSubsystem::getFallbackLanguage() const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        return _fallbackLanguage;
    }

    void LocalizationSubsystem::setStartupLanguage( string_view languageCode )
    {
        string                   code = normalizeLanguageCode( languageCode );
        UniqueLock<shared_mutex> lock{ _mutex };
        _startupLanguage = std::move( code );
    }

    string LocalizationSubsystem::getStartupLanguage() const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        return _startupLanguage;
    }

    bool LocalizationSubsystem::hasLanguage( string_view languageCode ) const
    {
        const string                   code = normalizeLanguageCode( languageCode );
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        const auto                     it      = _mapLanguageTable.find( code );
        const bool                     bLoaded = it != _mapLanguageTable.end() && it->second->empty() == false;
        // 쿠킹본은 사슬에 든 문화권만 읽어 두므로 고를 수 있는 문화권은 프로젝트가 적은 쿠킹된 문화권이다.
        const bool bCooked = std::any_of( _listProject.begin(), _listProject.end(), [&code]( const MountedProject& project )
        { return VectorUtil::contains( project._listCookedCulture, code ); } );
        if ( bLoaded == false && bCooked == false )
            return false;
        if constexpr ( LocalizationManagerInternal::kPseudoCultures == false )
        {
            const CultureInfo* pCulture = _cultureTable.findCulture( code );
            if ( pCulture != nullptr && pCulture->isPseudo() )
                return false;
        }
        return true;
    }

    vector<string> LocalizationSubsystem::getAvailableLanguages() const
    {
        vector<string> listLanguage;
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            listLanguage.reserve( _mapLanguageTable.size() );
            for ( const auto& [code, pTable] : _mapLanguageTable )
            {
                if ( pTable->empty() )
                    continue;
                if constexpr ( LocalizationManagerInternal::kPseudoCultures == false )
                {
                    const CultureInfo* pCulture = _cultureTable.findCulture( code );
                    if ( pCulture != nullptr && pCulture->isPseudo() )
                        continue;
                }
                listLanguage.push_back( code );
            }
            for ( const MountedProject& project : _listProject )
            {
                for ( const string& culture : project._listCookedCulture )
                {
                    VectorUtil::addUnique( listLanguage, culture );
                }
            }
        }
        VectorUtil::sort( listLanguage );
        return listLanguage;
    }

    size_t LocalizationSubsystem::getLanguageCount() const
    {
        return getAvailableLanguages().size();
    }

    vector<string> LocalizationSubsystem::getLookupChain() const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        return _listLookupCulture;
    }

    TextDirection LocalizationSubsystem::getTextDirection() const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        return _currentCulture->_textDirection;
    }

    vector<string> LocalizationSubsystem::getFontFallback( string_view languageCode ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        vector<string>                 listChain;
        const string                   code = languageCode.empty() ? _currentLanguage : normalizeLanguageCode( languageCode );
        LocalizationManagerInternal::appendWithParents( code, listChain );
        LocalizationManagerInternal::appendWithParents( _fallbackLanguage, listChain );
        for ( const string& candidate : listChain )
        {
            const CultureInfo* pCulture = _cultureTable.findCulture( candidate );
            if ( pCulture != nullptr && pCulture->_listFont.empty() == false )
                return pCulture->_listFont;
        }
        return {};
    }

    LocalizationCultureStatistics LocalizationSubsystem::getStatistics( string_view languageCode ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        const auto                     it = _mapCultureStatistic.find( normalizeLanguageCode( languageCode ) );
        return it != _mapCultureStatistic.end() ? it->second : LocalizationCultureStatistics{};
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
        const utf8* pFound = findString( key );
        if ( pFound != nullptr )
            return pFound;
        reportMissingKey( key.view() );
        return key.c_str();
    }

    const utf8* LocalizationSubsystem::findString( const hashed_string& key ) const
    {
        // 실행 표의 해시는 64 비트(`LocalizationKeyIndex`)라 intern 된 32 비트 해시를 쓰지 못하고 여기서 구한다.
        return findByHash( LocalizationKeyIndex::computeHash( key.view() ) );
    }

    const utf8* LocalizationSubsystem::findStringByText( string_view keyText ) const
    {
        if ( keyText.empty() )
            return nullptr;
        return findByHash( LocalizationKeyIndex::computeHash( keyText ) );
    }

    const utf8* LocalizationSubsystem::findByHash( uint64 keyHash ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        for ( const string& code : _listLookupCulture )
        {
            const auto it = _mapLanguageTable.find( code );
            if ( it == _mapLanguageTable.end() )
                continue;
            const utf8* pFound = it->second->findByHash( keyHash );
            if ( StringUtil::isNullOrEmpty( pFound ) == false )
                return pFound;
        }
        return nullptr;
    }

    const utf8* LocalizationSubsystem::findStringFromLanguage( string_view languageCode, const hashed_string& key ) const
    {
        const string                   code = normalizeLanguageCode( languageCode );
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        const auto                     it = _mapLanguageTable.find( code );
        return it != _mapLanguageTable.end() ? it->second->findString( key ) : nullptr;
    }

    bool LocalizationSubsystem::hasString( const hashed_string& key ) const
    {
        return findByHash( LocalizationKeyIndex::computeHash( key.view() ) ) != nullptr;
    }

    const StringTable* LocalizationSubsystem::getLanguageTable( string_view languageCode ) const
    {
        const string                   code = normalizeLanguageCode( languageCode );
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        const auto                     it = _mapLanguageTable.find( code );
        return it != _mapLanguageTable.end() ? it->second.get() : nullptr;
    }

    string LocalizationSubsystem::formatText( string_view pattern, const TextArgumentList& arguments ) const
    {
        shared_ptr<const CultureInfo> pCulture;
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            pCulture = _currentCulture;
        }
        string               text;
        const expected<void> formatted = TextFormatter::format( pattern, arguments, *pCulture, text );
        if ( formatted.has_value() == false )
            SW_LOG_WARNING_ID( "LocalizationSubsystem.TextFormatCulture", "Text format '%#' (culture '%#'): %#", pattern, pCulture->_code.c_str(), formatted.error().detail() );
        return text;
    }

    string LocalizationSubsystem::getFormattedString( const hashed_string& key, const TextArgumentList& arguments, const utf8* pFallbackPattern ) const
    {
        const utf8* pPattern = findString( key );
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
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            const bool                     bNoTextLoaded = _listProject.empty() && _mapLooseTable.empty() && _mapBinaryTable.empty();
            if ( bNoTextLoaded )
                return; // 텍스트를 하나도 로드하지 않은 실행(로컬라이제이션 없는 게임, 테스트)은 모든 키가 빠지므로 알릴 필요가 없다
            language = _currentLanguage;
        }
        bool bFirst{ false };
        {
            ScopedLock<mutex> lock{ _missingMutex };
            bFirst = _uniqueMissingKey.insert( string( key ) ).second;
        }
        if ( bFirst )
            SW_LOG_WARNING_ID( "Localization.MissingKey", "Missing localized text for key '%#' (culture '%#')", key, language.c_str() );
    }

    vector<string> LocalizationSubsystem::getMissingKeys() const
    {
        ScopedLock<mutex> lock{ _missingMutex };
        return vector<string>( _uniqueMissingKey.begin(), _uniqueMissingKey.end() );
    }

    void LocalizationSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Starting )
            clearMissingKeys(); // 놓친 키 목록은 게임이 끝난 뒤에 읽는 기록이다. 언어 · 프로젝트는 사용자 설정과 팩이 정한다
    }

    const utf8* LocalizationSubsystem::findGameInstanceState() const
    {
        ScopedLock<mutex> lock{ _missingMutex };
        return _uniqueMissingKey.empty() ? nullptr : "missing localization keys";
    }

    void LocalizationSubsystem::clearMissingKeys()
    {
        ScopedLock<mutex> lock{ _missingMutex };
        _uniqueMissingKey.clear();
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
        // 에셋 조건의 `locale` 축 — 언어별 값 · 경로 교체(`<_when _if="locale.ko">` · `<Remap when>`)가 읽는다. 식의 이름 글자에 '-' 가 없어 `en-US` 는 `locale.en_US` 다.
        // 언어 코드에는 '.' 이 없어(`normalizeLanguageCode`) 축 값으로 늘 받힌다 — 받히지 않으면 `AssetTags` 가 오류를 남긴다. 언어가 없으면 축도 없다.
        string localeValue = getCurrentLanguage();
        std::replace( localeValue.begin(), localeValue.end(), '-', '_' );
        (void)engine::getSubsystem<AssetTags>().setAxisValue( "locale", localeValue );
    }

    void LocalizationSubsystem::notifyLanguageChanged( string_view oldLanguage, string_view newLanguage )
    {
        syncLocaleTag();
        _textRevision.fetch_add( 1, std::memory_order_relaxed );
        _onLanguageChanged.broadcast( oldLanguage, newLanguage );
    }

    ReloadResult LocalizationSubsystem::reloadChangedFile( string_view changedPath )
    {
        string            projectPath;
        LocalizationScope scope{ LocalizationScope::Game };
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            for ( const MountedProject& project : _listProject )
            {
                for ( const string& filePath : project._listFilePath )
                {
                    if ( projectPath.empty() && LocalizationManagerInternal::isSamePath( filePath, changedPath ) )
                    {
                        projectPath = project._projectPath;
                        scope       = project._scope;
                    }
                }
            }
        }
        if ( projectPath.empty() )
            return ReloadResult::NotTracked;

        // 다시 읽다 실패하면 기존 내용을 유지한다. 저장 도중의 반쯤 쓴 파일이 화면의 텍스트를 모두 지우면 안 된다.
        MountedProject reloaded;
        reloaded._scope = scope;
        // 마운트와 같은 쪽을 읽는다 — 쿠킹본 구성의 팩에는 원문 · 번역 XML 이 없다(`.locres` 만).
        const bool bSource = AssetIO::usesSource();
        if ( ( bSource ? readProject( AssetID{ projectPath }, reloaded ) : readCookedProject( AssetID{ projectPath }, reloaded ) ) == false )
        {
            SW_LOG_ERROR_ID( "Localization.ReloadFailed", "Localization project '%#' is not reloaded - keeping the previous text", projectPath.c_str() );
            return ReloadResult::Failed;
        }
        string language;
        {
            const ScopedDeferredLog  deferredLog;
            UniqueLock<shared_mutex> lock{ _mutex };
            {
                const expected<void> checked = validateKeyHashesLocked( &reloaded, nullptr );
                if ( checked.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationSubsystem.KeyHashCollision", "Localization project '%#' is not reloaded - keeping the previous text: %# (%#)", projectPath.c_str(), checked.error().message(),
                                     checked.error().detail() );
                    return ReloadResult::Failed;
                }
            }
            for ( MountedProject& project : _listProject )
            {
                if ( project._projectPath == projectPath )
                {
                    project = std::move( reloaded ); // 같은 경로는 한 번만 탑재된다 — 다음 줄에 옮겨 간 빈 값을 쓰지 않는다
                    break;
                }
            }
            rebuildTablesLocked();
            rebuildLookupChainLocked();
            language = _currentLanguage;
        }
        if ( bSource == false )
            syncCookedTables();
        SW_LOG_INFO_ID( "LocalizationSubsystem.ReloadedLocalizationProjectChanged", "Reloaded localization project '%#' (changed: %#).", projectPath.c_str(), changedPath );
        notifyLanguageChanged( language, language );
        return ReloadResult::Reloaded;
    }

    bool LocalizationSubsystem::isProjectFile( string_view path ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        for ( const MountedProject& project : _listProject )
        {
            for ( const string& filePath : project._listFilePath )
            {
                if ( LocalizationManagerInternal::isSamePath( filePath, path ) )
                    return true;
            }
        }
        return false;
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( LocalizationSubsystem, GameVisible, GameInstance, Shared, (), SW_ENGINE_DEFAULT_FACTORY( LocalizationSubsystem ) );
} // namespace sw
