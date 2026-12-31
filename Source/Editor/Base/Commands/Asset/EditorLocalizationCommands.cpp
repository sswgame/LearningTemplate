#include "pch.h"

#include "Editor/Base/Commands/Asset/EditorLocalizationCommands.h"

#include "Core/Concurrency/StopToken.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Asset/EditorFileTransaction.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Localization/LocalizationTools.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorLocalizationCommandsInternal
        {
            /** @brief 프로젝트 파일을 읽어 @p outSheet 의 경로 · 문화권 · 원문 표 자리를 채웁니다. 표는 읽지 않습니다. */
            [[nodiscard]] static expected<void> readProjectLayout( const DiskPath& projectPath, LocalizationSheet& outSheet )
            {
                LocalizationProject  project;
                const expected<void> read = project.loadFromFile( projectPath );
                if ( read.has_value() == false )
                    return read;
                outSheet._projectPath   = projectPath;
                outSheet._sourceCulture = project._sourceCulture;
                outSheet._listCulture   = project._listCulture;
                for ( const string& tableName : project._listStringTable )
                {
                    outSheet._listTablePath.push_back( LocalizationProject::makeSiblingPath( projectPath, tableName ) );
                }
                return read;
            }

            /** @brief 원문 테이블들을 읽습니다. 못 읽은 테이블이 있으면 false 입니다. */
            [[nodiscard]] static bool readSourceTables( const LocalizationSheet& sheet, vector<SourceStringTable>& outListTable )
            {
                outListTable.clear();
                bool bAllRead{ true };
                for ( const DiskPath& tablePath : sheet._listTablePath )
                {
                    SourceStringTable&   table = outListTable.emplace_back();
                    const expected<void> read  = table.loadFromFile( tablePath );
                    if ( read.has_value() == false )
                    {
                        SW_LOG_WARNING_ID( "EditorLocalizationCommands.StringTableCannotRead", "String table '%#' cannot be read - it is not shown and saving will not overwrite it: %#", tablePath.c_str(),
                                           read.error() );
                        bAllRead = false;
                    }
                }
                return bAllRead;
            }

            /** @brief 번역 테이블 하나를 읽습니다. 파일이 없으면 빈 테이블로 true 이고, 있는데 못 읽으면 false 입니다. */
            [[nodiscard]] static bool readTranslation( const DiskPath& path, string_view culture, TranslationTable& outTable )
            {
                outTable = TranslationTable{};
                outTable.setCulture( culture );
                if ( FileUtil::exists( path ) == false )
                    return true;
                const expected<void> read = outTable.loadFromFile( path );
                if ( read.has_value() )
                    return true;
                SW_LOG_WARNING_ID( "EditorLocalizationCommands.TranslationTableCannotRead", "Translation table '%#' cannot be read - its strings are not shown and saving will not overwrite it: %#", path.c_str(),
                                   read.error() );
                return false;
            }

            /**
             * @brief 줄마다 표 번호가 표 목록 안이고 번역 칸 수가 문화권 수와 같은지 봅니다. 어긋난 줄이 있으면 오류를 남기고 false 입니다.
             * @details 범위 밖 번호를 표 0 으로, 모자란 번역 칸을 짧은 쪽으로 맞추면 엉뚱한 표에 쓰거나 번역을 말없이 빠뜨린다.
             */
            [[nodiscard]] static bool validateSheet( const LocalizationSheet& sheet )
            {
                for ( const LocalizationRecord& record : sheet._listRecord )
                {
                    if ( record._tableIndex < sheet._listTablePath.size() && record._listTranslation.size() == sheet._listCulture.size() )
                        continue;
                    SW_LOG_ERROR_ID( "EditorLocalizationCommands.RecordOutOfShape", "Localization is not saved - key '%#' names table %# of %# and has %# translation(s) for %# culture(s)", record._key,
                                     record._tableIndex, sheet._listTablePath.size(), record._listTranslation.size(), sheet._listCulture.size() );
                    return false;
                }
                return true;
            }

            /** @brief 지운 키를 모든 표에서 빼고, 고친 줄을 원문 · 번역 표에 적용합니다. 번역이 그대로면 두고(원문만 고쳤으면 그 번역은 낡은 것이 된다), 빈 번역은 지웁니다. 줄 모양은 `validateSheet` 가 봤다. */
            static void applySheetEdits( const LocalizationSheet& sheet, vector<SourceStringTable>& inoutListTable, vector<TranslationTable>& inoutListTranslation )
            {
                for ( const string& removedKey : sheet._listRemovedKey )
                {
                    for ( SourceStringTable& table : inoutListTable )
                    {
                        (void)table.removeEntry( removedKey ); // 그 테이블에 없는 키면 false 이고 할 일이 없다
                    }
                    for ( TranslationTable& translation : inoutListTranslation )
                    {
                        (void)translation.removeEntry( removedKey ); // 번역이 없는 키면 false 이고 할 일이 없다
                    }
                }

                for ( const LocalizationRecord& record : sheet._listRecord )
                {
                    if ( record._bModified == false )
                        continue;
                    SourceTextEntry& source = inoutListTable[record._tableIndex].getOrCreateEntry( record._key );
                    source._source          = record._source;
                    source._context         = record._context;
                    source._comment         = record._comment;
                    source._maxLength       = record._maxLength;
                    const uint64 sourceHash = SourceTextEntry::computeSourceHash( record._source );
                    for ( size_t cultureIndex = 0; cultureIndex < inoutListTranslation.size(); ++cultureIndex )
                    {
                        TranslationTable& translation = inoutListTranslation[cultureIndex];
                        const string&     text        = record._listTranslation[cultureIndex];
                        if ( text.empty() )
                        {
                            (void)translation.removeEntry( record._key ); // 번역이 없던 키면 false 이고 할 일이 없다
                            continue;
                        }
                        // 글이 같아도 `Current` 면 사람이 "이 원문의 번역이 맞다" 고 확인한 것이다. 낡음 · 검토 표시를 걷으려고 글을 고칠 필요가 없다(언리얼 번역 편집기의 Needs Review → Completed).
                        const bool              bConfirmed = cultureIndex < record._listState.size() && record._listState[cultureIndex] == TranslationState::Current;
                        const TranslationEntry* pExisting  = translation.findEntry( record._key );
                        const bool              bSameText  = pExisting != nullptr && pExisting->_text == text;
                        if ( bSameText && bConfirmed == false )
                            continue; // 번역은 그대로 둔다. 원문만 고쳤으면 이 번역은 낡은 것이 된다
                        TranslationEntry& entry = translation.getOrCreateEntry( record._key );
                        entry._text             = text;
                        entry._sourceHash       = sourceHash;
                        entry._bReview          = false;
                    }
                }
            }

            /**
             * @brief 원문 표와 번역 표를 파일 저널 하나로 묶어 씁니다(`EditorFileTransaction::writeFile`). 번역이 하나도 없는 문화권의 빈 파일은 만들지 않습니다.
             * @details 표를 차례로 쓰다 중간에 지면 앞 표만 바뀐 프로젝트가 남는다(원문은 새것, 번역은 옛것). 그래서 하나라도 지면 모두 되돌린다.
             * @return 모두 썼으면 true 입니다. 아니면 오류를 남기고 아무 표도 바꾸지 않은 채 false 입니다.
             */
            [[nodiscard]] static bool writeSheetTables( AssetWriter& writer, const LocalizationSheet& sheet, const vector<SourceStringTable>& listTable, const vector<TranslationTable>& listTranslation )
            {
                EditorFileTransaction transaction{ EditorFileTransaction::getDefaultJournalRoot(), "save localization" };
                if ( transaction.begin() == false )
                    return false;
                bool bAllWritten{ true };
                for ( size_t tableIndex = 0; bAllWritten && tableIndex < listTable.size(); ++tableIndex )
                {
                    const DiskPath&          path  = sheet._listTablePath[tableIndex];
                    const SourceStringTable& table = listTable[tableIndex];
                    bAllWritten                    = transaction.writeFile( writer, path, [&]
                    { return writer.saveAsset( path, table ); } );
                }
                for ( size_t cultureIndex = 0; bAllWritten && cultureIndex < listTranslation.size(); ++cultureIndex )
                {
                    const DiskPath          path        = LocalizationProject::makeTranslationPath( sheet._projectPath, sheet._listCulture[cultureIndex] );
                    const TranslationTable& translation = listTranslation[cultureIndex];
                    if ( translation.getEntries().empty() && FileUtil::exists( path ) == false )
                        continue; // 번역이 하나도 없는 문화권의 빈 파일은 만들지 않는다
                    bAllWritten = transaction.writeFile( writer, path, [&]
                    { return writer.saveAsset( path, translation ); } );
                }
                // 되돌리지 못한 파일은 `finish` 가 오류로 남기고 다음 기동이 다시 되돌린다.
                const EditorFileTransaction::FinishResult finished = transaction.finish( bAllWritten );
                if ( finished == EditorFileTransaction::FinishResult::Committed )
                    return true;
                if ( finished == EditorFileTransaction::FinishResult::RolledBack )
                    SW_LOG_WARNING_ID( "EditorLocalizationCommands.SaveRolledBack", "Localization is not saved - '%#' was rolled back, no table changed on disk", sheet._projectPath.c_str() );
                return false;
            }
        };
    } // namespace

    uint32 LocalizationRecord::measureTranslation( size_t cultureIndex ) const
    {
        return StringUtil::countCodepoints( _listTranslation[cultureIndex] );
    }

    bool LocalizationRecord::isTranslationTooLong( size_t cultureIndex ) const
    {
        return _maxLength != 0 && measureTranslation( cultureIndex ) > _maxLength;
    }

    bool LocalizationRecord::needsWork() const
    {
        for ( const TranslationState state : _listState )
        {
            if ( state != TranslationState::Current )
                return true;
        }
        return false;
    }

    vector<GameDataFolder> EditorLocalizationCommands::collectGameDataFolders()
    {
        vector<GameDataFolder> listFolder;
        for ( string& packRoot : EditorPaths::collectGamePackRoots() )
        {
            DiskPath found = EditorPaths::findContentFolder( PathUtil::joinPath( packRoot, constant::path::kDefinitionsFolder ) );
            if ( found.empty() == false )
                listFolder.push_back( GameDataFolder{ std::move( packRoot ), std::move( found ) } );
        }
        return listFolder;
    }

    bool EditorLocalizationCommands::loadLocalizationProject( string_view projectPathView, LocalizationSheet& outSheet )
    {
        const DiskPath projectPath( FileUtil::toDiskPath( projectPathView ) ); // @p outSheet 의 경로를 넘겨받았을 수 있으므로 비우기 전에 복사한다
        outSheet                  = LocalizationSheet{};
        const expected<void> read = EditorLocalizationCommandsInternal::readProjectLayout( projectPath, outSheet );
        if ( read.has_value() == false )
        {
            SW_LOG_WARNING_ID( "EditorLocalizationCommands.LocalizationProjectCannotRead", "Localization project cannot be read: %#", read.error() );
            return false;
        }

        vector<SourceStringTable> listTable;
        bool                      bAllRead = EditorLocalizationCommandsInternal::readSourceTables( outSheet, listTable );
        vector<TranslationTable>  listTranslation( outSheet._listCulture.size() );
        for ( size_t cultureIndex = 0; cultureIndex < outSheet._listCulture.size(); ++cultureIndex )
        {
            const DiskPath path = LocalizationProject::makeTranslationPath( projectPath, outSheet._listCulture[cultureIndex] );
            bAllRead            = EditorLocalizationCommandsInternal::readTranslation( path, outSheet._listCulture[cultureIndex], listTranslation[cultureIndex] ) && bAllRead;
        }

        for ( size_t tableIndex = 0; tableIndex < listTable.size(); ++tableIndex )
        {
            for ( const auto& [key, entry] : listTable[tableIndex].getEntries() )
            {
                LocalizationRecord& record = outSheet._listRecord.emplace_back();
                record._key                = key;
                record._source             = entry._source;
                record._context            = entry._context;
                record._comment            = entry._comment;
                record._maxLength          = entry._maxLength;
                record._tableIndex         = static_cast<uint32>( tableIndex );
                for ( const TranslationTable& translation : listTranslation )
                {
                    const TranslationEntry* pTranslation = translation.findEntry( key );
                    record._listTranslation.push_back( pTranslation != nullptr ? pTranslation->_text : string{} );
                    record._listState.push_back( translation.computeState( key, &entry ) );
                }
            }
        }
        return bAllRead;
    }

    void EditorLocalizationCommands::collectLocalizationFiles( const LocalizationSheet& sheet, vector<DiskPath>& outListPath )
    {
        for ( const DiskPath& tablePath : sheet._listTablePath )
        {
            outListPath.push_back( tablePath );
        }
        for ( const string& culture : sheet._listCulture )
        {
            outListPath.push_back( LocalizationProject::makeTranslationPath( sheet._projectPath, culture ) );
            DiskPath poPath = LocalizationTools::makePortableObjectPath( sheet._projectPath, culture );
            if ( FileUtil::exists( poPath ) )
                outListPath.push_back( std::move( poPath ) ); // 저장이 함께 다시 쓴다 — 잠금 · 읽기 전용 확인에 든다
        }
    }

    vector<AssetReadBaseline> EditorLocalizationCommands::captureLocalizationBaseline( string_view projectPathView )
    {
        vector<AssetReadBaseline> listBaseline;
        LocalizationSheet         sheet;
        if ( EditorLocalizationCommandsInternal::readProjectLayout( FileUtil::toDiskPath( projectPathView ), sheet ).has_value() == false )
            return listBaseline; // 이어지는 읽기가 이유를 알린다
        vector<DiskPath> listPath;
        collectLocalizationFiles( sheet, listPath );
        for ( const DiskPath& path : listPath )
        {
            listBaseline.emplace_back( path );
        }
        return listBaseline;
    }

    bool EditorLocalizationCommands::saveLocalizationProject( AssetWriter& writer, LocalizationSheet& inoutSheet )
    {
        using Internal = EditorLocalizationCommandsInternal;
        if ( Internal::validateSheet( inoutSheet ) == false )
            return false;
        // 표 하나라도 잠그지 않았으면(읽기 전용) 아무것도 쓰지 않는다. 패널 저장 · 표 단추가 같은 확인을 지난다.
        vector<DiskPath> listPath;
        collectLocalizationFiles( inoutSheet, listPath );
        if ( writer.validateSave( listPath ) == false )
            return false;
        if ( LocalizationTools::validatePoImported( inoutSheet._projectPath.str(), {} ) == false )
            return false; // 번역가가 고친 PO 를 덮지 않는다. 고친 표시가 남아 들인 뒤 다시 저장한다
        // 디스크의 지금 내용 위에 고친 줄만 적용한다. 그래야 수집기가 적은 출처, 번역가 메모, 검토 표시가 유지된다.
        // 표마다 읽기 앞의 내용을 기준으로 받는다. 읽은 뒤 쓰기 전에 도구(글 모으기 · PO 가져오기)가 고친 표를 옛 내용으로 덮지 않는다.
        vector<AssetReadBaseline> listBaseline;
        for ( const DiskPath& path : listPath )
        {
            listBaseline.emplace_back( path );
        }
        vector<SourceStringTable> listTable;
        if ( Internal::readSourceTables( inoutSheet, listTable ) == false )
        {
            SW_LOG_ERROR_ID( "EditorLocalizationCommands.LocalizationNotSavedString", "Localization is not saved - a string table could not be read (fix it and save again)" );
            return false;
        }
        // 깨진 번역 표가 하나라도 있으면 아무 표도 쓰지 않는다. 덮어쓰면 그 문화권 번역이 모두 지워지고, 나머지만 쓰면 표끼리 어긋난다.
        vector<TranslationTable> listTranslation( inoutSheet._listCulture.size() );
        for ( size_t cultureIndex = 0; cultureIndex < inoutSheet._listCulture.size(); ++cultureIndex )
        {
            const DiskPath path = LocalizationProject::makeTranslationPath( inoutSheet._projectPath, inoutSheet._listCulture[cultureIndex] );
            if ( Internal::readTranslation( path, inoutSheet._listCulture[cultureIndex], listTranslation[cultureIndex] ) == false )
            {
                SW_LOG_ERROR_ID( "EditorLocalizationCommands.TranslationTableCouldNot2", "Localization is not saved - translation table '%#' could not be read (fix the file and save again)", path.c_str() );
                return false;
            }
        }

        for ( const AssetReadBaseline& baseline : listBaseline )
        {
            writer.acceptRead( baseline );
        }

        Internal::applySheetEdits( inoutSheet, listTable, listTranslation );
        if ( Internal::writeSheetTables( writer, inoutSheet, listTable, listTranslation ) == false )
            return false; // 고친 표시를 남겨 다시 저장할 수 있게 한다

        bool bPoDiffers{ false };
        if ( LocalizationTools::refreshProjectPo( inoutSheet._projectPath.str(), {}, WriteMode::Apply, bPoDiffers ) == false )
            SW_LOG_WARNING_ID( "EditorLocalizationCommands.PoNotRefreshed", "'%#' 의 표는 저장했지만 PO 를 다시 쓰지 못했다(까닭은 위 로그)", inoutSheet._projectPath.c_str() );

        for ( LocalizationRecord& record : inoutSheet._listRecord )
        {
            record._bModified = false;
        }
        inoutSheet._listRemovedKey.clear();

        // 콘텐츠 트리 밖의 프로젝트(id 없음)와 올리지 않은 프로젝트(NotTracked)는 다시 읽을 것이 없다. 저장은 끝났으니 다시 읽기 실패(관리자가 오류를 남겼다)는 실행 중 글이 예전 것이라는 알림이다.
        const string projectID     = editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( inoutSheet._projectPath );
        const bool   bReloadFailed = projectID.empty() == false && editor::EditorSubsystem::getSubsystem<LocalizationSubsystem>().reloadChangedFile( AssetID{ projectID } ) == ReloadResult::Failed;
        SW_LOG_INFO_ID( "EditorLocalizationCommands.SavedLocalizationProject", "Saved localization project '%#'.", inoutSheet._projectPath.c_str() );
        if ( bReloadFailed )
            SW_LOG_WARNING_ID( "EditorLocalizationCommands.RunningGameKeepsPrevious", "The running game keeps the previous text of '%#' until it reloads", inoutSheet._projectPath.c_str() );
        return true;
    }

    bool EditorLocalizationCommands::collectGameDataFiles( const GameDataFolder& dataFolder, vector<GameDataFileEntry>& outList )
    {
        vector<DiskPath> listFile;
        const bool       bListed = EditorContentScan::collectFiles( dataFolder._absolutePath, EditorContentScan::kArrDataXMLExtension, listFile, ScanDepth::Recursive ); // 표는 묶음 폴더(`hub/` · `velmora/`) 아래에 있다

        for ( const DiskPath& file : listFile )
        {
            GameDataFileEntry entry{};
            string            relativePath;
            if ( PathUtil::tryMakePathUnderRoot( dataFolder._absolutePath.str(), file.str(), relativePath ) == false )
                continue; // 훑은 파일은 늘 폴더 아래다
            entry._label        = PathUtil::joinPath( dataFolder._packRoot, relativePath );
            entry._absolutePath = file;
            outList.push_back( std::move( entry ) );
        }
        return bListed;
    }

    optional<LocalizationLoadResult> EditorLocalizationCommands::loadLocalizationJob( const LocalizationLoadRequest& request, const StopToken& stopToken )
    {
        if ( stopToken.isStopRequested() )
            return nullopt; // 종료가 시작됐다 — 읽기를 시작하지 않는다
        LocalizationLoadResult result;
        LocalizationTools::collectProjectsUnder( request._listProjectRoot, result._listProjectPath );
        const bool bInRange  = request._projectIndex >= 0 && static_cast<size_t>( request._projectIndex ) < result._listProjectPath.size();
        result._projectIndex = bInRange ? request._projectIndex : 0;
        if ( result._listProjectPath.empty() == false )
        {
            const string& projectPath = result._listProjectPath[static_cast<size_t>( result._projectIndex )];
            result._listBaseline      = captureLocalizationBaseline( projectPath );
            (void)loadLocalizationProject( projectPath, result._sheet ); // 읽지 못한 테이블은 경고로 남고 그 칸만 빈다(저장은 그 파일을 덮지 않는다)
        }
        if ( stopToken.isStopRequested() )
            return nullopt;
        return result;
    }

    optional<vector<GameDataFileEntry>> EditorLocalizationCommands::collectGameDataJob( const vector<GameDataFolder>& listDataFolder, const StopToken& stopToken )
    {
        if ( stopToken.isStopRequested() )
            return nullopt;
        vector<GameDataFileEntry> listEntry;
        for ( const GameDataFolder& dataFolder : listDataFolder )
        {
            // 표시용 목록이다 — data 폴더가 없으면 빈 목록이 맞고, 도중에 멈춘 목록은 경로와 함께 알린 뒤 모은 데까지 보인다.
            (void)collectGameDataFiles( dataFolder, listEntry );
        }
        if ( stopToken.isStopRequested() )
            return nullopt;
        return listEntry;
    }
} // namespace sw::editor
