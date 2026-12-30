#include "pch.h"

#include "Engine/Text/Localization/LocalizationProjectSet.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/ByteRange.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Text/Localization/CultureInfo.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 프로젝트 하나 읽기
    // 프로젝트 · 테이블 · 번역 경로는 모두 에셋 id 라 `AssetIO` 로 읽는다. 루트 밖 폴더(테스트 임시 폴더, 도구 작업 폴더)는 `AssetPaths::mountDiskDomain` 으로 붙인다.
    // ------------------------------------------------------------------------------
    optional<MountedLocalizationProject> MountedLocalizationProject::loadFromAsset( const AssetID& assetID, LocalizationScope scope, ContentSource source )
    {
        // 기댄 파일(없어서 건너뛴 번역 표 포함)은 에셋 입구가 적는다. 읽는 줄마다 손으로 접으면 줄을 더할 때 빠뜨린 파일이 바뀌어도 그대로라고 답한다.
        AssetReadTrace             trace;
        MountedLocalizationProject project;
        project._scope = scope;
        if ( project.readProjectFile( assetID ) == false )
            return nullopt;
        if ( source == ContentSource::Cooked )
        {
            project._listCookedCulture = project._project.collectCookedCultures();
        }
        else
        {
            // 하나를 못 읽어도 나머지를 마저 읽어 오류를 한 번에 남긴다.
            const bool bSourceRead      = project.readSourceTables();
            const bool bTranslationRead = project.readTranslations();
            if ( bSourceRead == false || bTranslationRead == false )
                return nullopt; // 일부 표만 읽은 프로젝트를 올리면 빠진 문화권의 글이 폴백으로 조용히 나온다
        }
        project._readDigest = trace.makeDigest();
        return project;
    }

    bool MountedLocalizationProject::readProjectFile( const AssetID& assetID )
    {
        const string_view projectPath = assetID.view();
        string            text;
        if ( AssetIO::readTextAssetOrLog( assetID, "현지화 프로젝트", text ) == false )
            return false;
        const expected<void> read = _project.loadFromDetachedText( text, projectPath );
        if ( read.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.LocalizationProjectNotLoaded", "Localization project is not loaded: %#", read.error() );
            return false;
        }
        _projectPath = string( projectPath );
        _listFilePath.push_back( _projectPath );
        return true;
    }

    bool MountedLocalizationProject::readSourceTables()
    {
        string text;
        bool   bAllRead{ true };
        for ( const string& tableName : _project._listStringTable )
        {
            const string tablePath = LocalizationProject::makeSiblingPath( _projectPath, tableName );
            _listFilePath.push_back( tablePath );
            SourceStringTable    table;
            const bool           bTextRead = AssetIO::readTextAsset( AssetID{ tablePath }, text );
            const expected<void> read      = bTextRead
                                               ? table.loadFromDetachedText( text, tablePath )
                                               : expected<void>{ unexpected( Error{ Error::Type::NotFound, "cannot read the file", tablePath } ) };
            if ( read.has_value() == false )
            {
                SW_LOG_ERROR_ID( "LocalizationSubsystem.StringTableNotLoaded", "String table '%#' is not loaded: %#", tablePath.c_str(), read.error() );
                bAllRead = false;
                continue;
            }
            for ( const auto& [key, entry] : table.getEntries() )
            {
                if ( ContainerUtil::contains( _mapSource, key ) )
                {
                    SW_LOG_ERROR_ID( "LocalizationSubsystem.StringTableKeyAlready", "String table '%#': key '%#' is already defined by another table of project '%#'", tablePath.c_str(), key.c_str(),
                                     _project._name.c_str() );
                    continue;
                }
                _mapSource[key] = entry;
            }
        }
        return bAllRead;
    }

    bool MountedLocalizationProject::readTranslations()
    {
        string text;
        bool   bAllRead{ true };
        for ( const string& culture : _project._listCulture )
        {
            const string translationPath = LocalizationProject::makeTranslationPath( _projectPath, culture );
            _listFilePath.push_back( translationPath );
            if ( AssetIO::hasAsset( AssetID{ translationPath } ) == false )
                continue; // 아직 번역이 없는 문화권이다. 수집과 가져오기가 만든다
            if ( AssetIO::readTextAsset( AssetID{ translationPath }, text ) == false )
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
            // 낡은 · 검토 · 원문 없는 번역은 화면에 내지 않는다. 가리는 곳은 여기 하나다.
            ContainerUtil::removeIf( translation.getMutableEntries(), [this, &translation]( const auto& entry )
            {
                const auto                   sourceIt = _mapSource.find( entry.first );
                const SourceTextEntry* const pSource  = sourceIt != _mapSource.end() ? &sourceIt->second : nullptr;
                return translation.computeState( entry.first, pSource ) != TranslationState::Current;
            } );
            _listTranslation.push_back( std::move( translation ) );
        }
        return bAllRead;
    }

    // ------------------------------------------------------------------------------
    // 프로젝트 · 낱개 테이블 묶음
    // ------------------------------------------------------------------------------
    LocalizationProjectSet::LocalizationProjectSet( LocalizationKeyIndex::KeyHashFunction pKeyHash )
        : _listProject{}
        , _mapLooseTable{}
        , _pKeyHash{ pKeyHash }
    {
    }

    expected<void> LocalizationProjectSet::addProjects( vector<MountedLocalizationProject> listIncoming )
    {
        const expected<void> validated = validateKeyHashes( listIncoming, nullptr );
        if ( validated.has_value() == false )
            return validated;
        for ( MountedLocalizationProject& incoming : listIncoming )
        {
            const auto isReplaced = [&incoming]( const MountedLocalizationProject& project )
            { return project.isSameProject( incoming ); };
            const optional<size_t> replacedIndex = VectorUtil::findIndexIf( _listProject, isReplaced );
            if ( replacedIndex.has_value() == false )
            {
                _listProject.push_back( std::move( incoming ) );
                continue;
            }
            // 이름이 같은 것과 파일이 같은 것이 따로 올라 있으면 둘 다 바뀐다. 자리는 앞의 것이다(뒤에 올린 프로젝트가 덮는 차례를 지킨다).
            VectorUtil::removeIf( _listProject, isReplaced );
            _listProject.insert( _listProject.begin() + static_cast<ptrdiff_t>( *replacedIndex ), std::move( incoming ) );
        }
        return {};
    }

    bool LocalizationProjectSet::removeProjects( LocalizationScope scope )
    {
        return VectorUtil::removeIf( _listProject, [scope]( const MountedLocalizationProject& project )
        { return project._scope == scope; } ) > 0;
    }

    bool LocalizationProjectSet::removeUnregisteredModuleProjects( const vector<string>& listRegisteredPath )
    {
        return VectorUtil::removeIf( _listProject, [&listRegisteredPath]( const MountedLocalizationProject& project )
        { return project._scope == LocalizationScope::Module && VectorUtil::contains( listRegisteredPath, project._projectPath ) == false; } ) > 0;
    }

    vector<string> LocalizationProjectSet::collectUnmountedModulePaths( const vector<string>& listRegisteredPath ) const
    {
        vector<string> listPath;
        for ( const string& path : listRegisteredPath )
        {
            const bool bMounted = ContainerUtil::containsIf( _listProject, [&path]( const MountedLocalizationProject& project )
            { return project._scope == LocalizationScope::Module && project._projectPath == path; } );
            if ( bMounted == false )
                listPath.push_back( path );
        }
        return listPath;
    }

    expected<void> LocalizationProjectSet::addLooseTable( const string& culture, const TranslationTable& incoming )
    {
        const expected<void> validated = validateKeyHashes( {}, &incoming );
        if ( validated.has_value() == false )
            return validated;
        TranslationTable& loose = _mapLooseTable[culture];
        loose.setCulture( culture );
        for ( const auto& [key, entry] : incoming.getEntries() )
        {
            loose.getOrCreateEntry( key ) = entry;
        }
        return {};
    }

    bool LocalizationProjectSet::removeLooseTable( const string& culture )
    {
        return _mapLooseTable.erase( culture ) > 0;
    }

    expected<void> LocalizationProjectSet::validateKeyHashes( span<const MountedLocalizationProject> listIncoming, const TranslationTable* pIncomingLoose ) const
    {
        LocalizationKeyIndex index{ _pKeyHash };
        const auto           addKeys = [&index]( const auto& mapEntry ) -> expected<void>
        {
            for ( const auto& [key, entry] : mapEntry )
            {
                const expected<uint64> added = index.add( key );
                if ( added.has_value() == false )
                    return unexpected( added.error() );
            }
            return {};
        };

        // 남긴 번역의 키는 모두 원문에 있다(`readTranslations`) — 프로젝트는 원문 키만 보면 된다.
        for ( const MountedLocalizationProject& project : _listProject )
        {
            const bool bReplaced = ContainerUtil::containsIf( listIncoming, [&project]( const MountedLocalizationProject& incoming )
            { return project.isSameProject( incoming ); } );
            if ( bReplaced )
                continue;
            const expected<void> added = addKeys( project._mapSource );
            if ( added.has_value() == false )
                return added;
        }
        for ( const MountedLocalizationProject& incoming : listIncoming )
        {
            const expected<void> added = addKeys( incoming._mapSource );
            if ( added.has_value() == false )
                return added;
        }
        for ( const auto& [culture, loose] : _mapLooseTable )
        {
            const expected<void> added = addKeys( loose.getEntries() );
            if ( added.has_value() == false )
                return added;
        }
        if ( pIncomingLoose != nullptr )
            return addKeys( pIncomingLoose->getEntries() );
        return {};
    }

    const MountedLocalizationProject* LocalizationProjectSet::findProjectByFile( string_view assetPath ) const
    {
        // 둘 다 에셋 id 다 — 정규화한 id 가 같은지만 본다(꼬리 글자로 같다고 보면 다른 폴더의 같은 이름 파일 저장이 엉뚱한 프로젝트를 다시 읽는다).
        return VectorUtil::findIf( _listProject, [assetPath]( const MountedLocalizationProject& project )
        {
            return ContainerUtil::containsIf( project._listFilePath, [assetPath]( const string& filePath )
            { return filePath.empty() == false && PathUtil::isSameAssetID( filePath, assetPath ); } );
        } );
    }

    expected<void> LocalizationProjectSet::appendCultureTexts( string_view culture, LocalizationBinaryTable& inoutTable ) const
    {
        for ( const MountedLocalizationProject& project : _listProject )
        {
            if ( project._project._sourceCulture == culture )
            {
                for ( const auto& [key, entry] : project._mapSource )
                {
                    const expected<void> added = inoutTable.setText( key, entry._source );
                    if ( added.has_value() == false )
                        return added;
                }
            }
            for ( const TranslationTable& translation : project._listTranslation )
            {
                if ( translation.getCulture() != culture )
                    continue;
                for ( const auto& [key, entry] : translation.getEntries() )
                {
                    const expected<void> added = inoutTable.setText( key, entry._text );
                    if ( added.has_value() == false )
                        return added;
                }
            }
        }
        return {};
    }

    // ------------------------------------------------------------------------------
    // 쿠킹된 이진 표
    // ------------------------------------------------------------------------------
    optional<vector<LocalizationProjectSet::CookedTableRead>> LocalizationProjectSet::collectCookedReads( const vector<string>& listLookupCulture ) const
    {
        vector<CookedTableRead> listRead;
        bool                    bAnyOutsideChain{ false };
        for ( const MountedLocalizationProject& project : _listProject )
        {
            for ( const string& culture : project._listCookedCulture )
            {
                const bool bInChain = VectorUtil::contains( listLookupCulture, culture );
                const bool bLoaded  = ContainerUtil::contains( project._mapCookedTable, culture );
                bAnyOutsideChain    = bAnyOutsideChain || ( bLoaded && bInChain == false );
                if ( bInChain && bLoaded == false )
                    listRead.push_back( CookedTableRead{ project._project._name, project._projectPath, culture, project._project.makeCookedTablePath( project._projectPath, culture ), {} } );
            }
        }
        if ( listRead.empty() && bAnyOutsideChain == false )
            return nullopt;
        return listRead;
    }

    void LocalizationProjectSet::CookedTableRead::load()
    {
        vector<uint8> bytes;
        if ( AssetIO::readBinaryAsset( AssetID{ _tablePath }, ByteRange::whole(), bytes ) == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.CookedTableMissing", "Cooked content requires the cooked localization table '%#' (project '%#', culture '%#')", _tablePath, _projectName, _culture );
            return;
        }
        const expected<void> parsed = _table.parse( bytes.data(), bytes.size() );
        if ( parsed.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.CookedTableRejected", "Cooked localization table '%#' is not loaded: %#", _tablePath, parsed.error() );
            return;
        }
        if ( CultureTable::normalizeCode( _table.getCulture() ) != _culture )
        {
            SW_LOG_ERROR_ID( "LocalizationSubsystem.CookedTableCulture", "Cooked localization table '%#' says culture '%#' but '%#' was expected", _tablePath, _table.getCulture(), _culture );
            _table = LocalizationBinaryTable{};
        }
    }

    void LocalizationProjectSet::applyCookedReads( vector<CookedTableRead> listRead, const vector<string>& listLookupCulture )
    {
        for ( CookedTableRead& read : listRead )
        {
            if ( read._table.getCulture().empty() )
                continue;
            MountedLocalizationProject* const pProject = VectorUtil::findIf( _listProject, [&read]( const MountedLocalizationProject& project )
            { return project._project._name == read._projectName && project._projectPath == read._projectPath; } );
            if ( pProject != nullptr )
                pProject->_mapCookedTable[read._culture] = std::move( read._table );
        }
        for ( MountedLocalizationProject& project : _listProject )
        {
            ContainerUtil::removeIf( project._mapCookedTable, [&listLookupCulture]( const auto& entry )
            { return VectorUtil::contains( listLookupCulture, entry.first ) == false; } );
        }
    }
} // namespace sw
