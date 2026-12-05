#include "pch.h"

#include "Dev/Tools/Maintenance/SavedCleanupSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/DevToolsThreadAccess.h"

#include "Engine/Config/ConfigSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct SavedCleanupSubsystemInternal
        {
            /** @brief 지우려고 차지한 더미의 이름 머리입니다(`claimed-<프로세스>-<시각>-<번호>`). */
            static constexpr const utf8* kClaimPrefix = "claimed-";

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
                if ( PathText::isPathUnderRoot( saved.str(), joined.str(), RootInclusion::ExcludeRoot ) == false )
                    return nullopt;
                const optional<AbsolutePath> realSaved  = FileUtil::makeCanonicalPath( saved );
                const optional<AbsolutePath> realJoined = FileUtil::makeCanonicalPath( joined );
                if ( realSaved.has_value() && realJoined.has_value() && PathText::isPathUnderRoot( realSaved->str(), realJoined->str(), RootInclusion::ExcludeRoot ) == false )
                    return nullopt;
                return joined;
            }

            /** @brief @p folder 바로 아래 항목을 새것부터 줄 세웁니다. */
            static vector<Entry> listNewestFirst( const AbsolutePath& folder )
            {
                vector<Entry> listEntry;
                (void)FileUtil::forEachFolderEntry( folder, ScanDepth::TopOnly, [&listEntry]( const FolderEntry& entry )
                {
                    Entry item;
                    item._path    = entry.makePath();
                    item._bFolder = entry._bFolder;
                    FileStat itemStat{};
                    item._writeTicks = FileUtil::getFileStat( item._path, itemStat, FileStatTarget::FileOrFolder ) ? static_cast<int64>( itemStat._writeTime ) : 0;
                    listEntry.push_back( std::move( item ) );
                    return true;
                } );
                VectorUtil::sort( listEntry, []( const Entry& left, const Entry& right )
                { return left._writeTicks > right._writeTicks; } );
                return listEntry;
            }

            /** @brief @p folder 에서 최신 @p keepCount 개 뒤의 오래된 항목을 @p trash 로 옮깁니다(이름만 바꿔 곧바로 끝난다). 옮긴 수를 @p inoutMoved 에 더합니다. */
            static void moveOld( const AbsolutePath& folder, uint32 keepCount, int64 minAgeTicks, int64 nowTicks, const AbsolutePath& trash, uint32& inoutMoved, const StopToken& stopToken )
            {
                const vector<Entry> listEntry = listNewestFirst( folder );
                for ( size_t index = keepCount; index < listEntry.size() && stopToken.isStopRequested() == false; ++index )
                {
                    const Entry& entry = listEntry[index];
                    if ( nowTicks - entry._writeTicks < minAgeTicks )
                        continue;
                    if ( inoutMoved == 0 && FileUtil::ensureFolderExists( trash ).has_value() == false )
                        return;
                    if ( FileUtil::renamePath( entry._path, trash.join( to_string( inoutMoved ) ) ).has_value() ) // 다른 폴더의 같은 이름과 겹치지 않게 번호로
                        ++inoutMoved;
                }
            }
        };
    } // namespace

    SubsystemInitResult SavedCleanupSubsystem::initializeSubsystem()
    {
        _worker = thread( DevToolsThreadAccess::getKey(), []( const StopToken& stopToken )
        { run( stopToken ); } );
        return SubsystemInitResult::Succeeded;
    }

    void SavedCleanupSubsystem::RetentionSettings::validate( ValidationContext& context ) const
    {
        // 이 폴더들 아래를 옮기고 지운다. `Saved` 밖(절대 경로 · `..`)이나 `Saved` 자신을 가리키면 다른 산출물 · 사용자 파일을 지우므로 설정째 거절한다.
        const AbsolutePath saved     = ProcessRoots::get()._saved;
        const auto         isOutside = [&saved]( const string& folder )
        { return SavedCleanupSubsystemInternal::resolveUnderSaved( saved, folder ).has_value() == false; };
        const bool bOutside = isOutside( _trashFolder ) || VectorUtil::containsIf( _listRule, [&isOutside]( const RetentionRule& rule )
        { return isOutside( rule._folder ); } );
        if ( bOutside )
            context.addError( "SavedCleanup.Invalid", "_trashFolder and every _folder must be a non-empty folder below Saved (no absolute path, no '..' out of Saved, not Saved itself)" );
    }

    void SavedCleanupSubsystem::run( const StopToken& stopToken )
    {
        const expected<RetentionSettings> loaded = ConfigSubsystem::readConfig( RetentionSettings::kConfigFile );
        if ( loaded.has_value() == false )
        {
            SW_LOG_ERROR_ID( "SavedCleanup.ConfigInvalid", "Saved retention rules: %# (%#) - nothing is removed", loaded.error().message(), loaded.error().detail() );
            return;
        }
        const RetentionSettings&               settings  = *loaded;
        const AbsolutePath                     saved     = ProcessRoots::get()._saved;
        const AbsolutePath                     trashRoot = saved.join( settings._trashFolder );
        fixed_string<constant::buffer::kMax64> trashName;
        formatstring( trashName.data(), trashName.capacity(), "%#-%#", Process::getCurrentProcessID(), MonotonicClock::now().count() );
        const AbsolutePath trash       = trashRoot.join( trashName.view() );
        const int64        nowTicks    = FileUtil::getCurrentFileWriteTime();
        const int64        minAgeTicks = settings._minAgeSeconds * FileUtil::kFileTimeTicksPerSecond;
        uint32             moved       = 0;
        for ( const RetentionRule& rule : settings._listRule )
        {
            const AbsolutePath folder = saved.join( rule._folder );
            if ( FileUtil::isFolder( folder ) == false )
                continue;
            if ( rule._bPerChild == false )
            {
                SavedCleanupSubsystemInternal::moveOld( folder, rule._keepCount, minAgeTicks, nowTicks, trash, moved, stopToken );
                continue;
            }
            for ( const SavedCleanupSubsystemInternal::Entry& child : SavedCleanupSubsystemInternal::listNewestFirst( folder ) )
            {
                if ( child._bFolder && VectorUtil::contains( rule._listSkipChild, PathText::getFileNamePart( child._path.str() ) ) == false )
                    SavedCleanupSubsystemInternal::moveOld( child._path, rule._keepCount, minAgeTicks, nowTicks, trash, moved, stopToken );
            }
        }
        if ( moved > 0 )
            SW_LOG_INFO_ID( "SavedCleanup.Pruned", "Saved: moved %# old run output(s) aside to delete (%#)", moved, RetentionSettings::kConfigFile.getPath() );
        // 버릴 자리를 통째로 지운다 — 앞 실행이 덜 지운 것도 함께. 종료가 멈추라 하면 그만두고 다음 기동이 잇는다.
        // 나란히 뜬 다른 프로세스(넷 플레이의 서버 · 클라이언트, ctest 의 백엔드 넷)도 같은 자리를 비운다 — 둘이 한 더미를 함께 지우면 한쪽이 "비어 있지 않음" 으로 진다.
        // 그래서 이름을 바꿔 차지한 더미만 지운다(같은 더미를 두 프로세스가 바꾸면 하나만 이긴다). 남이 차지한 더미는 오래된 것(그 프로세스가 지우다 죽었다)만 다시 차지한다.
        fixed_string<constant::buffer::kMax64> claimPrefix;
        formatstring( claimPrefix.data(), claimPrefix.capacity(), "%#%#-%#-", SavedCleanupSubsystemInternal::kClaimPrefix, Process::getCurrentProcessID(), MonotonicClock::now().count() );
        uint32 claimCount = 0;
        for ( const SavedCleanupSubsystemInternal::Entry& pile : SavedCleanupSubsystemInternal::listNewestFirst( trashRoot ) )
        {
            if ( stopToken.isStopRequested() )
                return;
            const bool bClaimedRecently = StringUtil::startsWith( PathText::getFileNamePart( pile._path.str() ), SavedCleanupSubsystemInternal::kClaimPrefix ) && nowTicks - pile._writeTicks < minAgeTicks;
            if ( bClaimedRecently )
                continue;
            fixed_string<constant::buffer::kMax128> claimedName;
            formatstring( claimedName.data(), claimedName.capacity(), "%#%#", claimPrefix.view(), claimCount++ );
            const AbsolutePath claimedPath = trashRoot.join( claimedName.view() );
            if ( FileUtil::renamePath( pile._path, claimedPath ).has_value() == false )
                continue; // 다른 프로세스가 먼저 차지했다(또는 아직 채우는 중이다) — 그쪽이 지운다
            (void)FileUtil::removeFolder( claimedPath );
        }
    }

    void SavedCleanupSubsystem::shutdownSubsystem()
    {
        _worker = thread{}; // 멈추라 하고 합류한다(남은 것은 다음 기동이 이어 지운다)
    }
} // namespace sw
