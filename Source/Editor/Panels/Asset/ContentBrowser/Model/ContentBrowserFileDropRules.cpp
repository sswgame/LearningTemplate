#include "pch.h"

#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserFileDropRules.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

namespace sw::editor
{
    namespace
    {
        struct ContentBrowserFileDropRulesInternal
        {
            /** @brief 경로에 `..` 성분이 있으면 true 입니다(`/` 로 맞춘 경로). */
            static bool hasParentReference( string_view path )
            {
                return VectorUtil::contains( StringUtil::split( path, "/" ), string_view( ".." ) );
            }

            static bool hasAcceptedExtension( string_view path, const vector<string>& listExtension )
            {
                return ContainerUtil::containsIf( listExtension, [path]( const string& extension )
                { return PathUtil::hasExtension( path, extension ); } );
            }
        };
    } // namespace

    void ContentBrowserFileDropPlan::make( const vector<ContentBrowserDroppedFile>& listFile, const ContentBrowserFileDropRules& rules, ContentBrowserFileDropPlan& outPlan )
    {
        using Internal = ContentBrowserFileDropRulesInternal;
        outPlan._listImport.clear();
        outPlan._listRejected.clear();
        unordered_set<string> uniqueImportKey; // 받은 파일을 이 OS 의 경로 비교 규칙으로 접은 글 — 놓은 파일 수의 제곱으로 훑지 않는다
        for ( const ContentBrowserDroppedFile& file : listFile )
        {
            if ( uniqueImportKey.count( PathUtil::makeComparableDiskPath( file._path ).str() ) != 0 )
                continue; // 같은 파일을 두 번 놓았다 — 한 번만 받는다(받은 쪽은 `/` 로 맞춘 글이고 놓은 글은 OS 표기라 글 그대로는 Windows 에서 영영 맞지 않는다)
            ContentBrowserFileDropRejection reason{ ContentBrowserFileDropRejection::NotRegularFile };
            bool                            bRejected = true;
            if ( PathUtil::isAbsolutePath( file._path ) == false )
                reason = ContentBrowserFileDropRejection::NotAbsolute;
            else if ( Internal::hasParentReference( file._path ) )
                reason = ContentBrowserFileDropRejection::ParentReference;
            else if ( file._bRegularFile == false )
                reason = ContentBrowserFileDropRejection::NotRegularFile;
            else if ( Internal::hasAcceptedExtension( file._path, rules._listExtension ) == false )
                reason = ContentBrowserFileDropRejection::UnknownExtension;
            else if ( file._byteSize > rules._maxBytes )
                reason = ContentBrowserFileDropRejection::TooLarge;
            else if ( outPlan._listImport.size() >= rules._maxCount )
                reason = ContentBrowserFileDropRejection::TooMany;
            else
                bRejected = false;
            if ( bRejected )
            {
                outPlan._listRejected.push_back( ContentBrowserRejectedFile{ file._path, reason } );
            }
            else
            {
                outPlan._listImport.push_back( FileUtil::toDiskPath( file._path ) );
                uniqueImportKey.insert( PathUtil::makeComparableDiskPath( outPlan._listImport.back().str() ).str() );
            }
        }
    }

    void ContentBrowserFileDropPlan::collectDroppedFiles( const vector<string>& listPath, vector<ContentBrowserDroppedFile>& outListFile )
    {
        outListFile.clear();
        outListFile.reserve( listPath.size() );
        for ( const string& path : listPath )
        {
            ContentBrowserDroppedFile file{};
            file._path = PathUtil::normalizeSeparators( path );
            FileStat fileStat{};
            file._bRegularFile = PathUtil::isAbsolutePath( file._path ) && FileUtil::getFileStat( FileUtil::toDiskPath( file._path ), fileStat ); // 일반 파일만 받는다(폴더는 false)
            file._byteSize     = fileStat._sizeBytes;
            outListFile.push_back( std::move( file ) );
        }
    }

    const utf8* ContentBrowserFileDropPlan::describeRejection( ContentBrowserFileDropRejection reason )
    {
        switch ( reason )
        {
            case ContentBrowserFileDropRejection::NotAbsolute:
                return "not an absolute path";
            case ContentBrowserFileDropRejection::ParentReference:
                return "the path has a '..' part";
            case ContentBrowserFileDropRejection::NotRegularFile:
                return "not an existing regular file";
            case ContentBrowserFileDropRejection::UnknownExtension:
                return "not an importable asset type";
            case ContentBrowserFileDropRejection::TooLarge:
                return "larger than the drop size limit";
            case ContentBrowserFileDropRejection::TooMany:
                return "over the per-drop file count limit";
        }
        return "rejected";
    }
} // namespace sw::editor
