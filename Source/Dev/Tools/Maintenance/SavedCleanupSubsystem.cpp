#include "pch.h"

#include "Dev/Tools/Maintenance/SavedCleanupSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/DevToolsThreadAccess.h"

#include "Engine/Config/ConfigSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct SavedCleanupSubsystemInternal
        {
            struct Entry
            {
                AbsolutePath _path;
                int64        _writeTicks{ 0 };
                bool         _bFolder{ false };
            };

            /**
             * @brief `Saved` 아래 한 층 이상 아래의 폴더 @p relative 면 그 경로이고, 아니면 빈 값입니다: 빈 글 · 절대 경로 · `Saved` 밖으로 나가는 `..` · `Saved` 자신.
             * @details 폴더가 있으면 링크를 푼 실제 경로로도 한 번 더 본다(링크로 밖을 가리키는 폴더). 없는 폴더는 지울 것도 없다.
             */
            static optional<AbsolutePath> resolveUnderSaved( const AbsolutePath& saved, string_view relative )
            {
                if ( relative.empty() || PathText::isAbsolutePath( relative ) )
                    return nullopt;
                const AbsolutePath joined = saved.join( relative );
                return FileUtil::isPathUnderFolder( saved, joined ) ? optional<AbsolutePath>{ joined } : nullopt;
            }

            /**
             * @brief @p folder 바로 아래 항목을 새것부터 줄 세웁니다.
             * @details 쓰기 시각을 못 읽은 항목은 넣지 않는다(옮기지도 지우지도 않는다). 0 으로 두면 가장 오래된 것이 되어 `_minAgeSeconds` 를 건너뛰고 바로 버려진다.
             */
            static vector<Entry> listNewestFirst( const AbsolutePath& folder )
            {
                vector<Entry> listEntry;
                (void)FileUtil::forEachFolderEntry( folder, ScanDepth::TopOnly, [&listEntry]( const FolderEntry& entry )
                {
                    Entry item;
                    item._path    = entry.makePath();
                    item._bFolder = entry._bFolder;
                    // 파일의 쓰기 시각은 나열이 함께 줬다(`FolderEntry::_fileStat`) — 폴더만 다시 묻는다. 파일도 폴더도 아닌 항목은 시각이 0 이라 넣지 않는다.
                    FileStat   itemStat = entry._fileStat;
                    const bool bRead    = entry._bFolder ? FileUtil::getFileStat( item._path, itemStat, FileStatTarget::FileOrFolder ) : itemStat._writeTime != 0;
                    if ( bRead == false )
                        return true;
                    item._writeTicks = static_cast<int64>( itemStat._writeTime );
                    listEntry.push_back( std::move( item ) );
                    return true;
                } );
                VectorUtil::sort( listEntry, []( const Entry& left, const Entry& right )
                { return left._writeTicks > right._writeTicks; } );
                return listEntry;
            }

            /** @brief 이 프로세스의 버릴 더미입니다. 처음 옮기기 전에 더미 경로를 파일 세션 기록에 적는다 — 지우다 끝나면 다음 기동이 그 기록으로 거둔다. */
            struct TrashPile
            {
                AbsolutePath _folder;           ///< `<버릴 자리>/<파일 세션 id>`
                AbsolutePath _record;           ///< 파일 세션 폴더의 `kTrashRecordFileName`
                bool         _bOpened{ false }; ///< 기록을 적고 폴더를 만들었다

                /** @brief 기록을 적고 폴더를 만듭니다. 이미 했으면 true 입니다. */
                [[nodiscard]] bool open()
                {
                    if ( _bOpened )
                        return true;
                    string recordText{ _folder.str() };
                    recordText.append( 1, '\n' );
                    _bOpened = FileUtil::writeFile( _record, recordText ).has_value() && FileUtil::ensureFolderExists( _folder ).has_value();
                    return _bOpened;
                }
            };

            /** @brief @p folder 에서 최신 @p keepCount 개 뒤의 오래된 항목을 @p pile 로 옮깁니다(이름만 바꿔 곧바로 끝난다). 옮긴 수를 @p inoutMoved 에 더합니다. */
            static void moveOld( const AbsolutePath& folder, uint32 keepCount, int64 minAgeTicks, int64 nowTicks, TrashPile& pile, uint32& inoutMoved, const StopToken& stopToken )
            {
                const vector<Entry> listEntry = listNewestFirst( folder );
                for ( size_t index = keepCount; index < listEntry.size() && stopToken.isStopRequested() == false; ++index )
                {
                    const Entry& entry = listEntry[index];
                    if ( nowTicks - entry._writeTicks < minAgeTicks )
                        continue;
                    if ( pile.open() == false )
                        return;
                    if ( FileUtil::renamePath( entry._path, pile._folder.join( to_string( inoutMoved ) ) ).has_value() ) // 다른 폴더의 같은 이름과 겹치지 않게 번호로
                        ++inoutMoved;
                }
            }

            /**
             * @brief 더미 기록 @p record 에 적힌 더미를 지우고, 다 지웠으면 기록도 지웁니다. 기록이 없으면 할 일이 없다.
             * @details 기록은 `Saved` 아래 파일이지만 믿지 않는다 — @p saved 아래가 아닌 줄은 지우지 않고 기록에 남긴다(그 세션 폴더도 남는다).
             */
            static void removeRecordedPiles( const AbsolutePath& record, const AbsolutePath& saved )
            {
                string text;
                if ( FileUtil::readOptionalTextFile( record, text ) != ReadResult::Read )
                    return; // 없거나 못 읽었다(못 읽은 것은 읽기가 알렸다)
                bool bAllRemoved = true;
                for ( const string_view line : StringUtil::split( text, "\n", StringUtil::kSplitDropEmpty ) )
                {
                    const optional<AbsolutePath> pile = AbsolutePath::tryMake( line );
                    if ( pile.has_value() == false )
                    {
                        bAllRemoved = false;
                        continue;
                    }
                    const expected<FileWriteTarget> target = FileWriteTarget::open( *pile );
                    if ( target.has_value() == false || target->isUnder( saved, RootInclusion::ExcludeRoot ) == false )
                    {
                        bAllRemoved = false;
                        continue;
                    }
                    bAllRemoved = FileUtil::removeFolder( *target ).has_value() && bAllRemoved;
                }
                // 기록을 못 지우면 removeFile 이 알린다. 남은 기록의 더미는 이미 없어 다음 회수가 없는 폴더를 지운 것으로 보고 기록을 지운다.
                if ( bAllRemoved )
                    (void)FileUtil::removeFile( record );
            }
        };
    } // namespace

    SubsystemInitResult SavedCleanupSubsystem::initializeSubsystem()
    {
        _worker = thread( DevToolsThreadAccess::getKey(), "SavedCleanup", []( const StopToken& stopToken )
        { run( stopToken ); } );
        return SubsystemInitResult::Succeeded;
    }

    void SavedCleanupSubsystem::RetentionSettings::validate( ValidationContext& context ) const
    {
        // 이 폴더들 아래를 옮기고 지운다. `Saved` 밖(절대 경로 · `..`)이나 `Saved` 자신을 가리키면 다른 산출물 · 사용자 파일을 지우므로 설정째 거절한다.
        const AbsolutePath saved     = ProcessRoots::get()._saved;
        const auto         isOutside = [&saved]( const string& folder )
        { return SavedCleanupSubsystemInternal::resolveUnderSaved( saved, folder ).has_value() == false; };
        const bool bOutside = isOutside( _trashFolder ) || ContainerUtil::containsIf( _listRule, [&isOutside]( const RetentionRule& rule )
        { return isOutside( rule._folder ); } );
        if ( bOutside )
            context.addError( "SavedCleanup.Invalid", "_trashFolder and every _folder must be a non-empty folder below Saved (no absolute path, no '..' out of Saved, not Saved itself)" );
    }

    void SavedCleanupSubsystem::run( const StopToken& stopToken )
    {
        const expected<RetentionSettings> loaded = ConfigSubsystem::readConfig( RetentionSettings::kConfigFile );
        if ( loaded.has_value() == false )
        {
            SW_LOG_ERROR_ID( "SavedCleanup.ConfigInvalid", "Saved retention rules: %# - nothing is removed", loaded.error() );
            return;
        }
        const RetentionSettings& settings = *loaded;
        const AbsolutePath       saved    = ProcessRoots::get()._saved;
        const FileSession&       session  = FileSession::get();
        if ( session.isOpen() == false )
        {
            // 버릴 더미는 세션 폴더의 기록이 있어야 지우다 끊겨도 다음 기동이 잇는다
            SW_LOG_WARNING_ID( "SavedCleanup.NoFileSession", "Saved retention skipped - this process has no file session folder to record its trash pile" );
            return;
        }
        SavedCleanupSubsystemInternal::TrashPile pile{ saved.join( settings._trashFolder ).join( session.getID() ), session.getFolder().join( kTrashRecordFileName ) };
        const int64                              nowTicks    = FileUtil::getCurrentFileWriteTime();
        const int64                              minAgeTicks = settings._minAgeSeconds * FileUtil::kFileTimeTicksPerSecond;
        uint32                                   moved       = 0;
        for ( const RetentionRule& rule : settings._listRule )
        {
            const AbsolutePath folder = saved.join( rule._folder );
            if ( FileUtil::isFolder( folder ) == false )
                continue;
            if ( rule._bPerChild == false )
            {
                SavedCleanupSubsystemInternal::moveOld( folder, rule._keepCount, minAgeTicks, nowTicks, pile, moved, stopToken );
                continue;
            }
            for ( const SavedCleanupSubsystemInternal::Entry& child : SavedCleanupSubsystemInternal::listNewestFirst( folder ) )
            {
                if ( child._bFolder && VectorUtil::contains( rule._listSkipChild, PathText::getFileNamePart( child._path.str() ) ) == false )
                    SavedCleanupSubsystemInternal::moveOld( child._path, rule._keepCount, minAgeTicks, nowTicks, pile, moved, stopToken );
            }
        }
        if ( moved > 0 )
            SW_LOG_INFO_ID( "SavedCleanup.Pruned", "Saved: moved %# old run output(s) aside to delete (%#)", moved, RetentionSettings::kConfigFile.getPath() );
        // 자기 더미를 지운다. 멈추라 하면 기록과 함께 남겨 다음 기동이 잇는다.
        if ( pile._bOpened && stopToken.isStopRequested() == false )
            SavedCleanupSubsystemInternal::removeRecordedPiles( pile._record, saved );
        removeEndedTrashPiles( FileSession::getDefaultRoot(), saved, stopToken );
    }

    void SavedCleanupSubsystem::removeEndedTrashPiles( const AbsolutePath& sessionsRoot, const AbsolutePath& saved, const StopToken& stopToken )
    {
        // 나란히 뜬 다른 프로세스(넷 플레이의 서버 · 클라이언트, ctest 의 백엔드 넷)도 같은 더미를 거두려 한다 — 그 세션의 잠금을 잡은 한 프로세스만 지운다.
        FileSession::recoverAbandoned( sessionsRoot, [&saved, &stopToken]( const AbsolutePath& sessionFolder )
        {
            if ( stopToken.isStopRequested() == false )
                SavedCleanupSubsystemInternal::removeRecordedPiles( sessionFolder.join( kTrashRecordFileName ), saved );
        } );
    }

    void SavedCleanupSubsystem::shutdownSubsystem()
    {
        _worker = thread{}; // 멈추라 하고 합류한다(남은 것은 다음 기동이 이어 지운다)
    }
} // namespace sw
