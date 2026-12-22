#include "pch.h"

#include "Editor/Common/Asset/EditorContentScan.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

namespace sw::editor
{
    namespace
    {
        struct EditorContentScanInternal
        {
            /** @brief 폴더 하나를 @p depth 만큼 훑어 목록의 파일을 @p outListFile 에 더합니다. 폴더가 없으면 false 입니다. */
            [[nodiscard]] static bool collectFolderFiles( const AbsolutePath& folder, const ScanDepth depth, vector<EditorContentFile>& outListFile, const StopToken& stopToken )
            {
                if ( FileUtil::isFolder( folder ) == false )
                    return false;
                const size_t                    firstFile = outListFile.size();
                unordered_map<string, FileStat> mapSidecarStat; // 키: 원본의 디스크 경로
                auto                            collectEntry = [&outListFile, &mapSidecarStat, &stopToken]( const FolderEntry& entry )
                {
                    if ( stopToken.isStopRequested() )
                        return false;
                    if ( entry._bFolder )
                        return true;
                    if ( EditorContentScan::isListedFile( entry._path ) )
                        outListFile.push_back( EditorContentFile{ string( entry._path ), entry._fileStat, {}, entry._bReadOnly } );
                    else
                        mapSidecarStat.emplace( string( AssetMeta::getSourcePath( entry._path ) ), entry._fileStat );
                    return true;
                };
                const bool bListed = FileUtil::forEachFolderEntry( folder, depth, collectEntry );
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

            /** @brief 훑은 목록에서 곁 서술을 뺍니다(`collectFiles` 네 판의 공통 몸통). @p bListed 를 그대로 돌려줍니다. */
            template <typename PathType>
            [[nodiscard]] static bool keepListed( const bool bListed, vector<PathType>& inoutListFilePath )
            {
                (void)VectorUtil::removeIf( inoutListFilePath, []( const PathType& path )
                { return EditorContentScan::isListedFile( path.str() ) == false; } );
                return bListed;
            }
        };
    } // namespace

    bool EditorContentScan::isListedFile( string_view assetID )
    {
        // 원본 곁의 정체성 서술(`<파일>.meta`)은 에셋이 아니다 — 브라우저 · 빠른 열기 · 에셋 색인 · 임포트 훑기가 모두 이 규칙을 지난다(유니티도 .meta 를 보이지 않는다).
        return AssetMeta::isSidecarPath( assetID ) == false;
    }

    bool EditorContentScan::collectFiles( const AbsolutePath& folder, string_view extension, vector<AbsolutePath>& outListFilePath, const ScanDepth depth, const StopToken& stopToken )
    {
        return EditorContentScanInternal::keepListed( FileUtil::collectFiles( folder, extension, outListFilePath, depth, stopToken ), outListFilePath );
    }

    bool EditorContentScan::collectFiles( const DiskPath& folder, string_view extension, vector<DiskPath>& outListFilePath, const ScanDepth depth, const StopToken& stopToken )
    {
        return EditorContentScanInternal::keepListed( FileUtil::collectFiles( folder, extension, outListFilePath, depth, stopToken ), outListFilePath );
    }

    bool EditorContentScan::collectFiles( const AbsolutePath& folder, const string_view* pExtension, size_t extensionCount, vector<AbsolutePath>& outListFilePath, const ScanDepth depth,
                                          const StopToken& stopToken )
    {
        return EditorContentScanInternal::keepListed( FileUtil::collectFiles( folder, pExtension, extensionCount, outListFilePath, depth, stopToken ), outListFilePath );
    }

    bool EditorContentScan::collectFiles( const DiskPath& folder, const string_view* pExtension, size_t extensionCount, vector<DiskPath>& outListFilePath, const ScanDepth depth,
                                          const StopToken& stopToken )
    {
        return EditorContentScanInternal::keepListed( FileUtil::collectFiles( folder, pExtension, extensionCount, outListFilePath, depth, stopToken ), outListFilePath );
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
        return FileUtil::collectFiles( folder, AssetMeta::kExtension, outListFilePath, ScanDepth::Recursive );
    }

    bool EditorContentScan::collectFolders( const AbsolutePath& folder, vector<AbsolutePath>& outListFolder, const ScanDepth depth )
    {
        return FileUtil::collectFolders( folder, outListFolder, depth );
    }

    bool EditorContentScan::collectTreeFiles( const AbsolutePath& contentRoot, const AbsolutePath& scratchFolder, vector<EditorContentFile>& outListFile, const StopToken& stopToken )
    {
        bool bListed = contentRoot.empty() || EditorContentScanInternal::collectFolderFiles( contentRoot, ScanDepth::Recursive, outListFile, stopToken );
        if ( scratchFolder.empty() == false && FileUtil::isFolder( scratchFolder ) )
            bListed = EditorContentScanInternal::collectFolderFiles( scratchFolder, ScanDepth::Recursive, outListFile, stopToken ) && bListed;
        return bListed;
    }

    bool EditorContentScan::collectListedFiles( const AbsolutePath& folder, const ScanDepth depth, vector<EditorContentFile>& outListFile, const StopToken& stopToken )
    {
        return EditorContentScanInternal::collectFolderFiles( folder, depth, outListFile, stopToken );
    }

    bool EditorContentScan::collectRootSetFiles( const AbsolutePath& contentRoot, const AbsolutePath& scratchFolder, vector<EditorContentFile>& outListFile, const StopToken& stopToken )
    {
        bool bListed = collectTreeFiles( contentRoot, scratchFolder, outListFile, stopToken );
        if ( contentRoot.empty() )
            return bListed;
        vector<AbsolutePath> listRoot;
        AssetPaths::collectSiblingRoots( contentRoot, listRoot );
        for ( const AbsolutePath& root : listRoot )
        {
            if ( FileUtil::isFolder( root ) ) // 원본 트리를 빼고 받은 체크아웃에는 없다
                bListed = EditorContentScanInternal::collectFolderFiles( root, ScanDepth::Recursive, outListFile, stopToken ) && bListed;
        }
        return bListed;
    }
} // namespace sw::editor
