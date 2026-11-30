#include "pch.h"

#include "Editor/Common/Asset/EditorContentScan.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/AssetDatabase.h"
#include "Engine/Content/AssetPaths.h"

namespace sw::editor
{
    namespace
    {
        struct EditorContentScanInternal
        {
            /**
             * @brief @p path 가 콘텐츠 루트 안의 작업 도메인 옛 자리(`Content/scratch/`)면 true 입니다 — 지금의 작업 도메인은 실행 뿌리 아래다.
             * @details 훑는 뿌리가 콘텐츠 루트가 아닐 때(실행 뿌리를 뿌리로 쓰는 작업 도메인 임포트)도 같은 자리를 뺀다 — 그래서 훑는 뿌리가 아니라 프로세스의 콘텐츠 루트로 견준다.
             */
            static bool isLeftoverScratch( string_view path )
            {
                static const AbsolutePath s_leftoverFolder = ProcessRoots::get()._content.join( AssetPaths::kScratchDomain );
                return PathText::isPathAtOrUnderRoot( s_leftoverFolder.str(), path );
            }

            /** @brief 폴더 하나를 하위까지 훑어 목록의 파일을 @p outListFile 에 더합니다. 폴더가 없으면 false 입니다. */
            [[nodiscard]] static bool collectFolderFiles( const AbsolutePath& folder, vector<EditorContentFile>& outListFile, const StopToken& stopToken )
            {
                const AbsolutePath folderPath = folder;
                if ( FileUtil::isDirectory( folderPath ) == false )
                    return false;
                const size_t                    firstFile = outListFile.size();
                unordered_map<string, FileStat> mapSidecarStat; // 키: 원본의 디스크 경로
                auto                            collectEntry = [&outListFile, &mapSidecarStat, &stopToken]( const DirectoryEntry& entry )
                {
                    if ( stopToken.isStopRequested() )
                        return false;
                    if ( entry._bDirectory || isLeftoverScratch( entry._path ) )
                        return true;
                    if ( EditorContentScan::isListedFile( entry._path ) )
                        outListFile.push_back( EditorContentFile{ string( entry._path ), entry._fileStat, {} } );
                    else
                        mapSidecarStat.emplace( string( entry._path.substr( 0, entry._path.size() - AssetMeta::kExtension.size() ) ), entry._fileStat );
                    return true;
                };
                const bool bListed = FileUtil::forEachDirectoryEntry( folderPath, true, collectEntry );
                if ( bListed == false )
                    SW_LOG_WARNING_ID( "EditorContentScan.FolderUnreadable", "Content folder '%#' could not be walked - the list is incomplete", folder.str() );
                for ( size_t index = firstFile; index < outListFile.size(); ++index )
                {
                    const auto itSidecar = mapSidecarStat.find( outListFile[index]._path );
                    if ( itSidecar != mapSidecarStat.end() )
                        outListFile[index]._sidecarStat = itSidecar->second;
                }
                return bListed;
            }
        };
    } // namespace

    bool EditorContentScan::isListedFile( string_view assetID )
    {
        // 원본 곁의 정체성 서술(`<파일>.meta`)은 에셋이 아니다 — 브라우저 · 빠른 열기 · 에셋 색인 · 임포트 훑기가 모두 이 규칙을 지난다(유니티도 .meta 를 보이지 않는다).
        return StringUtil::endsWith( assetID, AssetMeta::kExtension, TextCase::IgnoreCase ) == false;
    }

    bool EditorContentScan::collectFiles( const AbsolutePath& folder, string_view extension, vector<AbsolutePath>& outListFilePath, bool bRecursive, const StopToken& stopToken )
    {
        const bool bListed = FileUtil::collectFiles( folder, extension, outListFilePath, bRecursive, stopToken );
        (void)VectorUtil::removeIf( outListFilePath, []( const AbsolutePath& path )
        { return EditorContentScanInternal::isLeftoverScratch( path.str() ) || isListedFile( path.str() ) == false; } );
        return bListed;
    }

    bool EditorContentScan::collectFiles( const DiskPath& folder, string_view extension, vector<DiskPath>& outListFilePath, bool bRecursive, const StopToken& stopToken )
    {
        const bool bListed = FileUtil::collectFiles( folder, extension, outListFilePath, bRecursive, stopToken );
        (void)VectorUtil::removeIf( outListFilePath, []( const DiskPath& path )
        { return EditorContentScanInternal::isLeftoverScratch( path.str() ) || isListedFile( path.str() ) == false; } );
        return bListed;
    }

    bool EditorContentScan::collectFiles( const AbsolutePath& folder, const string_view* pExtension, size_t extensionCount, vector<AbsolutePath>& outListFilePath, bool bRecursive,
                                          const StopToken& stopToken )
    {
        const bool bListed = FileUtil::collectFiles( folder, pExtension, extensionCount, outListFilePath, bRecursive, stopToken );
        (void)VectorUtil::removeIf( outListFilePath, []( const AbsolutePath& path )
        { return EditorContentScanInternal::isLeftoverScratch( path.str() ) || isListedFile( path.str() ) == false; } );
        return bListed;
    }

    bool EditorContentScan::collectFiles( const DiskPath& folder, const string_view* pExtension, size_t extensionCount, vector<DiskPath>& outListFilePath, bool bRecursive,
                                          const StopToken& stopToken )
    {
        const bool bListed = FileUtil::collectFiles( folder, pExtension, extensionCount, outListFilePath, bRecursive, stopToken );
        (void)VectorUtil::removeIf( outListFilePath, []( const DiskPath& path )
        { return EditorContentScanInternal::isLeftoverScratch( path.str() ) || isListedFile( path.str() ) == false; } );
        return bListed;
    }

    bool EditorContentScan::isDataXMLPath( string_view path )
    {
        for ( const string_view extension : kArrDataXMLExtension )
        {
            if ( PathText::hasExtension( path, extension ) )
                return true;
        }
        return false;
    }

    bool EditorContentScan::collectSidecarFiles( const AbsolutePath& folder, vector<AbsolutePath>& outListFilePath )
    {
        const bool bListed = FileUtil::collectFiles( folder, AssetMeta::kExtension, outListFilePath, true );
        (void)VectorUtil::removeIf( outListFilePath, []( const AbsolutePath& path )
        { return EditorContentScanInternal::isLeftoverScratch( path.str() ); } );
        return bListed;
    }

    bool EditorContentScan::collectFolders( const AbsolutePath& folder, vector<AbsolutePath>& outListFolder, bool bRecursive )
    {
        const bool bListed = FileUtil::collectFolders( folder, outListFolder, bRecursive );
        (void)VectorUtil::removeIf( outListFolder, []( const AbsolutePath& path )
        { return EditorContentScanInternal::isLeftoverScratch( path.str() ); } );
        return bListed;
    }

    bool EditorContentScan::collectTreeFiles( const AbsolutePath& contentRoot, const AbsolutePath& scratchFolder, vector<EditorContentFile>& outListFile, const StopToken& stopToken )
    {
        bool bListed = contentRoot.empty() || EditorContentScanInternal::collectFolderFiles( contentRoot, outListFile, stopToken );
        if ( scratchFolder.empty() == false && FileUtil::isDirectory( scratchFolder ) )
            bListed = EditorContentScanInternal::collectFolderFiles( scratchFolder, outListFile, stopToken ) && bListed;
        return bListed;
    }
} // namespace sw::editor
