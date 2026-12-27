#include "pch.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/StdHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/mutex.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Text/Localization/PseudoLocalizer.h"
#include "Engine/Text/Localization/StringTable.h"
#include "Engine/Text/Localization/TextFormatter.h"

namespace sw
{
    SW_DEFINE_LOCKED_REGISTRATION_LIST( LocalizationModuleProject::getEntries, const LocalizationModuleProject, "LocalizationModuleProjects", RegistrationOrder::Insertion )

    namespace
    {
        struct LocalizationSubsystemInternal
        {
            /// @brief 의사 문화권을 쓰는 구성인지입니다. 배포는 그 표를 짓지도 고르지도 않는다(배포 분기를 이 한 곳에 둔다).
            static constexpr bool kPseudoCultures = build::kShipping == false;

            // 프로젝트 · 테이블 · 번역 경로는 모두 에셋 id 라 `AssetIO` 로 읽는다. 루트 밖 폴더(테스트 임시 폴더, 도구 작업 폴더)는 `AssetPaths::mountDiskDomain` 으로 붙인다.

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
                    VectorUtil::addUnique( inoutListChain, code );
                    code = CultureTable::makeParentCode( code );
                }
            }

            /** @brief 프로젝트 파일 하나의 경로 · 있음 · 글을 앞 해시 @p hash 에 이어 접습니다(`MountedProject::_contentHash`). 읽지 못한 파일의 글은 비어 있다. */
            [[nodiscard]] static uint64 foldFileText( const uint64 hash, const string& path, const bool bRead, const string& text )
            {
                return Hasher{ hash }.add( path, TextCase::Exact ).add( bRead ).add( bRead ? text : string{}, TextCase::Exact ).finish();
            }

            /** @brief 파일들(@p listFilePath)의 지금 글 해시입니다. 올릴 때와 같은 차례(`_listFilePath`)로 접어, 같으면 그 프로젝트는 다시 읽어도 같은 것이다. */
            [[nodiscard]] static uint64 computeContentHash( const vector<string>& listFilePath )
            {
                uint64 hash{ 0 };
                string text;
                for ( const string& path : listFilePath )
                {
                    const AssetID assetID{ path };
                    const bool    bRead = AssetIO::hasAsset( assetID ) && AssetIO::readTextAsset( assetID, text );
                    hash                = foldFileText( hash, path, bRead, text );
                }
                return hash;
            }
        };
    } // namespace

    LocalizationSubsystem::LocalizationSubsystem()
        : _mutex{}
        , _currentLanguage{}
        , _fallbackLanguage{ CultureTable::normalizeCode( constant::locale::kDefaultLanguage ) }
        , _startupLanguage{}
        , _cultureTable{}
        , _currentCulture{ make_shared<const CultureInfo>() }
        , _listProject{}
        , _mapLooseTable{}
        , _pTextArena{ make_unique<LocalizedTextArena>() }
        , _mapLanguageTable{}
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
        // 주인의 id 입구를 지난다 — 읽기 · 해석 오류가 `<cultures>` 가 아니라 에셋 경로를 적는다.
        CultureTable loaded;
        if ( loaded.loadFromAsset( assetID ) == false )
            return false;
        applyCultureTable( std::move( loaded ) );
        return true;
    }

    bool LocalizationSubsystem::loadCultureTableFromDetachedText( string_view xmlText )
    {
        CultureTable         loaded;
        const expected<void> read = loaded.loadFromDetachedText( xmlText, "<cultures>" );
        if ( read.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.CultureTableNotLoaded", "Culture table is not loaded: %#", read.error() );
            return false;
        }
        applyCultureTable( std::move( loaded ) );
        return true;
    }

    void LocalizationSubsystem::applyCultureTable( CultureTable&& loaded )
    {
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            _cultureTable = std::move( loaded );
            rebuildTablesLocked();
            rebuildLookupChainLocked();
        }
        _textRevision.fetch_add( 1, std::memory_order_relaxed );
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

    bool LocalizationSubsystem::readProjectFile( const AssetID& assetID, MountedProject& outProject )
    {
        const string_view projectPath = assetID.view();
        string            text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.LocalizationProjectCannotRead", "Localization project '%#' cannot be read", projectPath );
            return false;
        }
        const expected<void> read = outProject._project.loadFromDetachedText( text, projectPath );
        if ( read.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.LocalizationProjectNotLoaded", "Localization project is not loaded: %#", read.error() );
            return false;
        }
        outProject._projectPath = string( projectPath );
        outProject._listFilePath.clear();
        outProject._listFilePath.push_back( outProject._projectPath );
        outProject._contentHash = LocalizationSubsystemInternal::foldFileText( 0, outProject._projectPath, true, text );
        return true;
    }

    bool LocalizationSubsystem::readProject( const AssetID& assetID, MountedProject& outProject )
    {
        using Internal = LocalizationSubsystemInternal;
        if ( readProjectFile( assetID, outProject ) == false )
            return false;
        const string_view projectPath = assetID.view();
        string            text;
        outProject._mapSource.clear();
        outProject._listTranslation.clear();

        bool bAllRead{ true };
        for ( const string& tableName : outProject._project._listStringTable )
        {
            const string tablePath = LocalizationProject::makeSiblingPath( projectPath, tableName );
            outProject._listFilePath.push_back( tablePath );
            SourceStringTable table;
            const bool        bTextRead = AssetIO::readTextAsset( AssetID{ tablePath }, text );
            outProject._contentHash     = Internal::foldFileText( outProject._contentHash, tablePath, bTextRead, text );
            const expected<void> read   = bTextRead
                                            ? table.loadFromDetachedText( text, tablePath )
                                            : expected<void>{ unexpected( Error{ ErrorKind::NotFound, "cannot read the file", tablePath } ) };
            if ( read.has_value() == false )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.StringTableNotLoaded", "String table '%#' is not loaded: %#", tablePath.c_str(), read.error() );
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
            const bool bExists      = AssetIO::hasAsset( AssetID{ translationPath } );
            const bool bTextRead    = bExists && AssetIO::readTextAsset( AssetID{ translationPath }, text );
            outProject._contentHash = Internal::foldFileText( outProject._contentHash, translationPath, bTextRead, text );
            if ( bExists == false )
                continue; // 아직 번역이 없는 문화권이다. 수집과 가져오기가 만든다
            if ( bTextRead == false )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.TranslationTableCannotRead", "Translation table '%#' cannot be read", translationPath.c_str() );
                bAllRead = false;
                continue;
            }
            TranslationTable     translation;
            const expected<void> read = translation.loadFromDetachedText( text, translationPath );
            if ( read.has_value() == false )
            {
                SW_LOG_ERROR_ID( "Localization.TranslationNotLoaded", "Translation table is not loaded: %#", read.error() );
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
        if ( readProjectFile( assetID, outProject ) == false )
            return false;
        outProject._listCookedCulture = outProject._project.collectCookedCultures();
        return true;
    }

    bool LocalizationSubsystem::mountProject( const AssetID& assetID, LocalizationScope scope )
    {
        return mountProjectFrom( assetID, scope, AssetIO::usesSource() ? ContentSource::Source : ContentSource::Cooked );
    }

    bool LocalizationSubsystem::mountProjectFrom( const AssetID& assetID, LocalizationScope scope, ContentSource source )
    {
        vector<MountedProject> listIncoming( 1 );
        MountedProject&        mounted = listIncoming.front();
        mounted._scope                 = scope;
        // 일부 표만 읽힌 프로젝트는 올리지 않는다(못 읽은 파일은 읽기가 오류로 남겼다). 올리면 빠진 문화권의 글이 폴백으로 조용히 나온다.
        const bool bRead = source == ContentSource::Cooked ? readCookedProject( assetID, mounted ) : readProject( assetID, mounted );
        return bRead && mountReadProjects( std::move( listIncoming ) );
    }

    bool LocalizationSubsystem::mountReadProjects( vector<MountedProject>&& listIncoming )
    {
        if ( listIncoming.empty() )
            return true;
        vector<string> listPath;
        for ( const MountedProject& incoming : listIncoming )
        {
            listPath.push_back( incoming._projectPath );
        }

        string oldLanguage;
        string newLanguage;
        {
            const ScopedDeferredLog  deferredLog;
            UniqueLock<shared_mutex> lock{ _mutex };
            {
                const expected<void> checked = validateKeyHashesLocked( listIncoming, nullptr );
                if ( checked.has_value() == false )
                {
                    for ( const string& path : listPath )
                    {
                        SW_LOG_ERROR_ID( "LocalizationSubsystem.KeyHashCollision", "Localization project '%#' is not mounted: %#", path, checked.error() );
                    }
                    return false;
                }
            }
            for ( MountedProject& incoming : listIncoming )
            {
                MountedProject* const pExisting = VectorUtil::findIf( _listProject, [&incoming]( const MountedProject& existing )
                { return existing._project._name == incoming._project._name; } );
                if ( pExisting != nullptr )
                    *pExisting = std::move( incoming );
                else
                    _listProject.push_back( std::move( incoming ) );
            }
            oldLanguage = _currentLanguage;
            if ( _currentLanguage.empty() )
                _currentLanguage = _listProject.back()._project._sourceCulture;
            newLanguage = _currentLanguage;
            rebuildTablesLocked();
            rebuildLookupChainLocked();
        }
        syncCookedTables();
        for ( const string& path : listPath )
        {
            SW_LOG_INFO_ID( "LocalizationSubsystem.MountedLocalizationProject", "Mounted localization project '%#'.", path );
        }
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
            bRemoved = VectorUtil::removeIf( _listProject, [&listRegistered]( const MountedProject& mounted )
            { return mounted._scope == LocalizationScope::Module && VectorUtil::contains( listRegistered, mounted._projectPath ) == false; } ) > 0;
            for ( const string& path : listRegistered )
            {
                const bool bMounted = ContainerUtil::containsIf( _listProject, [&]( const MountedProject& mounted )
                { return mounted._scope == LocalizationScope::Module && mounted._projectPath == path; } );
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
        // 모두 읽은 뒤 한 번에 올린다. 키 충돌 검사와 실행 표 다시 짓기는 올린 프로젝트 전부를 훑어, 하나씩 올리면 모듈 수의 제곱으로 는다(키트 15 개에 2 초).
        const bool             bSource = AssetIO::usesSource();
        bool                   bAllMounted{ true };
        vector<MountedProject> listIncoming;
        for ( const string& path : listToMount )
        {
            MountedProject mounted;
            mounted._scope = LocalizationScope::Module;
            if ( ( bSource ? readProject( AssetID{ path }, mounted ) : readCookedProject( AssetID{ path }, mounted ) ) == false )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.ModuleProjectNotMounted", "Localization project '%#' of a loaded module is not (fully) loaded - its text would show as keys", path );
                bAllMounted = false;
                continue;
            }
            listIncoming.push_back( std::move( mounted ) );
        }
        return mountReadProjects( std::move( listIncoming ) ) && bAllMounted;
    }

    void LocalizationSubsystem::unmountProjects( LocalizationScope scope )
    {
        if ( scope == LocalizationScope::Module )
            _bModuleProjectsSynced = SW_FALSE;
        string language;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            const size_t             removedCount = VectorUtil::removeIf( _listProject, [scope]( const MountedProject& project )
            { return project._scope == scope; } );
            if ( removedCount == 0 )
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
        const ScopedDeferredLog deferredLog;
        string                  oldLanguage;
        string                  newLanguage;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            {
                const expected<void> checked = validateKeyHashesLocked( {}, &incoming );
                if ( checked.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationSubsystem.KeyHashCollision", "Translation for '%#' is not loaded: %#", languageCode, checked.error() );
                    return false;
                }
            }
            const string      code  = CultureTable::normalizeCode( languageCode );
            TranslationTable& loose = _mapLooseTable[code];
            loose.setCulture( code );
            for ( const auto& [key, entry] : incoming.getEntries() )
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
        // 글이 바뀌었으니 언어가 같아도 판을 올리고 알린다(UI 는 판 번호로 다시 묻는다).
        notifyLanguageChanged( oldLanguage, newLanguage );
        return true;
    }

    void LocalizationSubsystem::unloadLanguage( string_view languageCode )
    {
        string language;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            if ( _mapLooseTable.erase( CultureTable::normalizeCode( languageCode ) ) == 0 )
                return;
            rebuildTablesLocked();
            language = _currentLanguage;
        }
        notifyLanguageChanged( language, language );
    }

    bool LocalizationSubsystem::cookBinaryTable( string_view languageCode, vector<uint8>& outBytes ) const
    {
        const string                   code = CultureTable::normalizeCode( languageCode );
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
                        SW_LOG_ERROR_ID( "LocalizationSubsystem.CookKeyHashCollision", "Binary localization table '%#' is not cooked: %#", code.c_str(), added.error() );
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
                        SW_LOG_ERROR_ID( "LocalizationSubsystem.CookKeyHashCollision", "Binary localization table '%#' is not cooked: %#", code.c_str(), added.error() );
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
        // 게임을 다시 시작할 때마다 부른다. 올라 있는 것과 파일 글이 같으면 다시 해석하지 않는다(내리고 올리면 전체 표를 두 번 다시 짓는다 — 시나리오 단계마다 0.26 초).
        const bool bAlreadyMounted = isGameProjectUnchanged( assetID );
        if ( bAlreadyMounted == false )
            unmountProjects( LocalizationScope::Game );
        setFallbackLanguage( fallbackLanguage.empty() ? string_view( constant::locale::kDefaultLanguage ) : fallbackLanguage );
        if ( bAlreadyMounted == false && mountProject( assetID, LocalizationScope::Game ) == false )
            return false; // 까닭은 마운트가 남겼다. 엔진 · 모듈 프로젝트가 올라 있어도 게임 글이 없는 기동은 실패다

        string preferredLanguage;
        if ( engine::isEveryEngineSubsystemBound() )
            engine::getSubsystem<CommandLine>().overrideIfGiven( CommandLineArgument::LANGUAGE, preferredLanguage );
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

    bool LocalizationSubsystem::isGameProjectUnchanged( const AssetID& assetID ) const
    {
        vector<string> listFilePath;
        uint64         contentHash{ 0 };
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            for ( const MountedProject& project : _listProject )
            {
                if ( project._scope != LocalizationScope::Game )
                    continue;
                if ( listFilePath.empty() == false || PathUtil::isSameAssetID( project._projectPath, assetID.view() ) == false )
                    return false; // 다른 게임 프로젝트가 올라 있다
                listFilePath = project._listFilePath;
                contentHash  = project._contentHash;
            }
        }
        return listFilePath.empty() == false && LocalizationSubsystemInternal::computeContentHash( listFilePath ) == contentHash;
    }

    // ------------------------------------------------------------------------------
    // 실행 테이블 다시 채우기
    // ------------------------------------------------------------------------------
    expected<void> LocalizationSubsystem::validateKeyHashesLocked( const span<const MountedProject> listIncoming, const TranslationTable* pIncomingLoose ) const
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
            const bool bReplaced = ContainerUtil::containsIf( listIncoming, [&project]( const MountedProject& incoming )
            { return project._project._name == incoming._project._name || project._projectPath == incoming._projectPath; } );
            if ( bReplaced )
                continue;
            const expected<void> added = addProject( project );
            if ( added.has_value() == false )
                return added;
        }
        for ( const MountedProject& incoming : listIncoming )
        {
            const expected<void> added = addProject( incoming );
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
        for ( auto& [code, pTable] : _mapLanguageTable )
        {
            pTable->clear();
        }

        for ( const MountedProject& project : _listProject )
        {
            StringTable& sourceTable = getOrCreateTableLocked( project._project._sourceCulture );
            for ( const auto& [key, entry] : project._mapSource )
            {
                sourceTable.setStringByHash( LocalizationKeyIndex::computeHash( key ), entry._source );
            }

            for ( const TranslationTable& translation : project._listTranslation )
            {
                StringTable& table = getOrCreateTableLocked( translation.getCulture() );
                for ( const auto& [key, entry] : translation.getEntries() )
                {
                    const auto                   sourceIt = project._mapSource.find( key );
                    const SourceTextEntry* const pSource  = sourceIt != project._mapSource.end() ? &sourceIt->second : nullptr;
                    // 낡은 · 검토 · 원문 없는 번역은 화면에 내지 않는다.
                    if ( translation.computeState( key, pSource ) == TranslationState::Current )
                        table.setStringByHash( LocalizationKeyIndex::computeHash( key ), entry._text );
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
        if constexpr ( LocalizationSubsystemInternal::kPseudoCultures )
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
                SW_LOG_ERROR_ID( "LocalizationSubsystem.CookedTableRejected", "Cooked localization table '%#' is not loaded: %#", read._tablePath, parsed.error() );
                continue;
            }
            if ( CultureTable::normalizeCode( read._table.getCulture() ) != read._culture )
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
        // 람다 안에서는 잠금 분석이 쥔 잠금을 몰라 참조로 잡지 못한다(-Wthread-safety-reference). 언어를 바꿀 때만 도는 길이라 복사한다.
        const vector<string> listCulture = _listLookupCulture;
        for ( MountedProject& project : _listProject )
        {
            ContainerUtil::removeIf( project._mapCookedTable, [&listCulture]( const auto& entry )
            { return VectorUtil::contains( listCulture, entry.first ) == false; } );
        }
        rebuildTablesLocked();
    }

    void LocalizationSubsystem::rebuildLookupChainLocked()
    {
        _listLookupCulture.clear();
        LocalizationSubsystemInternal::appendWithParents( _currentLanguage, _listLookupCulture );
        LocalizationSubsystemInternal::appendWithParents( _fallbackLanguage, _listLookupCulture );
        for ( const MountedProject& project : _listProject )
        {
            LocalizationSubsystemInternal::appendWithParents( project._project._sourceCulture, _listLookupCulture );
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
        const string code = CultureTable::normalizeCode( languageCode );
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
        string code = CultureTable::normalizeCode( languageCode );
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            _fallbackLanguage = std::move( code );
            rebuildLookupChainLocked();
        }
        syncCookedTables();
        _textRevision.fetch_add( 1, std::memory_order_relaxed ); // 조회 사슬이 바뀌어 같은 키가 다른 글이 될 수 있다
    }

    string LocalizationSubsystem::getFallbackLanguage() const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        return _fallbackLanguage;
    }

    void LocalizationSubsystem::setStartupLanguage( string_view languageCode )
    {
        string                   code = CultureTable::normalizeCode( languageCode );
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
        const string                   code = CultureTable::normalizeCode( languageCode );
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        const auto                     it      = _mapLanguageTable.find( code );
        const bool                     bLoaded = it != _mapLanguageTable.end() && it->second->empty() == false;
        // 쿠킹본은 사슬에 든 문화권만 읽어 두므로 고를 수 있는 문화권은 프로젝트가 적은 쿠킹된 문화권이다.
        const bool bCooked = ContainerUtil::containsIf( _listProject, [&code]( const MountedProject& project )
        { return VectorUtil::contains( project._listCookedCulture, code ); } );
        if ( bLoaded == false && bCooked == false )
            return false;
        if constexpr ( LocalizationSubsystemInternal::kPseudoCultures == false )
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
                if constexpr ( LocalizationSubsystemInternal::kPseudoCultures == false )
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
        const string                   code = languageCode.empty() ? _currentLanguage : CultureTable::normalizeCode( languageCode );
        LocalizationSubsystemInternal::appendWithParents( code, listChain );
        LocalizationSubsystemInternal::appendWithParents( _fallbackLanguage, listChain );
        for ( const string& candidate : listChain )
        {
            const CultureInfo* pCulture = _cultureTable.findCulture( candidate );
            if ( pCulture != nullptr && pCulture->_listFont.empty() == false )
                return pCulture->_listFont;
        }
        return {};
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
            const bool                     bNoTextLoaded = _listProject.empty() && _mapLooseTable.empty();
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

    const utf8* LocalizationSubsystem::findGameInstanceStateName() const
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
        // 에셋 조건의 `locale` 축 — 언어별 값 · 경로 교체(`<_when _if="locale.ko">` · `<Remap when>`)가 읽는다. 언어 코드는 이미 `CultureTable::normalizeCode` 를 지나
        // 소문자 · `_` 꼴이라(`en-US` → `locale.en_us`) 축 값으로 늘 받힌다. 받히지 않으면 `AssetTags` 가 오류를 남긴다. 언어가 없으면 축도 없다.
        (void)engine::getSubsystem<AssetTags>().setAxisValue( AssetTags::kLocaleAxis, getCurrentLanguage() );
    }

    void LocalizationSubsystem::notifyLanguageChanged( string_view oldLanguage, string_view newLanguage )
    {
        syncLocaleTag();
        _textRevision.fetch_add( 1, std::memory_order_relaxed );
        _onLanguageChanged.broadcast( oldLanguage, newLanguage );
    }

    ReloadResult LocalizationSubsystem::reloadChangedFile( const AssetID& changedID )
    {
        string            projectPath;
        LocalizationScope scope{ LocalizationScope::Game };
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            for ( const MountedProject& project : _listProject )
            {
                for ( const string& filePath : project._listFilePath )
                {
                    // 둘 다 에셋 id 다 — 정규화한 id 가 같은지만 본다(꼬리 글자로 같다고 보면 다른 폴더의 같은 이름 파일 저장이 엉뚱한 프로젝트를 다시 읽는다).
                    const bool bSameFile = filePath.empty() == false && PathUtil::isSameAssetID( filePath, changedID.view() );
                    if ( projectPath.empty() && bSameFile )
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
                const expected<void> checked = validateKeyHashesLocked( span<const MountedProject>( &reloaded, 1 ), nullptr );
                if ( checked.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationSubsystem.KeyHashCollision", "Localization project '%#' is not reloaded - keeping the previous text: %#", projectPath.c_str(), checked.error() );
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
        SW_LOG_INFO_ID( "LocalizationSubsystem.ReloadedLocalizationProjectChanged", "Reloaded localization project '%#' (changed: %#).", projectPath.c_str(), changedID.view() );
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
                if ( filePath.empty() == false && PathUtil::isSameAssetID( filePath, path ) )
                    return true;
            }
        }
        return false;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( LocalizationSubsystem );
    SW_ENGINE_SUBSYSTEM( LocalizationSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
